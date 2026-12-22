/* leafos-as-world.test.mjs — the creative-template seam gate.
 *
 * The six page suites pin that the pages draw from live facts. This suite pins
 * a DIFFERENT property: the facts are the CORE'S OWN state record, which the
 * tick emits and the sketch reads through the pin's generated walk — no
 * capture-derived page input and no hand-mirrored side block. It compiles the
 * SHIPPED importing entry through tools/sketch-host.mjs (exact import set, core
 * still free of imports), builds a core FROM THIS SOURCE (the committed
 * artefact is the last release's and cannot export a door it has not
 * published), and reads the framed C segment the host copies back.
 *
 * It also proves the contracts a page cannot see for itself: the 30 Hz
 * presentation rule, that "no state" is a NAMED answer whose picture is the
 * documented defaults — two different shell records with no core record draw
 * the SAME frame, so no stale fact can reach a pixel — and that the cover a
 * tile blits is the SHELL's bound handle from state_host.cover, never one the
 * sketch invented.
 */
import test from "node:test";
import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import {
  API, compileSketch, buildCore, createCore, instantiateSketch,
  assertCoreFreestanding, assertShippedImportSet, appendStateHost,
  decodeStateCore, decodeRecord, frameBytes, rgba, RECORDS
} from "../tools/sketch-host.mjs";
import { OPS, fixedPayloadSize } from '../third_party/kin-engines/kdp/ops/generated/ops_host.mjs';
import { root } from './harness.mjs';

/* The authored record's CRC is the STORE's reflected CRC-32, read from the
 * one AS implementation; the host's published bytes must carry it unchanged. */
const CRC_SOURCE = fs.readFileSync(
  path.join(root, 'src', 'world_author.ts'), 'utf8');
const CRC_POLY = (() => {
  const match = /0xEDB88320/i.exec(CRC_SOURCE);
  assert.ok(match, 'src/world_author.ts must name the reflected CRC-32 polynomial');
  return Number(match[0]);
})();
function crc32(bytes) {
  let sum = 0xffffffff;
  for (const byte of bytes) {
    sum ^= byte;
    for (let bit = 0; bit < 8; bit++)
      sum = (sum >>> 1) ^ ((sum & 1) ? CRC_POLY : 0);
  }
  return (sum ^ 0xffffffff) >>> 0;
}
const le32 = (bytes) => bytes.reduce((v, b, i) => v | (b << (8 * i)), 0);

/* Op sizes are DERIVED from the pinned table, not restated here. A hand-kept
 * copy is how a retired opcode (0x06 text, 0x07 blit, 0x51 pen_rect, 0x52
 * pen_disc, 0xC2 text_angle) outlived the wire change that removed it and made
 * a correct segment look malformed. `blob` rows carry a u8 length field, so
 * their length is fixed + that byte's value; a FIXED blob (v8 transform's
 * nine Q16 words) has no length byte and is the table's fixed count. */
const OPS_JSON = JSON.parse(
  fs.readFileSync(path.join(root, 'third_party', 'kin-engines', 'kdp', 'ops', 'ops.json'), 'utf8')
);
/* The generated view is the single definition of opcode and field width. Blob
 * metadata and the retirement list stay direct ops.json reads: the generated
 * view does not carry either. */
const width = (type) => {
  const n = fixedPayloadSize({ wire: [`${type} _`] });
  return n >= 0 ? n : 0;
};
const blobOf = (op) => OPS_JSON.ops.find((row) => row.name === op.name)?.blob;
const OP_LEN = new Map();
for (const op of OPS) {
  if (op.opcode === undefined || op.opcode === null) continue;
  const blob = blobOf(op);
  let fixed = 0;
  let lenAt = 0;
  for (const field of op.wire ?? []) {
    const [type, name] = field.split(' ');
    if (blob && blob.len_field === name) lenAt = fixed;
    fixed += width(type);
  }
  OP_LEN.set(op.opcode, blob
    ? { fixed, blob: true, lenAt, blobBytes: blob.fixed ?? null }
    : { fixed, blob: false });
}
/* Names are the authority; a number typed here is how a retired opcode outlives
 * the table that retired it. */
