// tests/leafos-as-wire-golden.test.mjs — the AS golden's LIVE coverage row.
//
// The old sweep claim was "11 opcodes missing because there is no AS writer,
// and the gap is gated by AS_WRITER_GAP". Both the writer and that generator
// gate were deleted (afb4bcb, f9b79b5), so there is no live writer to sweep.
// tests/fixtures/as-wire-emit.golden.json is now a FROZEN replay corpus, read
// only by the release-only determinism row in tests/release/leafos-wasm.test.mjs.
// Its coverage is named below, not inferred from a writer that no longer exists.
//
// This row refuses: an opcode in a frame the pinned op table does not declare;
// a declared writer op that is neither in the frozen corpus nor in
// FROZEN_ABSENT; a stale FROZEN_ABSENT entry once an op appears; and a frame
// whose bytes, digest, version, flags, CRC or opcode list drift. The authority
// is third_party/kin-engines/gyrfalcon/ops/ops.json (AGENTS.md §3), read only.
import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { test } from 'node:test';
import { fileURLToPath } from 'node:url';

const root = fileURLToPath(new URL('..', import.meta.url));
const GOLDEN = join(root, 'tests', 'fixtures', 'as-wire-emit.golden.json');
const OPS_JSON = join(root, 'third_party', 'kin-engines', 'gyrfalcon', 'ops', 'ops.json');

const hex = (opcode) => `0x${opcode.toString(16).padStart(2, '0')}`;

// Ops with no AS writer when the corpus was captured: three verbs with no
// engine row, five shell-driven state/clip/transform ops, and two input ops.
// A live writer returning must add these to a NEW golden and delete the name.
// At wire v7 the consolidated text op and the unified rect number are also
// absent: the frozen frames still name the retired rect_v6 number, and no
// frame carries a text or text_shadow op. A live writer must add them to a NEW
// golden rather than rewrite the historical bytes.
const FROZEN_ABSENT = new Set([
	'rect',
	'text_shadow',
	'gradient_linear',
	'gradient_radial',
	'transform',
	'polygon',
	'curve',
	'res_declare',
	'res_chunk',
	'res_commit',
	'res_evict',
	'font_face',
	'input_desc',
	'input_state',
	'text',
	'point',
	'coverage_blit',
	'image',
]);

// Re-mapped to the pin's unified shape rows: fill_rect/round_rect/rect_outline
// -> rect, circle -> ellipse (rx == ry). The final frame's ring became an
// ellipse too (rx == ry): a ring under a fill-only style counts an op but
// leaves the panel empty, so the whole replay ended on the pre-op frame.
// Every other byte and the framing are the historical capture; the CRCs and
// digests were re-derived. The corpus is a v6 capture: at v7 its 0x0D row is
// retired (rect_v6) and the decoder would refuse the frame before reading an
// op. This reader keeps the bytes and walks them with the historical layout
// ONLY; it never claims a v7 decoder accepts them.
const HISTORICAL_WIRE = 6;
// The v6 rect row was i16 x,y · u16 w,h · u32 reserved · u8 radius (13 bytes);
// the pin's retired catalogue names it rect_v6. This entry exists solely so
// the frozen v6 frames can be walked without changing one byte of them.
const HISTORICAL_V6_RECT_BYTES = 13;
const SHA = {
	writer: '2bffff8a7415a1f46c743e877d47503ca3fcae1ae36846343481cafd7013226a',
	graphics: '5926eb0700815e0c3b213d25d860cec939d7be979e2d55f5dee031cfb8d2d1c3'
};

function golden() {
	return JSON.parse(readFileSync(GOLDEN, 'utf8'));
}

function opsDoc() {
	return JSON.parse(readFileSync(OPS_JSON, 'utf8'));
}

function declaredWriters(doc) {
	return new Map(
		doc.ops
			.filter((op) => op.opcode !== undefined && op.wire && op.emit !== false)
			.map((op) => [hex(op.opcode), op.name]),
	);
}

