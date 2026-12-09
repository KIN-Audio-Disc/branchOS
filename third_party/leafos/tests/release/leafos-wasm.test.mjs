// tests/release/leafos-wasm.test.mjs — D5 determinism, release-only.
//
// THE NATIVE-VS-WASM FRAME ROW IS RETIRED HERE, AND THIS IS WHY. It compared
// `leafos-core-tests --gate vectors` against this wasm module over one input
// log. src/draw.c paints nothing unless LEAFOS_HOST_FRAME_PROOF is defined,
// nothing defines it (the seam's frame_proof.c was retired with the C pages),
// so BOTH sides hashed the same 57,600 zero bytes for all ten scenes —
// measured, `frame=0xe64d5c93f6cd3725 dirty_lines=0 gfx_ops=0 touched_pixels=0`
// — and the comparison passed on two empty buffers. Its LK_CD_PERTURB control
// had no subject for the same reason: lk_cd_draw is reachable only from the
// retired centre composer, and the AS pages draw no disc. A native-vs-wasm
// FRAME row cannot be revived without a native renderer, and re-instating one
// is not a test change.
//
// Pixel determinism still has rows that have a subject, and they are named
// here so nobody has to guess: tests/leafos-text-raster.test.mjs `text-raster-determinism`
// (one draw native and the same draw in wasm hash to one pinned frame) and
// `text-run-parity` (the run array), plus tests/leafos-replay-export.test.mjs
// (one op segment through lk_wasm_replay_ops twice is the same frame hash, and
// a size-1 text_run's own ink lands in the pixels). What THIS file owns is
// determinism of the shipped ARTEFACT over a real op segment: the same segment
// twice, and a perturbed segment that must move the frame — the negative
// control, so this row cannot go vacuous the way the retired one did.
//
// Source ↔ artefact checks (byte drift, ABI surface) live in
// tests/artifact/leafos-wasm.test.mjs, a path-filtered PUSH lane. Running them
// here, after release.yml has rebuilt dist/, would compare the artefact to
// itself and enforce nothing.
//
// Neither file freezes a picture: the UI is being rebuilt around op streams,
// and a number that says "the picture looked like this in November" would
// freeze the design. D5 in docs/LEAFOS.md is the contract this file enforces.
// It lives in tests/release/ so `tests/*.test.mjs` does not pick it up, and
// release.yml runs it explicitly, with LEAFOS_WASM_CLANG set by that job's
// compiler step.
import assert from 'node:assert/strict';
import test from 'node:test';
import { execFileSync } from 'node:child_process';
import { existsSync, mkdtempSync, readFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';
import {
  WIRE_VERSION, OPS
} from '../../third_party/kin-engines/kdp/ops/generated/ops_host.mjs';

const root = fileURLToPath(new URL('../..', import.meta.url));
const committedWasm = join(root, 'dist', 'leafos-core.wasm');
const PINNED_CLANG = '/opt/homebrew/bin/wasm32-clang';
const WASM_CLANG = process.env.LEAFOS_WASM_CLANG ?? PINNED_CLANG;

// Event types — the lk_evtype vocabulary (leafos_core_events.h).
const EV = { ROTATE: 1 };

function loadWasm(wasmPath) {
	return new WebAssembly.Instance(new WebAssembly.Module(readFileSync(wasmPath)), {}).exports;
}

// A core and nothing else: lk_wasm_init carves the static arena, so two of
// these in one process are two independent cores (LEAFOS §2).
function freshCore() {
	const wasm = loadWasm(ensureModule());
	assert.equal(wasm.lk_wasm_init(), 1, 'wasm init carves the static arena');
	return wasm;
}

function wasmHash(wasm) {
	const lo = BigInt(wasm.lk_wasm_hash_lo() >>> 0);
	const hi = BigInt(wasm.lk_wasm_hash_hi() >>> 0);
	return '0x' + ((hi << 32n) | lo).toString(16).padStart(16, '0');
}

function wasmStats(wasm) {
	return {
		frame: wasmHash(wasm),
		dirty_lines: wasm.lk_wasm_dirty_lines(),
		gfx_ops: wasm.lk_wasm_gfx_ops(),
		touched_pixels: wasm.lk_wasm_touched_pixels()
	};
}

// ── The segment replayed below, and where its bytes come from ─────────────
// The old v6 capture in tests/fixtures/as-wire-emit.golden.json is now a
// FROZEN historical corpus: its reader walks retired rows with historical
// layouts, but a v7 decoder must refuse it by version. It cannot be the
// subject of this determinism row any more. The replacement frame is BUILT
// from the pinned op table here — opcodes, field widths, headerBytes and
// wire version are read from kdp/ops/ops.json, and the semantic constants
// from the pinned gyrfalcon_color.h. Nothing is copied from an older frame
// and no byte is typed twice: a table change moves this test with the pin.
const OPS_JSON = JSON.parse(readFileSync(join(root, 'third_party', 'kin-engines',
                                              'kdp', 'ops', 'ops.json'), 'utf8'));
const COLOUR_HEADER = readFileSync(join(root, 'third_party', 'kin-engines',
                                        'gyrfalcon', 'include', 'gyrfalcon_color.h'), 'utf8');
const HEADER_BYTES = OPS_JSON.wire.header_bytes;
const CODE = (name) => {
	const op = OPS.find((entry) => entry.name === name);
	assert.ok(op && op.opcode !== undefined, `${name}: not an active op in the pin`);
	return op.opcode;
};
const CONST = (name) => {
	const match = new RegExp(`^#define\\s+${name}\\s+(0x[0-9a-fA-F]+|\\d+)`, 'm').exec(COLOUR_HEADER);
	assert.ok(match, `gyrfalcon_color.h has no ${name}`);
	return Number(match[1]);
};
const FIRST_OP_CLEAR = CODE('clear');
const FILL_ON = CONST('LK_STYLE_FILL_ON');
const BLEND_SRC_OVER = CONST('LK_BLEND_SRC_OVER');
const CAP_BUTT = CONST('LK_CAP_BUTT');
const JOIN_MITER = CONST('LK_JOIN_MITER');

/* CRC-16/CCITT-FALSE over a frame's ops, and the end_frame seal that carries
 * it (gyrfalcon ops_wire.h). Recomputed after a perturbation so the door still
 * ACCEPTS the altered frame: a refusal would prove nothing about determinism. */
function crc16(bytes, start, count) {
	let sum = 0xffff;
	for (let i = 0; i < count; i++) {
		sum ^= bytes[start + i] << 8;
		for (let bit = 0; bit < 8; bit++) {
			sum = (sum & 0x8000) !== 0 ? ((sum << 1) ^ 0x1021) & 0xffff : (sum << 1) & 0xffff;
		}
	}
	return sum;
}

/* Write ONE row from the pin: opcode, then each declared field in table
 * order. The field-type table supplies both width and signedness, so this
 * helper cannot invent a layout when v8 moves one. */
function encodeOp(name, values) {
	const op = OPS.find((entry) => entry.name === name);
	assert.ok(op && op.wire, `${name}: no wire row in the pin`);
	const parts = [Buffer.from([op.opcode])];
	for (const field of op.wire) {
		const [type, fieldName] = field.split(' ');
		const def = OPS_JSON.field_types[type];
		assert.ok(def && Number.isInteger(def.bytes), `${name}.${fieldName}: no ${type} width`);
		const value = values[fieldName];
		assert.ok(Number.isInteger(value), `${name}.${fieldName}: no value`);
		const bytes = Buffer.alloc(def.bytes);
		if (def.bytes === 1) bytes.writeUInt8(value & 0xff, 0);
		else if (def.bytes === 2) def.signed ? bytes.writeInt16LE(value, 0) : bytes.writeUInt16LE(value & 0xffff, 0);
		else if (def.bytes === 4) def.signed ? bytes.writeInt32LE(value, 0) : bytes.writeUInt32LE(value >>> 0, 0);
		else assert.fail(`${name}.${fieldName}: unsupported ${def.bytes}-byte field`);
		parts.push(bytes);
	}
	return Buffer.concat(parts);
}

/* A real v7 frame: clear, one fill style and one rect, sealed with the CRC
 * the door checks. `clearColour` is the negative control — it changes the ink
 * of every rect pixel without moving an op or changing a pixel count. */
function releaseFrame(clearColour) {
	const head = Buffer.alloc(HEADER_BYTES);
	head[0] = WIRE_VERSION;
	head[3] = 1;
	const body = Buffer.concat([
		encodeOp('clear', { colour: clearColour & 0xffff }),
		encodeOp('style', {
			mask: FILL_ON, fill_r: 255, fill_g: 255, fill_b: 255, fill_a: 255,
			stroke_r: 0, stroke_g: 0, stroke_b: 0, stroke_a: 255,
			text_r: 0, text_g: 0, text_b: 0, text_a: 255,
			stroke_weight: 0, text_stroke_weight: 0,
			cap: CAP_BUTT, join: JOIN_MITER, blend: BLEND_SRC_OVER
		}),
		encodeOp('rect', { x: 8, y: 8, w: 96, h: 96, radius: 0 }),
		encodeOp('end_frame', { crc16: 0 })
	]);
	assert.equal(body[0], FIRST_OP_CLEAR, 'the generated frame opens with clear');
	const crc = crc16(Buffer.concat([head, body]), HEADER_BYTES, body.length - 3);
	body.writeUInt16LE(crc, body.length - 2);
	return Buffer.concat([head, body]);
}

/* [u16 segment length][wire frame] per segment — the framing
 * lk_wasm_replay_ops reads (leafos_wasm.h). */
function reframe(frames) {
	const parts = [];
	for (const frame of frames) {
		const head = Buffer.alloc(2);
		head.writeUInt16LE(frame.length, 0);
		parts.push(head, Buffer.from(frame));
	}
	return Buffer.concat(parts);
}

function segment(clearColour = 0) {
	return reframe([releaseFrame(clearColour)]);
}

// The stream goes into the module's own linear memory above the core's state
// and the door names the byte range; nothing is copied into the core.
function replaySegment(wasm, bytes) {
	const ptr = wasm.lk_wasm_heap_base() >>> 0;
	assert.ok(ptr > 0, 'the heap base is a usable linear-memory offset');
	if (ptr + bytes.length > wasm.memory.buffer.byteLength) wasm.memory.grow(1);
	new Uint8Array(wasm.memory.buffer).set(bytes, ptr);
	assert.equal(wasm.lk_wasm_replay_ops(ptr, bytes.length), 0, 'the replay door accepted the segment');
}

function runSaveRoundtrip(wasm) {
	assert.equal(wasm.lk_wasm_init(), 1, 'wasm init carves the static arena');
	wasm.lk_wasm_menu_polar(0);
	for (let i = 0; i < 4; i++) {
		wasm.lk_wasm_event(EV.ROTATE, 12, 0, 0);
		wasm.lk_wasm_tick();
	}
	for (let i = 0; i < 10; i++) wasm.lk_wasm_tick();

	const len = wasm.lk_wasm_save();
	assert.ok(len > 0 && len <= wasm.lk_wasm_blob_len(), `save must write within the blob scratch, got ${len}`);
	const blobOff = wasm.lk_wasm_blob();
	const saved = new Uint8Array(wasm.memory.buffer.slice(blobOff, blobOff + len));
	const hash = wasmHash(wasm);

	for (let i = 0; i < 40; i++) wasm.lk_wasm_tick();
	new Uint8Array(wasm.memory.buffer).set(saved, blobOff);
	assert.equal(wasm.lk_wasm_load(len), 0, 'clean blob loads');
	return wasmHash(wasm) === hash;
}

let wasmPath = null;
let wasmFresh = false;
function ensureModule() {
	if (wasmPath) return wasmPath;
	if (existsSync(WASM_CLANG)) {
		const outDir = mkdtempSync(join(tmpdir(), 'leafos-release-wasm-'));
		execFileSync('node', [join(root, 'scripts', 'build-leafos-wasm.mjs'), '--out', outDir], {
			stdio: 'inherit'
		});
		wasmPath = join(outDir, 'leafos-core.wasm');
		wasmFresh = true;
	} else if (existsSync(committedWasm)) {
		wasmPath = committedWasm;
	} else {
		assert.fail(
			`no wasm module: wasm compiler missing (${WASM_CLANG}) and committed artifact absent (${committedWasm})`
		);
	}
	console.log(`leafos-release-wasm: testing ${wasmFresh ? 'FRESH' : 'COMMITTED'} module ${wasmPath}`);
	return wasmPath;
}

/* The artefact's determinism, with teeth on both sides. (a) One op segment
 * replayed twice on one core, and once on a second core, must give the same
 * frame and the same work counters — two cores in one process sharing state
 * would break this. (b) The frame before any replay must DIFFER from the one
 * after it: a replay that leaves the empty frame is exactly the vacuous
 * comparison this row replaced, and it fails here by name. (c) The perturbed
 * segment must move the frame while executing the same ops over the same
 * pixels, so the difference is ink and not a counter. */
test('wasm determinism: one op segment twice, and a perturbed segment that moves the frame', () => {
	const bytes = segment();

	const wasm = freshCore();
	const beforeAnyOp = wasmStats(wasm);
	replaySegment(wasm, bytes);
	const first = wasmStats(wasm);
	assert.notEqual(
		first.frame,
		beforeAnyOp.frame,
		'the segment must paint: a replay that leaves the pre-op frame is the vacuous comparison the retired native row made'
	);
	assert.ok(first.gfx_ops > 0, `the replay executed ops, got ${first.gfx_ops}`);
	assert.ok(first.touched_pixels > 0, `the replay touched pixels, got ${first.touched_pixels}`);
	assert.ok(first.dirty_lines > 0, `the replay dirtied lines, got ${first.dirty_lines}`);

	replaySegment(wasm, bytes);
	assert.deepEqual(wasmStats(wasm), first, 'the same segment replayed twice must give the same frame and counters');

	const secondCore = freshCore();
	replaySegment(secondCore, bytes);
	assert.deepEqual(wasmStats(secondCore), first, 'a second core replayed the same segment must agree');

	const perturbedCore = freshCore();
	// RGB565 white against the captured black clear: the ink must change.
	replaySegment(perturbedCore, segment(0xffff));
	const perturbed = wasmStats(perturbedCore);
	assert.notEqual(perturbed.frame, first.frame, 'a perturbed segment must move the frame');
	assert.notEqual(perturbed.frame, beforeAnyOp.frame, 'a perturbed segment must paint something of its own');
	assert.equal(perturbed.gfx_ops, first.gfx_ops, 'the perturbed segment executes the same ops');
	assert.equal(
		perturbed.touched_pixels,
		first.touched_pixels,
		'the perturbed segment touches the same pixels, so the frame difference is the ink'
	);

	console.log(
		`WASM_DETERMINISM ok=1 empty=${beforeAnyOp.frame} frame=${first.frame} ` +
			`perturbed=${perturbed.frame} dirty_lines=${first.dirty_lines} ` +
			`gfx_ops=${first.gfx_ops} touched_pixels=${first.touched_pixels}`
	);
});

/* OPEN: this row's equality is about the BLOB, not the picture. Nothing paints
 * the panel on this path, so both hashes are the empty frame's and the forty
 * ticks in between move no pixel — a save that wrote nothing would still pass.
 * It is left as it is, deliberately, rather than widened here: the pixel claim
 * belongs to the replay row above. */
test('save_roundtrip: a saved blob loads back and the frame hash is unchanged', () => {
	assert.equal(runSaveRoundtrip(freshCore()), true, 'save/load must restore the frame');
});