const CODE = (name) => {
  const value = OPS.find((entry) => entry.name === name)?.opcode;
  assert.ok(value !== undefined, `the pinned table has no ${name} opcode`);
  return value;
};
const RETIRED = (name) => {
  const row = OPS_JSON.wire.retired.find((r) => r.name === name);
  assert.ok(row, `${name} is not a named retirement in the pinned table`);
  return row.opcode;
};
const STYLE_OFF = (field) => {
  const style = OPS.find((op) => op.name === 'style');
  let at = 0;
  for (const entry of style.wire) {
    const [type, name] = entry.split(' ');
    if (name === field) return at;
    at += width(type);
  }
  assert.fail(`the pinned style record has no ${field} field`);
};
/* The v6 style mask's stroke bit, from the pin's pen header (not a literal). */
const STROKE_ON = (() => {
  const header = fs.readFileSync(path.join(root, 'third_party', 'kin-engines',
    'gyrfalcon', 'include', 'gyrfalcon_color.h'), 'utf8');
  const m = /^#define\s+LK_STYLE_STROKE_ON\s+(0x[0-9a-fA-F]+)U/m.exec(header);
  assert.ok(m, 'the pinned pen header declares LK_STYLE_STROKE_ON');
  return Number(m[1]);
})();

function opLength(op, bytes, at) {
  const row = OP_LEN.get(op);
  assert.ok(row !== undefined, `opcode 0x${op.toString(16)} is not in the pinned table`);
  if (op === 0x00) return 3; /* END_FRAME: opcode + u16 CRC, not a payload */
  if (!row.blob) return 1 + row.fixed;
  if (row.blobBytes !== null) return 1 + row.fixed + row.blobBytes;
  /* `at` is the payload start; the length field sits at its own offset. */
  return 1 + row.fixed + bytes[at + row.lenAt];
}

function opSpans(bytes) {
  const spans = [];
  let p = 0;
  while (p + 2 <= bytes.length) {
    const size = bytes[p] | (bytes[p + 1] << 8);
    p += 2;
    const end = p + size;
    assert.ok(size >= 9 && end <= bytes.length, `bad segment at ${p - 2}: size=${size}`);
    let q = p + 6; /* the six header bytes are framing, not ops */
    while (q < end) {
      const op = bytes[q];
      const len = opLength(op, bytes, q + 1);
      assert.ok(q + len <= end, `op 0x${op.toString(16)} overruns its segment`);
      spans.push({ op, start: q, len });
      q += len;
      if (op === 0x00) break;
    }
    assert.equal(q, end, `segment does not end at an op boundary (${q} vs ${end})`);
    p = end;
  }
  assert.equal(p, bytes.length, "op stream consumed exactly");
  return spans;
}

/* ONE build and ONE shipped-entry compile for this file. Both are lazy paths:
 * each test instantiates a FRESH core and guest from the same bytes. */
let corePath;
const builtCorePath = () => (corePath ??= buildCore());
let entryWasm;
const shippedEntry = () => (entryWasm ??= compileSketch(path.join(root, 'src', 'entry.ts'), 'as-world'));

/* The lane bridge is gone: the shipped World view only holds bytes and ink
 * views, and hands both read phases to the store's ONE fill method. */
