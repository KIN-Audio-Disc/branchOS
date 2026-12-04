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
// here so nobody has to guess: tests/leafos.test.mjs `text-raster-determinism`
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
// tests/fixtures/as-wire-emit.golden.json is a committed capture of the AS
// front-end stream taken while the guest still owned a wire writer. That writer,
// its generator, its byte-oracle test and the row that pinned the golden against
// it are GONE (afb4bcb, f9b79b5): the guest calls doors now, so nothing in this
// tree can re-derive these bytes. The file stays as a FROZEN replay corpus —
// 32 opcodes in `writer`, 28 in `graphics`, including real draws (clear,
// fill_rect, circle, polygon, text_run), so a replay that paints nothing is a
// finding — and this is the only lane that replays it. The host row
// tests/leafos-as-wire-golden.test.mjs pins the corpus against the pinned op
// table. Ten table opcodes (0x09, 0x0a, 0x0b, 0x40-0x44, 0xc0, 0xc1) are absent:
// no live AS writer can add them, so the old "11-opcode AS_WRITER_GAP" sweep
// claim named a gate that was deleted with that writer, not a live gap.
const GOLDEN = join(root, 'tests', 'fixtures', 'as-wire-emit.golden.json');
// KDP v4 header: version, frame_seq, chunk index, chunk count, flags, reserved.
const HEADER_BYTES = 6;
// The stream's first frame opens with `clear` (0x01) and its 2-byte RGB565
// colour rides at HEADER_BYTES + 1. That is the byte the negative control
// moves: it changes the ink of every pixel without moving one op or one pixel
// count.
const FIRST_OP_CLEAR = 0x01;
const CLEAR_COLOUR_OFF = HEADER_BYTES + 1;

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

function seal(frame) {
	const out = Uint8Array.from(frame);
	const crc = crc16(out, HEADER_BYTES, out.length - HEADER_BYTES - 3);
	out[out.length - 2] = crc & 0xff;
	out[out.length - 1] = (crc >> 8) & 0xff;
	return out;
}

/* [u16 segment length][wire frame] per segment — the framing
 * lk_wasm_replay_ops reads (leafos_wasm.h). The golden stores each frame
 * WITHOUT its length prefix, which is the only thing added here. */
function reframe(frames) {
	const parts = [];
	for (const frame of frames) {
		const head = Buffer.alloc(2);
		head.writeUInt16LE(frame.length, 0);
		parts.push(head, Buffer.from(frame));
	}
	return Buffer.concat(parts);
}

/* `clearColour` is the negative control: undefined replays the committed
 * stream, any number repaints the whole panel in that RGB565 word first. */
function segment(clearColour) {
	const golden = JSON.parse(readFileSync(GOLDEN, 'utf8'));
	const frames = golden.graphics.frames.map((hex) => Uint8Array.from(Buffer.from(hex, 'hex')));
	assert.ok(frames.length > 0, 'the golden carries at least one segment');
	if (clearColour !== undefined) {
		assert.equal(frames[0][HEADER_BYTES], FIRST_OP_CLEAR, 'the first frame opens by clearing');
		frames[0][CLEAR_COLOUR_OFF] = clearColour & 0xff;
		frames[0][CLEAR_COLOUR_OFF + 1] = (clearColour >> 8) & 0xff;
		frames[0] = seal(frames[0]);
	}
	return reframe(frames);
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
	replaySegment(perturbedCore, segment(0x0000));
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
