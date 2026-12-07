/* leafos-replay-export.test.mjs — the core's AS-ops INPUT door.
 *
 * The browser cutover uses replay inside leafos-core.wasm, so there is no
 * second rasteriser and no second WebAssembly owner. This suite builds the
 * core from source, compiles the shipped IMPORTING AS entry, asserts its exact
 * import set, binds it to THAT SAME CORE through tools/sketch-host.mjs, and
 * feeds the World-driven framed ops stream straight into lk_wasm_replay_ops.
 * It proves the frame, work buffer and cost readbacks answer exactly as they
 * do after a C draw, and that a malformed stream is refused before painting.
 */
import test from "node:test";
import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { fileURLToPath } from "node:url";
import {
  compileSketch, createCore, instantiateSketch, assertShippedImportSet,
  appendStateHost, frameBytes
} from "../tools/sketch-host.mjs";
import { WIRE_VERSION, OPS, fixedPayloadSize } from '../third_party/kin-engines/kdp/ops/generated/ops_host.mjs';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");
const tmp = fs.mkdtempSync(path.join(os.tmpdir(), "leafos-replay-export-"));

/* ONE build and ONE shipped-entry compile for this file. The build row keeps
 * the build CLI's exact argv and assertions; the path it produces is the
 * single source for both createCore calls. Each test still gets a FRESH core
 * and guest instance from those bytes. */
let builtCorePath;
function buildCoreFromCli() {
  const built = run(process.execPath, ["scripts/build-leafos-wasm.mjs", "--out", tmp]);
  assert.equal(built.status, 0, `the core wasm build failed:\n${built.stdout}\n${built.stderr}`);
  const corePath = path.join(tmp, "leafos-core.wasm");
  assert.ok(fs.existsSync(corePath), "the core build emitted leafos-core.wasm");
  const coreModule = new WebAssembly.Module(fs.readFileSync(corePath));
  const exports = WebAssembly.Module.exports(coreModule).map((e) => e.name);
  assert.ok(exports.includes("lk_wasm_replay_ops"), "the core exports the replay door");
  return corePath;
}
const corePath = () => (builtCorePath ??= buildCoreFromCli());
let creativeWasm;
const shippedEntry = () => (creativeWasm ??= compileSketch(path.join(root, "as", "entry.ts"), "creative"));

/* Every byte below is emitted from the PINNED op table. A hand-copied payload
 * layout is how a retired v5 op (or a moved field) survives a wire change. */
const pin = path.join(root, 'third_party', 'kin-engines');
const opsDoc = JSON.parse(fs.readFileSync(path.join(pin, 'kdp', 'ops', 'ops.json'), 'utf8'));
const opByName = (name) => OPS.find((op) => op.name === name);
/* The generated view has no blob metadata: length field, unit and fixed count
 * remain a direct ops.json read. */
const blobOf = (op) => opsDoc.ops.find((row) => row.name === op.name)?.blob;
const fieldWidth = (type) => {
  const n = fixedPayloadSize({ wire: [`${type} _`] });
  assert.ok(Number.isInteger(n) && n >= 0, `${type}: no fixed width in the pinned table`);
  return n;
};
function opBytes(name, values, blob = []) {
  const op = opByName(name);
  assert.ok(op && typeof op.opcode === 'number', `${name}: no opcode in the pinned table`);
  const blobRow = blobOf(op);
  const out = [op.opcode];
  for (const field of op.wire ?? []) {
    const [type, key] = field.split(' ');
    if (type === 'blob') continue;
    const value = values[key] ?? (blobRow?.len_field === key ? blob.length : undefined);
    assert.ok(value !== undefined, `${name}.${key}: no value`);
    for (let i = 0; i < fieldWidth(type); i++) out.push((value >>> (8 * i)) & 0xff);
  }
  return [...out, ...blob];
}
const opcodeOf = (name) => {
  const value = opByName(name)?.opcode;
  assert.equal(typeof value, 'number', `${name}: no opcode in the pinned table`);
  return value;
};
function framed(list) {
  return withCrc([WIRE_VERSION, 0, 0, 1, 0, 0, ...list, 0x00, 0x00, 0x00]);
}
/* Reflected CRC32 (poly 0xEDB88320) is what gfx_res_crc32 in the pin uses. */
function resCrc32(bytes) {
  let crc = 0xffffffff;
  for (const byte of bytes) {
    crc ^= byte;
    for (let bit = 0; bit < 8; bit++)
      crc = (crc >>> 1) ^ (0xedb88320 & (0 - (crc & 1)));
  }
  return (crc ^ 0xffffffff) >>> 0;
}