test("the shipped World view delegates every fill to the store's one method", () => {
  const world = fs.readFileSync(path.join(root, 'src', 'world.ts'), 'utf8');
  assert.doesNotMatch(world, /core_lane_adapter|adoptCoreLanes|adoptHostLanes/,
    "the deleted C-lane adapter is not referenced by the World view");
  assert.match(world, /authoredWorld\(\)\.adoptLanes\(/,
    "the view hands its lane bytes to the ONE fill method");
  assert.doesNotMatch(world, /\.imu(?:AzimuthBam16|RadiusQ16)\s*=/,
    "the view never writes an authored fact");
});

test("the core emits its own state record and the sketch draws from it", async () => {
  const wasm = shippedEntry();
  const module = new WebAssembly.Module(fs.readFileSync(wasm));
  assertShippedImportSet(module);
  const core = await createCore(builtCorePath());
  assertCoreFreestanding(core.module);
  const sketch = await instantiateSketch(module, core);
  const x = sketch.exports;
  for (const name of ["present", "draw", "drawPage", "input_ptr", "ops_ptr",
                      "ops_len", "state_ptr", "state_cap", "state_len",
                      "motion_ptr", "motion_cap", "motion_len",
                      "state_present", "screen", "active_sketch",
                      "presented_ticks", "abi", "memory"]) {
    assert.ok(x[name], `the module exports ${name}`);
  }
  /* The handshake is the COMPILED guest's answer, not a source literal: the
   * host compares this number with lk_wasm_abi() before it binds. */
  assert.equal(x.abi(), API.abi, "the guest abi() is the door table's abi");
  /* The channel is one region: all three lanes always fit, so the guest buffer is
   * the core's own capacity and never a guess. */
  assert.equal(x.state_cap(), 384, "the state channel's capacity is LK_STATE_ARENA_BYTES");
  assert.equal(x.state_present(), 0, "nothing has been read yet");
  assert.equal(x.screen(), -1, "no screen before the first read");

  /* One logical tick of the core, then the shell's half, then present. */
  core.exports.lk_wasm_tick();
  const total = appendStateHost(core, { accent: rgba(80, 140, 255), label: "KIN" });
  assert.ok(total > 0, "the shell's append lands");

  const fullLen = x.present(0);
  assert.ok(fullLen > 0, `present(0) returned ${fullLen}`);
  assert.equal(x.overflow(), 0, "the sketch did not overflow");
  assert.equal(x.state_present(), 1, "the core's record is present");
  assert.equal(x.state_len() + x.motion_len(), total,
    "the two lane reads carry exactly the bytes the core emitted");
  assert.equal(sketch.crossings.byName.lk_wasm_state_read_lane, 2,
    "one core|host read and one motion-only read per present");
  assert.equal(sketch.crossings.byName.lk_wasm_state_read ?? 0, 0,
    "the old whole-state read must not remain");
  assert.equal(x.screen(), 0, "the router read the live screen fact");
  assert.equal(x.active_sketch(), 0, "HOME is the active sketch");
  assert.equal(x.presented_ticks(), 1, "tick 0 was presented once");

  /* THE ONE GUEST→HOST FACT DOOR. The host receives the AS store's OWN
   * TLV+CRC bytes, not a C lane and not a re-encode: its field walk and its
   * CRC are the authored record's, and the value is the fact the guest read.
   */
  const authoredDoor = sketch.host.lk_wasm_world_authored;
  assert.equal(sketch.crossings.byName.lk_wasm_world_authored, 1,
    "one authored-world publish per presented tick");
  assert.equal(authoredDoor.published.present, 1,
    "the guest named the core lane as present");
  const authoredBytes = authoredDoor.published.bytes;
  assert.equal(authoredBytes.length, authoredDoor.published.len,
    "the host received exactly the bytes the door was handed");
  const authoredCrc = new DataView(authoredBytes.buffer, authoredBytes.byteOffset,
    authoredBytes.byteLength).getUint32(authoredBytes.length - 4, true);
  assert.equal(authoredCrc, crc32(authoredBytes.subarray(0, authoredBytes.length - 4)),
    "the published record's CRC covers exactly the authored TLV bytes");
  const authoredFields = decodeRecord("state_core",
    authoredBytes.subarray(0, authoredBytes.length - 4)).fields;
  assert.equal(le32(authoredFields.screen), core.exports.lk_wasm_screen() >>> 0,
    "an authored fact reached the host side through the door");
  assert.equal(le32(authoredFields.playing), core.exports.lk_wasm_playing() >>> 0,
    "the host's published record carries the guest's playing fact");
  console.log(`AUTHORED_DOOR bytes=${authoredBytes.length} present=${authoredDoor.published.present} ` +
              `screen=${le32(authoredFields.screen)} playing=${le32(authoredFields.playing)} ` +
              `publishes=${sketch.crossings.byName.lk_wasm_world_authored}`);

  const full = frameBytes(sketch, fullLen);
  const fullOps = opSpans(full);
  const seen = new Set(fullOps.map((s) => s.op));
  /* HOME: a clear, the style records, its ring arcs, the upright KIN text run
   * (scoped by push/pop), the tick-driven rect and the frame end. v6 has no
   * rotated-text verb, so a tick-derived angle emitted nothing at all; the
   * page now asks for angle 0 and the retired text_run verb stays retired. */
  const wanted = ['clear', 'style', 'push', 'pop', 'text', 'rect', 'arc',
                  'end_frame'].map(CODE);
  for (const op of wanted) {
    assert.ok(seen.has(op), `the sketch emitted ${op.toString(16)} (${op}); saw ${[...seen].map((v) => v.toString(16)).join(',')}`);
  }
  assert.ok(seen.size >= wanted.length,
    'HOME draws its ring and wash through the one style record');
  assert.ok(!seen.has(RETIRED('text_run')) && seen.has(CODE('text')),
    "the upright text op is v6's geometry-only text, not a retired text_run");
  assert.ok(!seen.has(0x57) && !seen.has(RETIRED('coverage_blit')),
            "no page-capture magic or retired coverage blob entered the op stream");

  /* THE RECORD IS THE CORE'S, decoded with the pin's own reader: the values the
   * page drew are the values the core's readers answer. */
  const fields = decodeStateCore(core);
  assert.ok(fields, "the core lane decodes");
  const u32 = (bytes) => bytes.reduce((v, b, i) => v | (b << (8 * i)), 0);
  assert.equal(u32(fields.screen), core.exports.lk_wasm_screen() >>> 0,
    "screen field = lk_wasm_screen");
  assert.equal(u32(fields.playing), core.exports.lk_wasm_playing() >>> 0,
    "playing field = lk_wasm_playing");
  assert.equal(u32(fields.volume), core.exports.lk_wasm_volume() >>> 0,
    "volume field = lk_wasm_volume");
  assert.equal(u32(fields.media_pos), core.exports.lk_wasm_media_position() >>> 0,
    "media_pos field = lk_wasm_media_position");
  assert.equal(u32(fields.seek), core.exports.lk_wasm_seek() >>> 0,
    "seek field = lk_wasm_seek");
  assert.equal(u32(fields.reason), core.exports.lk_wasm_last_reason() >>> 0,
    "reason field = lk_wasm_last_reason");

  /* A core verb moves the record, and the page sees it: the transport toggle
   * is a verb with no screen in the way (the addressless tap was REFUSED off
   * PLAYING). */
  const playingBefore = u32(fields.playing);
  assert.equal(core.exports.lk_wasm_toggle_play(), playingBefore === 0 ? 1 : 0,
    "toggle_play answers the state it left");
  core.exports.lk_wasm_tick();
  assert.equal(u32(decodeStateCore(core).playing), playingBefore === 0 ? 1 : 0,
    "the record carries the toggle");

  /* 30 Hz, not 60: odd and repeated ticks are refused by name. */
  assert.equal(x.present(1), -5, "an odd logical tick is not a presentation tick");
  assert.equal(x.presented_ticks(), 1, "a refused tick is not counted");
  assert.equal(sketch.crossings.byName.lk_wasm_world_authored, 1,
    "a refused tick publishes no new authored fact");

  const baseLen = x.present(2);
  assert.ok(baseLen > 0, `present(2) returned ${baseLen}`);
  const movedFields = decodeRecord("state_core",
    authoredDoor.published.bytes.subarray(0, authoredDoor.published.len - 4)).fields;
  assert.equal(le32(movedFields.playing), playingBefore === 0 ? 1 : 0,
    "the host's published record carries the NEW authored fact");
  assert.notDeepEqual([...authoredDoor.published.bytes], [...authoredBytes],
    "the second publish replaced the first record, not cached it");
  assert.equal(x.presented_ticks(), 2, "tick 2 was presented");
  assert.equal(x.present(2), -5, "a repeated tick is refused");
  const base = frameBytes(sketch, baseLen);

  /* One 30 Hz presentation later: v7 can rotate a run, but HOME asks for angle
   * 0, so the KIN label stays upright and the tick cannot move glyph bytes.
   * The shell's ink lane is the only thing that may change the picture here,
   * and it reaches pixels through the ONE style record. */
  const changedLen = x.present(4);
  assert.equal(changedLen, baseLen, "the presentation does not resize the frame");
  const changed = frameBytes(sketch, changedLen);
  const diffs = [];
  for (let i = 0; i < base.length; i++) if (base[i] !== changed[i]) diffs.push(i);
  const spans = opSpans(base);
  assert.ok(spans.some((s) => s.op === CODE('arc')), 'the ring arcs exist');
  assert.ok(!spans.some((s) => s.op === RETIRED('text_run')),
    'text_run is reserved and never emitted');
  assert.ok(spans.some((s) => s.op === CODE('text')),
    'the KIN label draws upright with its scoped blue stroke');
  const styleSpans = spans.filter((s) => s.op === CODE('style'));
  const endSpans = spans.filter((s) => s.op === CODE('end_frame'));
  assert.ok(styleSpans.length > 0 && endSpans.length > 0,
    'the style record and frame ends exist');
  for (const at of diffs) {
    const inStyle = styleSpans.some((s) => at >= s.start && at < s.start + s.len);
    /* HOME flushes its ring before its medallion, so the mirror has more than
     * one CLOSED segment and each one carries its OWN END_FRAME CRC. */
    const inCrc = endSpans.some((s) => at >= s.start && at < s.start + s.len);
    assert.ok(inStyle || inCrc,
      `byte ${at} changed outside the style record and END_FRAME's CRC`);
  }

  /* The stub runtime must not grow across 40 more presentations: the host's
   * Uint8Array view stays attached and facts never allocate a picture. The
   * shell re-appends its half after every tick, which is the documented
   * contract — a tick takes it away. */
  const bufferBefore = x.memory.buffer;
  for (let tick = 6; tick < 86; tick += 2) {
    core.exports.lk_wasm_tick();
    appendStateHost(core, { accent: rgba(80, 140, 255), label: "KIN" });
    assert.equal(x.present(tick), changedLen, `presentation at tick ${tick} is stable`);
  }
  assert.equal(x.memory.buffer, bufferBefore, "present never grows linear memory");
  assert.equal(x.overflow(), 0, "no overflow across reused presentations");
  assert.equal(x.presented_ticks(), 43, "40 more even ticks were presented");
  console.log(`STATE_PARITY live=1 op_bytes=${fullLen} imports=${sketch.imports.length} ` +
              `crossings=${sketch.crossings.total} mutation_payload_bytes=1 present=30Hz`);
});

test("no state_core lane is a NAMED answer, and the pages draw the documented defaults", async () => {
  const wasm = shippedEntry();
  const module = new WebAssembly.Module(fs.readFileSync(wasm));
  const core = await createCore(builtCorePath());

  /* A core that holds NO record: the copy door answers 0 for the length, which
   * is exactly the condition a page kitchen-sink must survive. Only the door's
   * source is stubbed; every other export is the real core's. */
  const mute = { ...core.exports };
  mute.lk_wasm_state_ptr = () => 0;
  mute.lk_wasm_state_len = () => 0;
  const sketch = await instantiateSketch(module, { ...core, exports: mute });
  const x = sketch.exports;

  core.exports.lk_wasm_tick();
  const len = x.present(0);
  assert.ok(len > 0, "the pages still draw with no record");
  assert.equal(x.state_present(), 0, "the reader reports NO state by name");
  assert.equal(x.state_len(), 0, "nothing was present to read");
  assert.equal(x.motion_len(), 0, "no motion lane was present to read either");
  assert.equal(x.screen(), -1, "no screen fact exists");

  /* THE INKS ARE THE DEFAULTS, not the shell's. pageWash paints the panel from
   * bg and its border from fg, so the two colour words say which source the
   * page read: white on black is the documented default, and the shell below
   * sends dark ink to prove it was ignored. */
  /* v6 puts every ink in the 18-byte style record, so the two defaults are
   * read at the pinned field offsets — never at a retired colour-bearing op. */
  const inkAt = (style, first, count) =>
    Array.from(style.subarray(first, first + count));
  const washInks = (bytes) => {
    const ink = {};
    for (const span of opSpans(bytes)) {
      if (span.op !== CODE('style')) continue;
      const style = bytes.subarray(span.start + 1, span.start + 1 + OP_LEN.get(span.op).fixed);
      const mask = style[STYLE_OFF('mask')];
      if (mask & STROKE_ON) {
        ink.stroke = inkAt(style, STYLE_OFF('stroke_r'), 3);
      }
    }
    return ink;
  };
  const firstInk = washInks(frameBytes(sketch, len));
  assert.deepEqual(firstInk.stroke, [255, 255, 255],
    "the default foreground is white");

  /* The stale-fact proof: the core's own facts moved and the shell's record
   * differs, but with no core lane the SAME defaults are drawn — every wash op
   * is byte-identical, so nothing stale reaches a pixel. */
  core.exports.lk_wasm_volume_set(9);
  core.exports.lk_wasm_media_set(200, 40);
  appendStateHost(core, { fg: rgba(16, 32, 48), accent: rgba(255, 0, 0), layers: 0, label: "ZZZ" });
  const len2 = x.present(2);
  assert.ok(len2 > 0, "the second frame draws");
  assert.equal(x.state_present(), 0, "still no core record");
  assert.equal(x.state_len(), 0, "the shell's lane rides behind the core's");
  assert.deepEqual(washInks(frameBytes(sketch, len2)), firstInk,
    "two different shells, no core record: the DOCUMENTED DEFAULTS, twice");
});

/* THE COVER BLIT, from the field the pin grew for it. A page cannot see the
 * shell's resource table, so `image` names whatever handle the shell put in
 * state_host.cover (id 69). Two halves prove the chain, because a frame alone
 * cannot: an image verb CLOSES the segment it lands in (src/sketch.c
 * lk_sketch_image flushes), so the shipped module's one-segment frame door
 * carries the ops AFTER the blit, not the blit. The READER half below reads the
 * handle out of the record through src/world.ts, and the PAGE half counts the
 * C image door's crossings, which is the only evidence a blit is emitted at
 * all. */

/* One presentation of `screen` on one instance, with the shell's lane carrying
 * `shell`, and how many times the page reached the C image door. */
function makeBlitCounter(core, sketch) {
  const x = sketch.exports;
  return (screen, tick, shell) => {
    assert.equal(core.exports.lk_wasm_screen_req(screen), 0, `screen ${screen} requested`);
    /* Device transitions fade the OLD page out first, so settle the sweep
     * before asserting the destination page's cover crossings. */
    for (let i = 0; i < 31; i++) core.exports.lk_wasm_tick();
    appendStateHost(core, shell);
    /* The C image door is the one crossing; its AS façade name is derived
     * from the door table, not spelled from an older door. */
    const imageDoor = API.imports.find((entry) => entry.as === 'imageScaled');
    assert.ok(imageDoor, 'the door table has no imageScaled façade');
    const before = sketch.crossings.byName[imageDoor.export] ?? 0;
    const len = x.present(tick);
    assert.ok(len > 0, `screen ${screen} emitted no ops`);
    assert.equal(x.overflow(), 0, "the page did not overflow the op arena");
    assert.equal(x.state_present(), 1, "the page read a live record");
    return (sketch.crossings.byName[imageDoor.export] ?? 0) - before;
  };
}

test("the cover a page blits is the SHELL's handle, and absent means no cover", async () => {
  /* The reader: a real channel from a real core, parsed by the same
   * src/world.ts the pages use. The id is the pinned table's, never typed. */
  const coverField = RECORDS.state_host.find((field) => field.name === "cover");
  assert.ok(coverField, "the pinned table declares state_host.cover");
  assert.equal(coverField.id, 69, "cover is id 69 in the pinned table");

  const probeWasm = compileSketch(path.join(root, "tests", "fixtures", "as-cover-probe.ts"), "coverprobe");
  const probe = new WebAssembly.Instance(new WebAssembly.Module(fs.readFileSync(probeWasm)), {});
  const p = probe.exports;
  const core = await createCore(builtCorePath());
  const channel = () => Uint8Array.from(new Uint8Array(core.exports.memory.buffer,
    core.exports.lk_wasm_state_ptr() >>> 0, core.exports.lk_wasm_state_len() | 0));
  const feed = () => {
    const bytes = channel();
    assert.ok(bytes.length > 0 && bytes.length <= p.buf_cap(), `channel of ${bytes.length} B`);
    new Uint8Array(p.memory.buffer, p.buf_ptr() >>> 0, bytes.length).set(bytes);
    return { present: p.present(bytes.length), cover: p.cover(bytes.length) };
  };

  const COVER = 7;
  core.exports.lk_wasm_tick();
  appendStateHost(core, { cover: COVER });
  assert.deepEqual(feed(), { present: 1, cover: COVER },
    "the shell's handle is what the record answers");
  core.exports.lk_wasm_tick();
  appendStateHost(core, {});
  assert.deepEqual(feed(), { present: 1, cover: 0 },
    "a record with no cover field is NO resource, not a handle nobody bound");
  core.exports.lk_wasm_tick();
  appendStateHost(core, { cover: 0 });
  assert.deepEqual(feed(), { present: 1, cover: 0 },
    "handle 0 is the shell's own nothing-bound");
  core.exports.lk_wasm_tick();
  assert.deepEqual(feed(), { present: 1, cover: 0 },
    "the core lane alone carries no host handle");

  /* The pages: the blit is emitted exactly when a handle is bound, on the
   * tiles BROWSE has always covered and in PLAYING's Coverflow box. */
  const wasm = shippedEntry();
  const module = new WebAssembly.Module(fs.readFileSync(wasm));
  assertShippedImportSet(module);
  const worldCore = await createCore(builtCorePath());
  const sketch = await instantiateSketch(module, worldCore);
  const blits = makeBlitCounter(worldCore, sketch);
  assert.equal(blits(1, 0, {}), 0,
    "BROWSE must not blit a cover the shell never bound");
  assert.equal(blits(1, 2, { cover: COVER }), 3,
    "BROWSE blits the bound cover on every other tile");
  assert.equal(blits(2, 4, { cover: COVER }), 1,
    "PLAYING draws one cover in the Coverflow box");
  assert.equal(blits(2, 6, { cover: COVER, layers: 0x01010001 }), 0,
    "a hidden cover layer emits no image op");
  assert.equal(blits(1, 8, { cover: 0 }), 0,
    "handle 0 emits no image op");
  console.log(`COVER_BLIT field=${coverField.id} browse=3 playing=1 ` +
              `state_host_fields=${RECORDS.state_host.length}`);
});

/* THE MIRROR IS THE WHOLE FRAME. An image verb CLOSES its segment, so the
 * frame that carries cover art is MULTI-SEGMENT, and the shipped module used
 * to publish through the segment door — one [u16 length][wire] record, the
 * LAST one, which is the ops AFTER the last blit and none of the blits. The
 * pixels were never affected (the core executes every segment into the one
 * canvas); the recorded frame was. BROWSE-with-cover is the named frame: it
 * blits the bound handle on three tiles, so the frame closes four times.
 *
 * The assertions below hold the mirror against the core's OWN recorder — the
 * bytes the executor was handed — and against the segment door, which still
 * answers exactly the mirror's last record. The old truncation is the failing
 * assertion: a 61 B answer beside a 264 B frame is what this test refuses. */
test("a BROWSE frame with cover art publishes the WHOLE frame, not its last segment", async () => {
  const wasm = shippedEntry();
  const module = new WebAssembly.Module(fs.readFileSync(wasm));
  assertShippedImportSet(module);
  const core = await createCore(builtCorePath());
  const sketch = await instantiateSketch(module, core);
  const x = sketch.exports;

  const COVER = 7;
  assert.equal(core.exports.lk_wasm_screen_req(1), 0, "BROWSE requested");
  /* A whole-frame mirror must show the destination page, not the page that
   * is fading out during the first half of the device transition. */
  for (let i = 0; i < 31; i++) core.exports.lk_wasm_tick();
  appendStateHost(core, { bg: rgba(0, 0, 0), accent: rgba(80, 140, 255), label: "KIN", cover: COVER });
  const len = x.present(0);
  assert.ok(len > 0, `BROWSE-with-cover published ${len} B`);
  assert.equal(x.overflow(), 0, "the mirror was not refused");
  assert.equal(sketch.crossings.byName["lk_wasm_sketch_stream"] > 0, true,
             "the frame leaves through the whole-frame door");

  /* The core's answers: the recorder it filled, and the last CLOSED segment
   * the segment door still names. */
  const recLen = core.exports.lk_wasm_sketch_capture_len() | 0;
  const rec = Uint8Array.from(new Uint8Array(core.exports.memory.buffer,
    core.exports.lk_wasm_sketch_capture_ptr() >>> 0, recLen));
  const lastPtr = core.exports.lk_wasm_sketch() >>> 0;
  const last = Uint8Array.from(new Uint8Array(core.exports.memory.buffer, lastPtr,
    core.exports.lk_wasm_sketch_len() | 0));
  const mirror = frameBytes(sketch, len);
  assert.ok(last.length > 0, "the frame closed at least one segment");

  /* THE TRUNCATION, as the number it would be: [u16 size][one segment]. */
  const segmentDoorBytes = last.length + 2;
  assert.ok(mirror.length > segmentDoorBytes,
    `the mirror is ${mirror.length} B and the segment door's answer ${segmentDoorBytes} B: ` +
    "a covered frame is MULTI-SEGMENT and the last segment is not the frame");
  /* If the segment door came back as the publication path, this is red. */
  assert.notEqual(mirror.length, segmentDoorBytes,
    "the mirror must not be the last segment plus its framing");

  /* The mirror IS every byte the core recorded, in the order it closed them:
   * the ops a mirror consumer reads are the ops that were executed. */
  assert.equal(len, recLen, "the mirror carries every recorded byte");
  assert.deepEqual(Array.from(mirror), Array.from(rec),
    "the published mirror is byte-identical to the core's own recorder");

  /* Every record is a whole closed segment, frame_seq numbered from 0, and
   * the LAST record is what the segment door answers — so that door still
   * works for a consumer that asks for it and it cannot disagree with the
   * mirror it is a suffix of. */
  const records = [];
  for (let at = 0; at < mirror.length;) {
    const size = mirror[at] | (mirror[at + 1] << 8);
    assert.ok(size >= 9, `record at ${at} is ${size} B, shorter than a wire header`);
    records.push({ at, size, seq: mirror[at + 3] });
    at += 2 + size;
    assert.ok(at <= mirror.length, "the walk ends on a record boundary");
  }
  assert.ok(records.length >= 2,
    `BROWSE-with-cover closes several segments, saw ${records.length}`);
  assert.equal(x.ops_segments(), records.length,
    "ops_segments counts the records the mirror publishes");
  assert.deepEqual(records.map((r) => r.seq), records.map((_, i) => i),
    "the records are the core's frame_seq 0..N-1 in order");
  assert.equal(core.exports.lk_wasm_sketch_seq(), records[records.length - 1].seq,
    "the segment door's seq is the mirror's last record");
  const tail = records[records.length - 1];
  assert.deepEqual(Array.from(mirror.subarray(tail.at + 2)), Array.from(last),
    "the segment door answers the whole-frame mirror's last record");

  /* The op sequence is whole too: the blits live in the EARLIER records, so
   * the truncation drops them and this count is what catches it. */
  const ops = opSpans(mirror);
  const tailOps = opSpans(mirror.subarray(tail.at));
  assert.ok(ops.length > tailOps.length,
    `the frame executed ${ops.length} ops of which ${tailOps.length} are in its last segment`);
  const imageOp = CODE('image');
  assert.ok(ops.some((s) => s.op === imageOp),
    `the frame carries the cover blit (0x${imageOp.toString(16)} image), which the last segment does not`);
  assert.ok(!tailOps.some((s) => s.op === imageOp),
    "the blits are in earlier records: a segment-door mirror has none of them");

  /* And the mirror is a stream the core itself executes: replaying it is
   * accepted, which a truncated multi-segment frame would also be — the
   * numbers above, not the acceptance, are what prove it whole. */
  const dst = core.exports.lk_wasm_heap_base() >>> 0;
  assert.ok(dst > 0, "the heap base is a usable linear-memory offset");
  if (dst + mirror.length > core.exports.memory.buffer.byteLength) core.exports.memory.grow(1);
  new Uint8Array(core.exports.memory.buffer).set(mirror, dst);
  assert.equal(core.exports.lk_wasm_replay_ops(dst, mirror.length), 0,
    "the whole-frame mirror is a stream lk_wasm_replay_ops executes");
  console.log(`MIRROR_WHOLE frame=BROWSE+cover segments=${records.length} ` +
              `bytes=${len} last_segment_bytes=${segmentDoorBytes} ops=${ops.length} ` +
              `tail_ops=${tailOps.length}`);
});
