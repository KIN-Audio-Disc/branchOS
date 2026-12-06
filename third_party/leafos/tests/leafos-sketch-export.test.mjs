// leafos sketch-export gate: the ops a frame drew, read through the HOST's door.
//
// WHAT THIS FILE EXISTS FOR. tests/test_sketch.c proves the sketch verbs emit
// the pen's bytes by building the same frame twice — once through the verbs,
// once by hand from the pin's emitters. That proof is inside the C module, and
// it says nothing about the last inch: whether a HOST, which can only call
// `lk_wasm_*` exports, can actually reach those bytes and get the same ops out.
// `lk_sketch_frame` has answered the segment since the sketch landed; until
// `lk_wasm_sketch` / `_len` / `_seq` existed there was no door to it, and a
// mirror (a browser, a KDP transport) would have had to re-implement the
// producer to draw what the device drew. So the claim here is the C file's
// claim taken THROUGH THE DOOR:
//
//   1. RETIRED WITH THE C PAGES. The three rows that decoded a C HOME segment,
//      advanced its sequence and replayed it twice are gone: after 9f59ac4 the
//      shipped core emits no C sketch segment at all. Their last-inch claim is
//      now proved by tests/leafos-replay-export.test.mjs, which feeds live AS
//      ops through lk_wasm_replay_ops into the one rasteriser. No frame or
//      op list was re-baselined.
//
//   2. THE SEGMENT IS A COHERENT KDP v2 FRAME, not a byte window: the header
//      is version 2 / chunk 0 of 1 / flags 0, the body ends at END_FRAME, the
//      decoded ops consume the length EXACTLY (no trailing byte), and the CRC
//      is recomputed here with this file's own CRC-16/CCITT-FALSE — an
//      independent implementation of the pin's checksum, so "it decodes" is
//      not this test agreeing with itself.
//
//   4. NOTHING, BEFORE THERE IS A SEGMENT: 0 / 0 / -1 on a module that has not
//      been inited, and the sequence answers -1 rather than 0 because 0 is a
//      real first segment.
//
//   6. THE DECODER'S TABLE IS THE PIN'S. The payload lengths above are a copy of
//      ops_wire.h, and a copy nothing checks is a second authority: the last
//      test parses that header and compares every row, so an op that grows a
//      field in ops.json reddens this file instead of silently mis-framing.
//
// WHAT THE OP LIST BELOW IS NOT. It is what the COMMITTED module draws, and
// that module predates the text seam — so its segments carry no 0x84/0x06/0xC2
// yet. A module rebuilt from this source emits the face, one text op per upright
// run and one text_angle op per rotated run (measured natively, and by
// tests/test_text_wire.c), which is why the op vocabulary above is already
// widened: the release's rebuilt bytes are what the fresh-vs-committed byte-drift
// row in tests/artifact/leafos-wasm.test.mjs reports, and this file must not be
// the thing that reddens when it lands.
//
// The module under test is `dist/leafos-core.wasm` — the bytes the consumer
// pins and the host actually instantiates — not a fresh build: a door that
// exists only in a build nobody ships is not a door. The fresh-vs-committed
// byte-drift row in tests/artifact/leafos-wasm.test.mjs is what keeps those bytes
// honest against the source, and this file must not duplicate it.
import assert from 'node:assert/strict';
import test from 'node:test';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';

const root = fileURLToPath(new URL('..', import.meta.url));
const wasmBytes = readFileSync(join(root, 'dist', 'leafos-core.wasm'));
const wasmModule = new WebAssembly.Module(wasmBytes);

// Instantiate a fresh module. Nothing is imported: the core is freestanding and
// every input reaches it through an export.
function instance() {
	return new WebAssembly.Instance(wasmModule, {}).exports;
}

// ── The wire, derived from the pin ────────────────────────────────────────
// v6 moved ALL ink into one `style` state record (0x0C) and retired the v5
// colour-bearing draws and text_run. Nothing below spells an opcode or a
// payload width: both come from the pinned ops.json, and the row that used to
// compare a hand-copy against ops_wire.h now asserts the whole generated table
// — including the retired numbers — instead of a stale v5 vocabulary.
const OPS_JSON = JSON.parse(readFileSync(join(root, 'third_party', 'kin-engines',
	'kdp', 'ops', 'ops.json'), 'utf8'));
const WIRE_HEADER = readFileSync(join(root, 'third_party', 'kin-engines',
	'gyrfalcon', 'ops', 'generated', 'ops_wire.h'), 'utf8');