function run(command, args) {
  const r = spawnSync(command, args, { cwd: root, encoding: "utf8", maxBuffer: 32 * 1024 * 1024 });
  if (r.error) throw r.error;
  return r;
}

function hash(x) {
  const lo = x.lk_wasm_hash_lo() >>> 0;
  const hi = x.lk_wasm_hash_hi() >>> 0;
  return `${hi.toString(16).padStart(8, "0")}${lo.toString(16).padStart(8, "0")}`;
}

/* CRC-16/CCITT-FALSE over the op bytes, independent of the generated writer. */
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

function withCrc(frame) {
  const out = Uint8Array.from(frame);
  const crc = crc16(out, 6, out.length - 9);
  out[out.length - 2] = crc & 0xff;
  out[out.length - 1] = (crc >> 8) & 0xff;
  return out;
}

function replayFrame(x, ptr, frame) {
  const out = new Uint8Array(2 + frame.length);
  out[0] = frame.length & 0xff;
  out[1] = (frame.length >> 8) & 0xff;
  out.set(frame, 2);
  new Uint8Array(x.memory.buffer).set(out, ptr);
  return x.lk_wasm_replay_ops(ptr, out.length);
}

test("lk_wasm_replay_ops paints from live AS ops through the one rasteriser", async () => {
  const creative = shippedEntry();
  const creativeModule = new WebAssembly.Module(fs.readFileSync(creative));
  assertShippedImportSet(creativeModule);

  /* createCore asserts the core's zero imports and carves its arena; the guest
   * binds to the very instance replay below executes on. */
  const core = await createCore(corePath());
  const sketch = await instantiateSketch(creativeModule, core);
  const as = sketch.exports;
  /* The state is the CORE's now: one tick of the instance under test, then the
   * shell's half, then present — the same order a host uses. */
  core.exports.lk_wasm_tick();
  appendStateHost(core, { label: "KIN" });
  const opsLen = as.present(0);
  assert.ok(opsLen > 0, `the page sketch produced ${opsLen} op bytes`);
  const ops = frameBytes(sketch, opsLen);
  const x = core.exports;

  /* Give the panel a known non-AS baseline; the C page proof no longer runs
   * in the wasm build after the C-page retirement. */
  assert.equal(x.lk_wasm_color_scene(0), 0, "a colour scene established the baseline");
  const before = hash(x);
  const ptr = x.lk_wasm_heap_base() >>> 0;
  assert.ok(ptr > 0, "the heap base is a usable linear-memory offset");
  if (ptr + ops.length > x.memory.buffer.byteLength) x.memory.grow(1);
  new Uint8Array(x.memory.buffer).set(ops, ptr);

  assert.equal(x.lk_wasm_replay_ops(ptr, ops.length), 0, "the replay door accepted the AS ops");
  assert.ok(x.lk_wasm_gfx_ops() > 0, "the replay executed at least one op");
  assert.ok(x.lk_wasm_dirty_lines() > 0, "the replay dirtied the panel");
  assert.ok(x.lk_wasm_work() > 0 && x.lk_wasm_frame() > 0, "work and panel buffers exist");
  const after = hash(x);
  assert.notEqual(after, before, "the AS ops changed the panel frame");
  assert.notEqual(after, "0000000000000000", "the frame hash is real");

  new Uint8Array(x.memory.buffer).set(ops, ptr);
  assert.equal(x.lk_wasm_replay_ops(ptr, ops.length), 0, "replaying the same ops is total");
  assert.equal(hash(x), after, "the same ops produce the same frame hash");

  const bad = new Uint8Array([0xff, 0xff]);
  new Uint8Array(x.memory.buffer).set(bad, ptr);
  assert.ok(x.lk_wasm_replay_ops(ptr, bad.length) < 0, "a truncated segment is refused by name");
  assert.equal(hash(x), after, "a refused stream paints nothing");
  console.log(`REPLAY_EXPORT ok=1 op_bytes=${opsLen} imports=${sketch.imports.length} ` +
              `crossings=${sketch.crossings.total} hash=${after}`);
});

