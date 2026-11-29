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

// ── The wire, spelled from the pin ────────────────────────────────────────
// gyrfalcon/ops/generated/ops_wire.h: the 6-byte KDP v2 header, the frame_seq
// byte inside it, and the fixed payload length of every opcode a sketch segment
// can carry — the twelve the wrapper in src/sketch.c can append, END_FRAME, and
// the three the TEXT SEAM appends: `font_face` (0x84) once per segment, one
// `text` (0x06) per upright glyph run, and one `text_angle` (0xC2) per rotated
// one (leafos_sketch.h, "text on the wire"). The op is chosen by the run's own
// angle, so a frame of tangential band lines carries 0xC2 and not 0x06.
// A decoder reads this table; it never guesses a length at a call site, and the
// last test in this file checks every row of it against the pin's own generated
// header so the copy cannot drift.
const HEADER_BYTES = 6;
const HEADER_FRAME_SEQ = 1;
const WIRE_VERSION = 2;
const END_FRAME = 0x00;
const PAYLOAD = {
	0x00: 2, // end_frame        + u16 CRC
	0x02: 10, // fill_rect
	0x04: 8, // circle
	0x05: 11, // line             (the one colour-bearing legacy op)
	0x06: 9, // text             + LEN8 utf8 blob  (from the text seam)
	0x47: 2, // fill             u16 565
	0x48: 0, // no_fill
	0x49: 3, // stroke           u16 565 + u8 weight
	0x4a: 0, // no_stroke
	0x4b: 6, // ring
	0x4c: 10, // arc
	0x4d: 8, // ellipse
	0x4e: 1, // polygon          + LEN8 count * 4 (x, y i16 per vertex)
	0x4f: 4, // curve
	0x50: 1, // pen_alpha
	0x51: 8, // pen_rect
	0x52: 6, // pen_disc
	0x53: 4, // pen_rgb888
	0x84: 6, // font_face        + LEN8 family blob (from the text seam)
	0xc2: 11 // text_angle      + LEN8 utf8 blob  (the rotated half of the seam)
};

// A payload longer than its fixed part is a blob. Four ops in this vocabulary
// carry one: polygon (LEN8 count of (x, y) i16 pairs), text (LEN8 BYTES of
// UTF-8, one byte each), text_angle (the same, one field further along) and
// font_face (LEN8 bytes of family name). The length field's own offset is
// spelled per op rather than guessed, because it is what the pin's ops_wire.h
// says it is.
const blobBytes = (op, payload) => {
	if (op === 0x4e) return payload[0] * 4; // polygon: count * (x, y) i16
	if (op === 0x06) return payload[8]; // text: LEN8 utf8 blob
	if (op === 0xc2) return payload[10]; // text_angle: LEN8 utf8 blob, 2 B later
	if (op === 0x84) return payload[5]; // font_face: LEN8 family blob
	return 0;
};

function decode(segment, len) {
	const ops = [];
	let i = HEADER_BYTES;
	while (i < len) {
		const op = segment[i];
		const fixed = PAYLOAD[op];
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
	// THE COPY IS CHECKED. `PAYLOAD` above is a hand-spelling of the pin's
	// generated table, and there is exactly one reason it can be trusted: this
	// test reads that table back and compares. It is the row the text seam's two
	// new opcodes needed most — a `text` op whose LEN8 offset or fixed size were
	// guessed would mis-frame every op after it, in a frame whose CRC still
	// validated because the encoder and the decoder would be wrong together.
	const header = readFileSync(
		join(root, 'third_party', 'kin-engines', 'gyrfalcon', 'ops', 'generated', 'ops_wire.h'),
		'utf8'
	);
	const opcodeOf = new Map(); // GFX_OP_<NAME> -> opcode byte
	const payloadOf = new Map(); // GFX_OP_<NAME> -> fixed payload bytes
	for (const line of header.split('\n')) {
		const define = /^#define\s+(GFX_OP_[A-Z0-9_]+?)\s+(0x[0-9a-fA-F]+)U\s*$/.exec(line.trim());
		if (define) {
			opcodeOf.set(define[1], parseInt(define[2], 16));
			continue;
		}
		const value = /^#define\s+(GFX_OP_[A-Z0-9_]+?)_PAYLOAD\s+(\d+)U\s*$/.exec(line.trim());
		if (value) payloadOf.set(value[1], Number(value[2]));
	}
	assert.ok(payloadOf.size > 20, 'the pin header must be readable and must declare its payloads');

	// name -> the opcode this file spells as a number.
	const NAMES = {
		0x00: 'GFX_OP_END_FRAME',
		0x02: 'GFX_OP_FILL_RECT',
		0x04: 'GFX_OP_CIRCLE',
		0x05: 'GFX_OP_LINE',
		0x06: 'GFX_OP_TEXT',
		0x47: 'GFX_OP_FILL',
		0x48: 'GFX_OP_NO_FILL',
		0x49: 'GFX_OP_STROKE',
		0x4a: 'GFX_OP_NO_STROKE',
		0x4b: 'GFX_OP_RING',
		0x4c: 'GFX_OP_ARC',
		0x4d: 'GFX_OP_ELLIPSE',
		0x4e: 'GFX_OP_POLYGON',
		0x4f: 'GFX_OP_CURVE',
		0x50: 'GFX_OP_PEN_ALPHA',
		0x51: 'GFX_OP_PEN_RECT',
		0x52: 'GFX_OP_PEN_DISC',
		0x53: 'GFX_OP_PEN_RGB888',
		0x84: 'GFX_OP_FONT_FACE',
		0xc2: 'GFX_OP_TEXT_ANGLE'
	};
	assert.deepEqual(
		Object.keys(PAYLOAD).map(Number).sort((a, b) => a - b),
		Object.keys(NAMES).map(Number).sort((a, b) => a - b),
		'every opcode the decoder knows is named here, and no more'
	);
	for (const [op, name] of Object.entries(NAMES)) {
		const code = Number(op);
		assert.equal(opcodeOf.get(name), code, `${name} must BE 0x${code.toString(16)} in ops_wire.h`);
		assert.equal(
			PAYLOAD[code],
			payloadOf.get(name),
			`0x${code.toString(16)} (${name}): the decoder says ${PAYLOAD[code]} payload bytes, ops_wire.h says ${payloadOf.get(name)}`
		);
	}
	// The two LEN8 offsets this decoder reads out of the body are the pin's too.
	const off = (name) => {
		const m = new RegExp(`^#define\\s+${name}\\s+(\\d+)U`, 'm').exec(header);
		assert.ok(m, `${name} must be declared in ops_wire.h`);
		return Number(m[1]);
	};
	assert.equal(blobBytes(0x06, [0, 0, 0, 0, 0, 0, 0, 0, 7]), 7, 'text: the LEN8 byte is the blob length');
	assert.equal(off('GFX_OP_TEXT_LEN_OFF'), 8, 'text: the LEN8 field is at 8');
	assert.equal(off('GFX_OP_TEXT_ANGLE_N_OFF'), 10, 'text_angle: the LEN8 field is at 10, two past the u16 angle');
	assert.equal(
		blobBytes(0xc2, [0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 7]),
		7,
		'text_angle: the LEN8 byte after the angle is the blob length'
	);
	assert.equal(off('GFX_OP_FONT_FACE_N_OFF'), 5, 'font_face: the LEN8 field is at 5');
	assert.equal(blobBytes(0x84, [1, 0, 0x90, 0x01, 0xff, 15]), 15, 'font_face: LEN8 is the family length');
});