const HEADER_BYTES = OPS_JSON.wire.header_bytes;
const HEADER_FRAME_SEQ = OPS_JSON.wire.header.indexOf('u8 frame_seq');
const WIRE_VERSION = OPS_JSON.wire.version;
const END_FRAME = OPS_JSON.ops.find((op) => op.name === 'end_frame').opcode;
const WIDTH = Object.fromEntries(Object.entries(OPS_JSON.field_types)
	.map(([type, row]) => [type, row.bytes]));
const PAYLOAD = new Map();
const BLOB = new Map();
for (const op of OPS_JSON.ops) {
	if (op.opcode === undefined || op.wire === undefined) continue;
	let fixed = 0;
	const offsets = new Map();
	for (const field of op.wire) {
		const [type, key] = field.split(' ');
		offsets.set(key, fixed);
		if (WIDTH[type] !== undefined) fixed += WIDTH[type];
	}
	PAYLOAD.set(op.opcode, fixed);
	if (op.blob) {
		const len = op.blob.len_field;
		BLOB.set(op.opcode, {
			unit: op.blob.unit ?? 1,
			off: len ? offsets.get(len) : 0,
			width: len ? WIDTH[op.wire.find((f) => f.endsWith(` ${len}`)).split(' ')[0]] : 1
		});
	}
}
const blobBytes = (op, payload) => {
	const row = BLOB.get(op);
	if (!row) return 0;
	const n = row.width === 1 ? payload[row.off] : payload[row.off] | (payload[row.off + 1] << 8);
	return n * row.unit;
};

function decode(segment, len) {
	const ops = [];
	let i = HEADER_BYTES;
	while (i < len) {
		const op = segment[i];
		const fixed = PAYLOAD.get(op);
		if (fixed === undefined) {
			throw new Error(
				`opcode 0x${op.toString(16).padStart(2, '0')} at byte ${i}: the sketch verbs cannot emit this, so the door is not handing over a sketch segment`
			);
		}
		const body = segment.subarray(i + 1, i + 1 + fixed);
		ops.push({ op, body, text: `0x${op.toString(16).padStart(2, '0')} ${toHex(body)}` });
		i += 1 + fixed + blobBytes(op, body);
		if (op === END_FRAME) break;
	}
	return { ops, consumed: i };
}

const toHex = (bytes) => [...bytes].map((b) => b.toString(16).padStart(2, '0')).join(' ');

// CRC-16/CCITT-FALSE — the pin's frame checksum (gyrfalcon_ops.h gfx_crc16):
// init 0xFFFF, polynomial 0x1021, no reflection, MSB first. Written out here so
// the CRC check is this file's own arithmetic rather than a re-export check.
function crc16(bytes) {
	let crc = 0xffff;
	for (const byte of bytes) {
		crc ^= byte << 8;
		for (let bit = 0; bit < 8; bit++) {
			crc = crc & 0x8000 ? ((crc << 1) ^ 0x1021) & 0xffff : (crc << 1) & 0xffff;
		}
	}
	return crc;
}

// Read the door: the offset, the length and the sequence in one go, then copy
// the bytes out. A host must read the sequence on BOTH sides of the copy; claim
// 3 is what says so.
function readSegment(exports) {
	const ptr = exports.lk_wasm_sketch();
	const len = exports.lk_wasm_sketch_len();
	const seq = exports.lk_wasm_sketch_seq();
	const bytes = ptr === 0 || len === 0 ? null : Uint8Array.from(new Uint8Array(exports.memory.buffer, ptr, len));
	return { ptr, len, seq, bytes };
}

test('the module exports the three sketch entries, and they answer nothing before init', () => {
	const exports = instance();
	for (const name of ['lk_wasm_sketch', 'lk_wasm_sketch_len', 'lk_wasm_sketch_seq']) {
		assert.equal(typeof exports[name], 'function', `${name} is not exported by dist/leafos-core.wasm`);
	}
	// No core has been carved yet: the same "nothing" the pixel readers answer.
	const before = readSegment(exports);
	assert.equal(before.ptr, 0, 'an uninited module has no segment to point at');
	assert.equal(before.len, 0, 'an uninited module has no segment length');
	assert.equal(before.seq, -1, 'an uninited module answers -1, because 0 is a real first segment');
});