function crc16(frame) {
	let sum = 0xffff;
	for (let i = 6; i < frame.length - 3; i++) {
		sum ^= frame[i] << 8;
		for (let bit = 0; bit < 8; bit++) {
			sum = (sum & 0x8000) !== 0 ? ((sum << 1) ^ 0x1021) & 0xffff : (sum << 1) & 0xffff;
		}
	}
	return sum;
}

// Payload widths come from the pinned table, never from a switch in this test.
function payloadSize(op, widths, frame, at) {
	if (op.opcode === 0) return 0; // END_FRAME's two bytes are the CRC.
	let fixed = 0;
	const offsets = new Map();
	for (const field of op.wire ?? []) {
		const [type, name] = field.split(' ');
		if (type === 'blob') continue;
		const bytes = widths.get(type);
		assert.ok(bytes, `the pinned table has no width for ${type} in ${op.name}`);
		offsets.set(name, { at: fixed, bytes });
		fixed += bytes;
	}
	if (!op.blob) return fixed;
	if (op.blob.fixed !== undefined) return fixed + op.blob.fixed;
	const len = offsets.get(op.blob.len_field);
	assert.ok(len, `${op.name}: blob length field ${op.blob.len_field} is not in its wire row`);
	const p = at + 1 + len.at;
	assert.ok(p + len.bytes <= frame.length - 3, `${op.name}: blob length overruns the frame`);
	const count = len.bytes === 1 ? frame[p] : frame.readUInt16LE(p);
	return fixed + count * op.blob.unit;
}

// Re-walk every committed frame against the table: a stale opcode list or a
// corrupt frame is a failure, not a golden that a test happens to still replay.
function checkSection(name, section, doc) {
	assert.ok(section && Array.isArray(section.frames) && section.frames.length > 0, `${name}: no frames`);
	assert.ok(section.wireVersion === doc.wire.version ||
		section.wireVersion === HISTORICAL_WIRE,
	`${name}: neither the pinned wire nor the frozen historical wire`);
	const ops = new Map(doc.ops.filter((op) => op.opcode !== undefined && op.wire).map((op) => [op.opcode, op]));
	const historical = new Map([[0x0d, HISTORICAL_V6_RECT_BYTES]]);
	const retired = new Map(doc.wire.retired.map((row) => [row.opcode, row.name]));
	const widths = new Map(Object.entries(doc.field_types).map(([type, row]) => [type, row.bytes]));
	const frames = section.frames.map((value) => Buffer.from(value, 'hex'));
	const parts = [];
	for (const frame of frames) parts.push(Buffer.from([frame.length & 0xff, (frame.length >> 8) & 0xff]), frame);
	const stream = Buffer.concat(parts);
	assert.equal(section.segments, frames.length, `${name}: segment count drifted`);
	assert.equal(stream.length, section.bytes, `${name}: byte count drifted`);
	assert.equal(createHash('sha256').update(stream).digest('hex'), section.sha256, `${name}: stream digest drifted`);

	const seen = new Set();
	for (const frame of frames) {
		assert.ok(frame.length >= 9, `${name}: truncated frame`);
		assert.equal(frame[0], section.wireVersion, `${name}: frame version is not the corpus' declared wire version`);
		assert.equal(frame[4] & 1, 0, `${name}: golden frames use the flag-clear dialect`);
		assert.equal(frame[frame.length - 3], 0, `${name}: END_FRAME is not last`);
		assert.equal(frame.readUInt16LE(frame.length - 2), crc16(frame), `${name}: frame CRC mismatch`);
		let at = doc.wire.header_bytes;
		for (;;) {
			const opcode = frame[at];
			const op = ops.get(opcode);
			if (!op && section.wireVersion === HISTORICAL_WIRE &&
				historical.has(opcode)) {
				assert.ok(retired.has(opcode),
					`${name}: historical ${hex(opcode)} is not a retired row of the pin`);
				seen.add(hex(opcode));
				at += 1 + historical.get(opcode);
				assert.ok(at <= frame.length - 3,
					`${name}: historical ${hex(opcode)} overruns END_FRAME`);
				continue;
			}
			assert.ok(op, `${name}: opcode ${hex(opcode)} is absent from the pinned op table`);
			seen.add(hex(opcode));
			if (opcode === 0) break;
			at += 1 + payloadSize(op, widths, frame, at);
			assert.ok(at <= frame.length - 3, `${name}: ${op.name} overruns END_FRAME`);
		}
		assert.equal(at, frame.length - 3, `${name}: op walk must land exactly on END_FRAME`);
	}
	const walked = [...seen].sort((a, b) => parseInt(a.slice(2), 16) - parseInt(b.slice(2), 16));
	assert.deepEqual(walked, section.opcodes, `${name}: declared opcode list no longer matches the frames`);
	return new Set(walked);
}

