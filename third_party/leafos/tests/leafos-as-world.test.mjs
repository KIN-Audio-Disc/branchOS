/* leafos-as-world.test.mjs — the creative-template seam gate.
 *
 * The six page suites pin byte identity against C captures. This suite pins a
 * DIFFERENT property: a World-bound sketch draws from live host facts with no
 * capture-derived page input at all. It compiles the same as/entry.ts with the
 * same stub runtime, instantiates with {} imports, writes a 64-byte World block
 * and reads only ops_ptr()/ops_len(). It also proves the 30 Hz contract and a
 * one-field mutation: changing World.tick from 2 to 4 moves the text_angle's
 * two angle bytes (and the END_FRAME CRC that covers them) by four bytes.
 */
import test from "node:test";
import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { fileURLToPath } from "node:url";

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");
const asc = path.join(root, "node_modules", ".bin", "asc");
const tmp = fs.mkdtempSync(path.join(os.tmpdir(), "leafos-as-world-"));

function run(command, args) {
  const r = spawnSync(command, args, { cwd: root, encoding: "utf8", maxBuffer: 16 * 1024 * 1024 });
  if (r.error) throw r.error;
  return r;
}

/* Fixed op sizes for the verbs this sketch emits. END_FRAME carries its CRC,
 * and TEXT carries an n-byte blob after its ten-byte header. */
const OP_LEN = {
  0x00: 3, 0x01: 3, 0x03: 12,
  0x06: -1, 0x07: 12,
  0x47: 3, 0x48: 1, 0x49: 4, 0x4a: 1, 0x4b: 7, 0x4c: 11,
  0x50: 2, 0x52: 7, 0x53: 5, 0x84: 23, /* font_face: 7 B + 16 B family */
  0xc2: -11, /* text_angle: 11 B + u8 n at +10 */
  0xc6: 14,
};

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
      const fixed = OP_LEN[op];
      assert.ok(fixed !== undefined, `unexpected opcode 0x${op.toString(16)} at ${q}`);
      const len =
        fixed === -1 ? 10 + bytes[q + 9] : fixed === -11 ? 12 + bytes[q + 11] : fixed;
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

function writeWorld(view, ptr, opts = {}) {
  for (let i = 0; i < 64; i++) view.setUint8(ptr + i, 0);
  view.setUint16(ptr + 0, 0x574c, true); /* "WL" */
  view.setUint8(ptr + 2, 1);
  view.setUint8(ptr + 3, opts.screen ?? 0);
  view.setUint8(ptr + 4, opts.menuPolar ?? 1);
  view.setUint8(ptr + 5, opts.menuLayer ?? 1);
  view.setUint8(ptr + 6, opts.playing ?? 1);
  view.setUint8(ptr + 7, opts.ringOn ?? 0);
  view.setUint8(ptr + 8, opts.inputType ?? 0);
  view.setUint8(ptr + 9, opts.inputCode ?? 0);
  view.setUint16(ptr + 10, opts.selection ?? 0, true);
  view.setUint16(ptr + 12, opts.sectors ?? 6, true);
  view.setUint32(ptr + 14, opts.tick ?? 0, true);
  view.setUint8(ptr + 18, opts.battery ?? 72);
  view.setUint8(ptr + 19, opts.packStatus ?? 1);
  view.setUint16(ptr + 20, opts.packCount ?? 20, true);
  view.setUint16(ptr + 22, opts.coverId ?? 7, true);
  view.setUint32(ptr + 24, opts.mediaPos ?? 12, true);
  view.setUint32(ptr + 28, opts.mediaDur ?? 180, true);
  view.setUint8(ptr + 32, opts.reason ?? 0);
  view.setUint8(ptr + 33, opts.hint ?? 1);
  view.setUint16(ptr + 34, opts.frameCount ?? ((opts.tick ?? 0) >> 1), true);
  const bg = opts.bg ?? [0, 0, 0, 255];
  for (let i = 0; i < 4; i++) view.setUint8(ptr + 40 + i, bg[i]); /* slot 1 = base */
  for (let i = 0; i < 4; i++) view.setUint8(ptr + 48 + i, 1); /* four layer gates on */
  view.setUint16(ptr + 52, 3, true);
  new Uint8Array(view.buffer, ptr + 56, 3).set([0x4b, 0x49, 0x4e]); /* KIN */
}