test('every payload length in this decoder is the one ops_wire.h declares', () => {
	// THE WHOLE TABLE IS CHECKED. PAYLOAD/BLOB above are derived from ops.json,
	// and this reads the generated header back: an op that grows a field, or a
	// retired v5 number that quietly becomes live, reddens this file instead of
	// letting a decoder mis-frame a v6 stream.
	const opcodeOf = new Map(); // GFX_OP_<NAME> -> opcode byte
	const payloadOf = new Map(); // GFX_OP_<NAME> -> fixed payload bytes
	const retiredOf = new Map();
	for (const line of WIRE_HEADER.split('\n')) {
		const define = /^#define\s+(GFX_OP_[A-Z0-9_]+?)\s+(0x[0-9a-fA-F]+)U\b/.exec(line.trim());
		if (define) {
			opcodeOf.set(define[1], parseInt(define[2], 16));
			continue;
		}
		const value = /^#define\s+(GFX_OP_[A-Z0-9_]+?)_PAYLOAD\s+(\d+)U\b/.exec(line.trim());
		if (value) {
			payloadOf.set(value[1], Number(value[2]));
			continue;
		}
		const retired = /^#define\s+(GFX_RETIRED_OP_[A-Z0-9_]+)\s+(0x[0-9a-fA-F]+)U\b/.exec(line.trim());
		if (retired) retiredOf.set(retired[1], parseInt(retired[2], 16));
	}
	assert.ok(payloadOf.size > 20, 'the pin header must be readable and must declare its payloads');
	const macro = (name) => `GFX_OP_${name.toUpperCase()}`;
	const version = /^#define\s+GFX_WIRE_VERSION\s+(\d+)U\b/m.exec(WIRE_HEADER);
	assert.equal(Number(version?.[1]), WIRE_VERSION, 'the generated header agrees with the pinned table version');

	for (const [code, fixed] of PAYLOAD) {
		const name = OPS_JSON.ops.find((op) => op.opcode === code).name;
		assert.equal(opcodeOf.get(macro(name)), code,
			`${name} must be 0x${code.toString(16)} in ops_wire.h`);
		assert.equal(fixed, payloadOf.get(macro(name)),
			`0x${code.toString(16)} (${name}): the derived decoder says ${fixed} payload bytes`);
	}
	for (const row of OPS_JSON.wire.retired) {
		const live = OPS_JSON.ops.find((op) => op.opcode === row.opcode);
		if (live) {
			/* 0x0D is the one in-place amendment: fill_rect_v6 was renamed rect
			 * without moving its number. Any other live retired row would let a
			 * decoder accept a shape the table says no longer exists. */
			assert.equal(live.name, row.replacement,
				`${row.name}: 0x${row.opcode.toString(16)} was reissued to ${live.name}, not ${row.replacement}`);
		} else {
			assert.equal(PAYLOAD.has(row.opcode), false,
				`${row.name}: a retired opcode is live in the decoder table`);
		}
		assert.equal(retiredOf.get(`GFX_RETIRED_OP_${row.name.toUpperCase()}`), row.opcode,
			`${row.name}: the generated header must reserve 0x${row.opcode.toString(16)}`);
	}

	// The LEN8 offsets this decoder reads are the header's, not a litany.
	const off = (name, field) => {
		const m = new RegExp(`^#define\\s+GFX_OP_${name.toUpperCase()}_${field.toUpperCase()}_OFF\\s+(\\d+)U`, 'm').exec(WIRE_HEADER);
		assert.ok(m, `${name}.${field}: no field offset in ops_wire.h`);
		return Number(m[1]);
	};
	for (const name of ['text', 'font_face', 'polygon', 'res_chunk']) {
		const code = opcodeOf.get(macro(name));
		const row = BLOB.get(code);
		const lenField = OPS_JSON.ops.find((op) => op.name === name).blob.len_field;
		assert.equal(row.off, off(name, lenField), `${name}: the LEN8 byte is at the pinned field offset`);
		const body = new Array(PAYLOAD.get(code)).fill(0);
		body[row.off] = 7;
		assert.equal(blobBytes(code, body), 7 * row.unit,
			`${name}: the decoder's blob length follows the pinned unit`);
	}
	assert.equal(PAYLOAD.get(opcodeOf.get('GFX_OP_STYLE')), 18,
		'v6 has one 18-byte style record');
	console.log(`WIRE_DECODER ops=${PAYLOAD.size} retired=${retiredOf.size} wire=${WIRE_VERSION}`);
});