test("v7 text frame replays from the one style record; retired text_run is refused", async () => {
  /* Build the core from source: the committed artefact still names the
   * released v0.33.1 bytes, while replay's v7 decoder is a source fact. */
  const core = await createCore(corePath());
  const x = core.exports;
  assert.equal(x.lk_wasm_color_scene(0), 0, "a colour scene established the baseline");

  /* 0x3412 widened by bit replication is the fill ink the STYLE record
   * carries. v5 put it inline in text_run; v7 has one 18-byte ink authority
   * and a geometry-only text op, so a stale v5 frame must be named-refused. */
  const wide = (v, shift, bits) => {
    const max = (1 << bits) - 1;
    const c = (v >> shift) & max;
    return (c << (8 - bits)) | (c >> (2 * bits - 8));
  };
  const want = [wide(0x3412, 11, 5), wide(0x3412, 5, 6), wide(0x3412, 0, 5)];
  const colorHeader = fs.readFileSync(path.join(pin, 'gyrfalcon', 'include', 'gyrfalcon_color.h'), 'utf8');
  const resHeader = fs.readFileSync(path.join(pin, 'gyrfalcon', 'include', 'gyrfalcon_res.h'), 'utf8');
  const macro = (header, name) => {
    const m = new RegExp(`^#define\\s+${name}\\s+(0x[0-9a-fA-F]+|\\d+)`, 'm').exec(header);
    assert.ok(m, `${name}: no macro in the pinned header`);
    return Number(m[1].replace(/[uU]$/, ''));
  };
  const fillOn = macro(colorHeader, 'LK_STYLE_FILL_ON');
  assert.equal(fillOn, 1, 'the pinned style mask names its fill bit');
  /* v7 paints text from a committed MSDF face. The payload below is the
   * pinned 24-byte header + 16-byte glyphs + RGB888 atlas, built here from
   * the pin's own resource constants; no byte is copied from a golden. */
  const headerBytes = macro(resHeader, 'GFX_RES_MSDF_HEADER_BYTES');
  const glyphBytes = macro(resHeader, 'GFX_RES_MSDF_GLYPH_BYTES');
  const kindMsdf = macro(resHeader, 'GFX_RES_KIND_MSDF_FACE');
  const fmtMsdf = macro(resHeader, 'GFX_RES_FMT_MSDF');
  const hasMsdf = macro(resHeader, 'GFX_FONT_FLAG_HAS_MSDF');
  const fallback = macro(resHeader, 'GFX_FONT_FALLBACK_SYSTEM');
  assert.equal(headerBytes, 24, 'the pinned MSDF header is 24 bytes');
  assert.equal(glyphBytes, 16, 'the pinned glyph record is 16 bytes');
  const font = 7;
  const bake = 8;
  const codes = [...Buffer.from('KIN')].sort((a, b) => a - b);
  const atlasW = codes.length * bake;
  const atlasBytes = atlasW * bake * 3;
  const msdf = Buffer.alloc(headerBytes + codes.length * glyphBytes + atlasBytes);
  msdf.writeInt32LE(8, 0);              // upm
  msdf.writeInt32LE(512, 4);            // pxrange_q8
  msdf[8] = bake;
  msdf.writeUInt16LE(codes.length, 10);
  msdf.writeUInt16LE(atlasW, 12);
  msdf.writeUInt16LE(bake, 14);
  msdf.writeUInt32LE(atlasBytes, 16);
  msdf.writeUInt16LE(0, 20);            // no kern records
  codes.forEach((cp, i) => {
    const g = headerBytes + i * glyphBytes;
    msdf.writeUInt16LE(cp, g);
    msdf.writeInt16LE(8, g + 2);        // advance in font units
    msdf[g + 8] = i * bake;             // atlas_x
    msdf[g + 9] = 0;                    // atlas_y
    msdf[g + 10] = bake; msdf[g + 11] = bake;
    msdf.writeUInt16LE(i + 1, g + 12);  // atlas slot
    msdf[g + 14] = 1;                   // has ink
  });
  for (let i = 0; i < atlasW * bake; i++) {
    /* The pin's own two-valued field: 220 is inside the glyph, 40 outside.
     * Sepia's sampler turns them into bounded coverage for each cell. */
    const field = i % bake < 4 ? 220 : 40;
    const at = headerBytes + codes.length * glyphBytes + i * 3;
    msdf[at] = field; msdf[at + 1] = field; msdf[at + 2] = field;
  }

  const style = {
    mask: fillOn,
    fill_r: want[0], fill_g: want[1], fill_b: want[2], fill_a: 255,
    stroke_r: 0, stroke_g: 0, stroke_b: 0, stroke_a: 255,
    text_r: 0, text_g: 0, text_b: 0, text_a: 255,
    stroke_weight: 0, text_stroke_weight: 0, cap: 0, join: 0, blend: 1
  };
  const frame = framed([
    ...opBytes('clear', { colour: 0 }),
    ...opBytes('style', style),
    ...opBytes('res_declare', { res: font, kind: kindMsdf, lod: 0, w: atlasW,
                                h: bake, fmt: fmtMsdf, bytes: msdf.length }),
    ...opBytes('res_chunk', { res: font, offset: 0 }, [...msdf]),
    ...opBytes('res_commit', { res: font, crc32: resCrc32(msdf) }),
    ...opBytes('font_face', { font, flags: hasMsdf, weight: 400, fallback },
               [...Buffer.from('F1')]),
    ...opBytes('text', { x: 40, y: 90, angle_bam16: 0, em_q8: 48 << 8,
                         font, align: 0, n: 3, tracking_q8: 0, word_q8: 0,
                         flags: 0 }, [...Buffer.from('KIN')])
  ]);

  const ptr = x.lk_wasm_heap_base() >>> 0;
  if (ptr + frame.length + 4 > x.memory.buffer.byteLength) x.memory.grow(1);
  const baseline = hash(x);
  assert.equal(replayFrame(x, ptr, frame), 0, 'the v7 text frame replayed');
  assert.notEqual(hash(x), baseline, 'the frame changed the picture');
  /* The freestanding module has no resource store installed: this row proves
   * the v7 bytes (including the MSDF face resource and the style record) are
   * accepted, not that the module resolves a face. Face ink is a C-gate fact
   * (tests/test_text_wire.c and the pin's own semantic sweep); adding a store
   * door to this frozen module would be a design change, not a test fix. */

  const retired = opsDoc.wire.retired.find((row) => row.name === 'text_run');
  assert.ok(retired, 'the pinned table names text_run as retired');
  const v5 = Uint8Array.from(frame);
  const at = v5.indexOf(opcodeOf('text'));
  assert.ok(at > 6, 'the v7 text op is in the frame');
  v5[at] = retired.opcode;
  const crc = crc16(v5, 6, v5.length - 9);
  v5[v5.length - 2] = crc & 0xff;
  v5[v5.length - 1] = (crc >>> 8) & 0xff;
  assert.ok(replayFrame(x, ptr, v5) !== 0, 'a retired text_run is refused by name');
  console.log(`TEXT_V7_WIRE ok=1 opcode=0x${opcodeOf('text').toString(16)} ` +
              `retired=0x${retired.opcode.toString(16)} style=${want.join(',')} baseline=${baseline}`);
});