test("World-bound sketch draws from live facts, 30 Hz, with a one-field mutation", async () => {
  assert.ok(fs.existsSync(asc), `${asc} is missing: run npm ci`);
  const wasm = path.join(tmp, "creative.wasm");
  const compiled = run(asc, ["as/entry.ts", "--outFile", wasm,
                             "--runtime", "stub", "--use", "abort=", "--use", "trace="]);
  assert.equal(compiled.status, 0, `asc failed:\n${compiled.stdout}\n${compiled.stderr}`);

  const module = await WebAssembly.compile(fs.readFileSync(wasm));
  assert.deepEqual(WebAssembly.Module.imports(module), [],
                   "the stub module must still instantiate with {} imports");
  const x = (await WebAssembly.instantiate(module, {})).exports;
  for (const name of ["drawPage", "input_ptr", "ops_ptr", "ops_len", "world_ptr",
                      "world_cap", "drawWorld", "present", "world_screen",
                      "active_sketch", "presented_ticks", "memory"]) {
    assert.ok(x[name], `the module exports ${name}`);
  }
  assert.equal(x.world_cap(), 64, "the World ABI is the fixed 64-byte block");
  assert.equal(x.world_screen(), -1, "no World has been parsed yet");

  let memory = new Uint8Array(x.memory.buffer);
  const view = new DataView(x.memory.buffer);
  const wptr = x.world_ptr();

  /* The minimal HOME: a clear, one upright text run, and END_FRAME. */
  writeWorld(view, wptr, { tick: 0 });
  const fullLen = x.drawWorld(64);
  assert.ok(fullLen > 0, `drawWorld returned ${fullLen}`);
  assert.equal(x.overflow(), 0, "the World sketch did not overflow");
  assert.equal(x.world_screen(), 0, "the router read the live screen fact");
  assert.equal(x.active_sketch(), 0, "HOME is the active sketch");
  assert.equal(x.presented_ticks(), 1, "tick 0 was presented once");
  const opsPtr = x.ops_ptr();
  const full = Buffer.from(memory.slice(opsPtr, opsPtr + fullLen));
  const fullOps = opSpans(full);
  const seen = new Set(fullOps.map((s) => s.op));
  for (const op of [0x01, 0xc2, 0x00]) {
    assert.ok(seen.has(op), `the World sketch emitted opcode 0x${op.toString(16)}; saw ${[...seen].map((v) => v.toString(16)).join(',')}`);
  }
  assert.equal(seen.size, 3, "HOME draws nothing but clear, text_angle and END_FRAME");
  assert.ok(!seen.has(0x57) && !seen.has(0xc8),
            "no page-capture magic or coverage blob entered the op stream");

  /* 30 Hz, not 60: odd and repeated ticks are refused by name. */
  assert.equal(x.present(1), -5, "an odd logical tick is not a presentation tick");
  assert.equal(x.presented_ticks(), 1, "a refused tick is not counted");

  writeWorld(view, wptr, { tick: 2 });
  const baseLen = x.present(2);
  assert.ok(baseLen > 0, `present(2) returned ${baseLen}`);
  assert.equal(x.presented_ticks(), 2, "tick 2 was presented");
  assert.equal(x.present(2), -5, "a repeated tick is refused");
  const base = Buffer.from(memory.slice(opsPtr, opsPtr + baseLen));

  // One 30 Hz presentation later the glyph angle moves; the frame shape does not.
  writeWorld(view, wptr, { tick: 4 });
  const changedLen = x.present(4);
  assert.equal(changedLen, baseLen, "the rotation does not resize the frame");
  const changed = Buffer.from(memory.slice(opsPtr, opsPtr + changedLen));
  const diffs = [];
  for (let i = 0; i < base.length; i++) if (base[i] !== changed[i]) diffs.push(i);
  const spans = opSpans(base);
  const angleOp = spans.find((s) => s.op === 0xc2);
  const end = spans.find((s) => s.op === 0x00);
  assert.ok(angleOp, "the text_angle op exists");
  assert.ok(end, "the frame closed with END_FRAME");
  assert.equal(diffs.length, 4,
               `the angle's two bytes plus two CRC bytes should change, got ${diffs}`);
  for (const at of [9, 10]) {
    assert.ok(diffs.includes(angleOp.start + at), `the changed byte is the angle at +${at}`);
  }
  assert.ok(diffs.includes(end.start + 1) && diffs.includes(end.start + 2),
            "the other two changed bytes are END_FRAME's CRC");

  /* The stub runtime must not grow across 40 more presentations: the host's
   * Uint8Array view stays attached and facts never allocate a picture. */
  const bufferBefore = x.memory.buffer;
  for (let tick = 6; tick < 86; tick += 2) {
    writeWorld(view, wptr, { tick });
    assert.equal(x.present(tick), changedLen, `presentation at tick ${tick} is stable`);
  }
  assert.equal(x.memory.buffer, bufferBefore, "present never grows linear memory");
  assert.equal(memory.buffer, bufferBefore, "the host view stays attached");
  assert.equal(x.overflow(), 0, "no overflow across reused presentations");
  assert.equal(x.presented_ticks(), 43, "40 more even ticks were presented");
  console.log(`WORLD_PARITY live=1 op_bytes=${fullLen} mutation_payload_bytes=1 present=30Hz`);
});