// The frozen absence list is a refusal, not a permission to forget an op.
function checkCoverage(writerCodes, doc) {
	const writers = declaredWriters(doc);
	const absent = [...writers].filter(([code]) => !writerCodes.has(code));
	const stale = [...FROZEN_ABSENT].filter((name) => !absent.some(([, opName]) => opName === name));
	assert.deepEqual(stale, [], `FROZEN_ABSENT is stale; these ops are in the golden: ${stale.join(', ')}`);
	const unexpected = absent.filter(([, name]) => !FROZEN_ABSENT.has(name));
	assert.deepEqual(
		unexpected.map(([code, name]) => `${code} ${name}`),
		[],
		`declared writer op(s) absent from the frozen corpus and from FROZEN_ABSENT: ${unexpected.map(([code, name]) => `${code} ${name}`).join(', ')}`,
	);
}

test('as-wire golden: frozen replay corpus, declared opcodes only, coverage pinned', () => {
	const doc = opsDoc();
	const corpus = golden();
	/* The corpus is a FROZEN v6 capture. Its bytes stay historical: the framing
	 * version is checked against the corpus' own declaration, not silently
	 * rewritten to the pinned v7, and its retired 0x0D row is walked only with
	 * the v6 layout above. Active opcodes are still checked against v7. */
	assert.equal(corpus.writer.wireVersion, HISTORICAL_WIRE, 'writer corpus wire version');
	assert.equal(corpus.graphics.wireVersion, HISTORICAL_WIRE, 'graphics corpus wire version');
	assert.equal(corpus.writer.sha256, SHA.writer, 'writer corpus bytes changed');
	assert.equal(corpus.graphics.sha256, SHA.graphics, 'graphics corpus bytes changed');

	const writerCodes = checkSection('writer', corpus.writer, doc);
	const graphicsCodes = checkSection('graphics', corpus.graphics, doc);
	assert.equal(writerCodes.size, 15, 'writer corpus coverage changed');
	assert.equal(graphicsCodes.size, 6, 'graphics corpus coverage changed');
	checkCoverage(writerCodes, doc);
	console.log(`AS_GOLDEN writer=${writerCodes.size} graphics=${graphicsCodes.size} frozen_absent=${FROZEN_ABSENT.size}`);
});

test('the coverage refusals fire on an undeclared opcode and a new uncovered writer op', () => {
	const doc = opsDoc();
	const corpus = golden();
	const frame = Buffer.from(corpus.graphics.frames[1], 'hex');
	frame[6] = 0xff;
	frame.writeUInt16LE(crc16(frame), frame.length - 2);
	const stream = Buffer.concat([Buffer.from([frame.length & 0xff, (frame.length >> 8) & 0xff]), frame]);
	assert.throws(
		() => checkSection('graphics', {
			...corpus.graphics,
			frames: [frame.toString('hex')],
			segments: 1,
			bytes: stream.length,
			sha256: createHash('sha256').update(stream).digest('hex')
		}, doc),
		/0xff is absent from the pinned op table/,
	);

	const synthetic = structuredClone(doc);
	synthetic.ops.push({ name: 'future_draw', opcode: 0xfe, kind: 'draw', wire: ['u8 value'] });
	assert.throws(
		() => checkCoverage(new Set(), synthetic),
		/future_draw/,
		'a future writer op must not be silently absent from the corpus',
	);
});
