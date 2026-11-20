/* leafos-as-playing.test.mjs — the hosted half of the PLAYING page-fact gate.
 *
 *  1. the native driver generates the deterministic cover with cover_fill,
 *     binds it with lk_cover_bind into a caller-owned resource store, drives
 *     the real lk_playing_draw and writes page facts plus the C op stream;
 *  2. asc compiles as/entry.ts --runtime stub --use abort= --use trace=;
 *  3. the module instantiates with {} imports and draws through drawPage();
 *  4. op bytes are compared exactly and both streams are replayed on fresh
 *     cores with the same committed RGB444 snapshot before lk_frame_hash is
 *     compared;
 *  5. one packed line coordinate changes exactly one line_rgba payload, then
 *     the fact is restored and every byte returns.
 */
import test from "node:test";
import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { fileURLToPath } from "node:url";

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");
const native = path.join(root, "build", "leafos-as-playing-tests");
const asc = path.join(root, "node_modules", ".bin", "asc");
const tmp = fs.mkdtempSync(path.join(os.tmpdir(), "leafos-as-playing-"));

function run(command, args) {
  const r = spawnSync(command, args, {
    cwd: root, encoding: "utf8", maxBuffer: 64 * 1024 * 1024,
  });
  if (r.error) throw r.error;
  return r;
}

function requireNative() {
  /* ALWAYS rebuild: a stale binary would answer the old CLI and write a
   * fixture nobody verified. */
  const build = run("cmake", ["--build", "build", "--target",
                              "leafos-as-playing-tests"]);
  assert.equal(build.status, 0,
               `building the native fixture writer failed:\n${build.stdout}\n${build.stderr}`);
  assert.ok(fs.existsSync(native), `missing ${native}`);
}

function firstDifference(a, b) {
  const n = Math.min(a.length, b.length);
  for (let i = 0; i < n; i++) if (a[i] !== b[i]) return i;
  return a.length === b.length ? -1 : n;
}

function compile(source, outFile) {
  assert.ok(fs.existsSync(asc), `${asc} is missing: run npm ci`);
  const r = run(asc, [source, "--outFile", outFile, "--runtime", "stub",
                      "--use", "abort=", "--use", "trace="]);
  assert.equal(r.status, 0, `asc failed:\n${r.stdout}\n${r.stderr}`);
  return fs.readFileSync(outFile);
}

async function instantiate(binary) {
  const module = await WebAssembly.compile(binary);
  assert.deepEqual(WebAssembly.Module.imports(module), [],
                   "the stub module must instantiate with {} imports");
  return (await WebAssembly.instantiate(module, {})).exports;
}

/* The packed page facts are the native driver's typed output, documented in
 * as/screens/playing/state.ts. Only their shape is repeated here; no captured
 * op byte is used as an input to the AS page. */
const HEADER = 66;
const LINE_FIXED = 12;
const TEXT_FIXED = 14;
const COV_FIXED = 16;
const RUN_FIXED = 14;

function readText(buf, at) {
  const nameLen = buf[at];
  const face = {
    font: buf[at + 1], flags: buf[at + 2],
    weight: buf.readUInt16LE(at + 3), fallback: buf[at + 5],
  };
  const faceNameLen = buf[at + 6];
  const blobLen = buf.readUInt16LE(at + 7);
  const covCount = buf.readUInt16LE(at + 9);
  const runCount = buf.readUInt16LE(at + 11);
  const nameAt = at + TEXT_FIXED;
  const faceNameAt = nameAt + nameLen;
  const blobAt = faceNameAt + faceNameLen;
  let p = blobAt + blobLen;
  const covs = [];
  for (let k = 0; k < covCount; k++) {
    const n = buf.readUInt16LE(p + 10);
    covs.push({ at: p, n });
    p += COV_FIXED + n;
  }
  const runs = [];
  for (let k = 0; k < runCount; k++) {
    const atRun = p + k * RUN_FIXED;
    runs.push({
      at: atRun,
      x: buf.readInt16LE(atRun),
      y: buf.readInt16LE(atRun + 2),
      font: buf[atRun + 4],
      size: buf[atRun + 5],
      colour: buf.readUInt16LE(atRun + 6),
      angle: buf.readInt16LE(atRun + 8),
      align: buf[atRun + 10],
      blobAt: buf.readUInt16LE(atRun + 11),
      n: buf[atRun + 13],
    });
  }
  return {
    at, name: buf.toString("ascii", nameAt, faceNameAt),
    face, faceName: buf.toString("ascii", faceNameAt, blobAt),
    blobAt, blobLen, blob: buf.toString("latin1", blobAt, blobAt + blobLen),
    covs, runs, end: p + runCount * RUN_FIXED,
  };
}

function packedFacts(buf) {
  assert.equal(buf[0], 0x56, "PLAYING magic");
  assert.equal(buf[1], 1, "the page-fact version");
  const lines = [];
  const texts = [];
  let at = HEADER;
  const lineCount = buf[64];
  const textCount = buf[65];
  for (let k = 0; k < lineCount; k++) {
    lines.push({
      at,
      x0: buf.readInt16LE(at), y0: buf.readInt16LE(at + 2),
      x1: buf.readInt16LE(at + 4), y1: buf.readInt16LE(at + 6),
      rgba: Array.from(buf.subarray(at + 8, at + 12)),
    });
    at += LINE_FIXED;
  }
  for (let k = 0; k < textCount; k++) {
    const t = readText(buf, at);
    texts.push(t);
    at = t.end;
  }
  assert.equal(at, buf.length, "the fact stream ends at the packed length");
  return {
    lineCount, textCount, lines, texts,
    faceLayer: buf[2], rowsLayer: buf[3], bandLayer: buf[4], scrim: buf[5],
    playing: buf[6], playTouch: buf[7], volume: buf[8], seek: buf[9],
    batteryKnown: buf[10], batteryPct: buf[11], charging: buf[12],
    flashTicks: buf[13],
    fg: Array.from(buf.subarray(14, 17)),
    bg: Array.from(buf.subarray(17, 20)),
    ac: Array.from(buf.subarray(20, 23)),
    alphas: Array.from(buf.subarray(23, 28)),
    rimWeight: buf[28],
    rimRadius: buf.readUInt16LE(29),
    discRadius: buf.readUInt16LE(31),
    cx: buf.readInt16LE(33), cy: buf.readInt16LE(35),
    pip: {
      x: buf.readInt16LE(37), y: buf.readInt16LE(39),
      w: buf.readUInt16LE(41), h: buf.readUInt16LE(43),
      rgba: Array.from(buf.subarray(45, 49)),
    },
    sprite: {
      id: buf.readUInt16LE(49), x: buf.readInt16LE(51),
      y: buf.readInt16LE(53), w: buf.readUInt16LE(55),
      h: buf.readUInt16LE(57), angle: buf.readUInt16LE(59),
      flags: buf[61], dither: buf[62], alpha: buf[63],
    },
  };
}

function opLength(bytes, at) {
  const op = bytes[at];
  if (op === 0x47) return 3;
  if (op === 0x49) return 4;
  if (op === 0x4b || op === 0x52) return 7;
  if (op === 0x50) return 2;
  if (op === 0x53) return 5;
  if (op === 0x51) return 9;
  if (op === 0xc5) return 13;
  if (op === 0xc8) return 17 + bytes.readUInt16LE(at + 11);
  if (op === 0x84) return 7 + bytes[at + 6];
  if (op === 0x06) return 10 + bytes[at + 9];
  if (op === 0xc2) return 12 + bytes[at + 11];
  if (op === 0xc9) return 16;
  throw new Error(`unexpected opcode 0x${op.toString(16)} at ${at}`);
}

/* Opcode + payload only: framing (seq, length, END_FRAME, CRC) and segment
 * boundaries are excluded so the mutation proof measures PAYLOADS. */
function opPayloads(stream) {
  let at = 0;
  const segments = [];
  while (at < stream.length) {
    const n = stream.readUInt16LE(at);
    at += 2;
    const frame = stream.subarray(at, at + n);
    at += n;
    let i = 6;
    const ops = [];
    while (i < frame.length && frame[i] !== 0) {
      const size = opLength(frame, i);
      assert.ok(i + size <= frame.length,
                `op 0x${frame[i].toString(16)} at ${i} size ${size} overruns ${frame.length}`);
      ops.push(Buffer.from(frame.subarray(i, i + size)));
      i += size;
    }
    assert.equal(frame[i], 0, "the segment ends at END_FRAME");
    segments.push(ops);
  }
  return segments;
}

function segmentCount(stream) {
  let at = 0, n = 0;
  while (at < stream.length) {
    const size = stream.readUInt16LE(at);
    at += 2 + size;
    n++;
  }
  assert.equal(at, stream.length, "the op stream ends on a segment boundary");
  return n;
}

const parity = {};

test("PLAYING: AssemblyScript op bytes and frame hash match C with real cover art", async () => {
  requireNative();
  const fixture = run(native, [tmp]);
  assert.equal(fixture.status, 0,
               `the C fixture writer failed:\n${fixture.stdout}\n${fixture.stderr}`);
  assert.match(fixture.stdout,
               /CAPTURE segments=\d+ lines=12 texts=6 runs=\d+ cov_rows=\d+ sprite=e000\/120,120,176x176\/1\/0\/1\/255/);
  assert.match(fixture.stdout, /FIXTURE case=0 inputs=\d+ c_ops=\d+ lines=12 texts=6/);

  const binary = compile("as/entry.ts", path.join(tmp, "leafos-as-playing.wasm"));
  const x = await instantiate(binary);
  for (const name of ["draw", "drawPage", "input_ptr", "input_cap", "ops_ptr",
                      "ops_len", "ops_segments", "overflow", "memory"]) {
    assert.ok(x[name], `the module exports ${name}`);
  }
  const inputPtr = x.input_ptr();
  const opsPtr = x.ops_ptr();

  const input = fs.readFileSync(path.join(tmp, "inputs0.bin"));
  const cOps = fs.readFileSync(path.join(tmp, "c_ops0.bin"));
  const facts = packedFacts(input);
  assert.equal(facts.lineCount, 12, "twelve control lines are a fact");
  assert.equal(facts.textCount, 6, "five glyph strings and the state row are facts");
  assert.equal(facts.faceLayer, 1);
  assert.equal(facts.rowsLayer, 1);
  assert.equal(facts.bandLayer, 0, "the status band gate is off in this fixture");
  assert.equal(facts.scrim, 0, "there is no touch scrim in this fixture");
  assert.equal(facts.playing, 1, "the transport is playing");
  assert.equal(facts.playTouch, 3, "the touched PLAY wedge is a fact");
  assert.equal(facts.flashTicks, 6, "the flash is a fact");
  assert.equal(facts.volume, 128);
  assert.equal(facts.seek, 64);
  assert.equal(facts.batteryKnown, 0, "no battery sample is present");
  assert.deepEqual(facts.fg, [238, 238, 242]);
  assert.deepEqual(facts.bg, [16, 20, 32]);
  assert.deepEqual(facts.ac, [80, 140, 255]);
  assert.deepEqual(facts.sprite, {
    id: 0xe000, x: 120, y: 120, w: 176, h: 176,
    angle: 1, flags: 0, dither: 1, alpha: 255,
  });
  assert.equal(facts.rimRadius, 118);
  assert.equal(facts.discRadius, 90, "the composer's ground lip is r+2");
  assert.deepEqual(facts.texts.map((t) => t.name),
                   ["ICON0", "ICON1", "ICON2", "ICON3", "ICON4", "STATE"]);
  assert.ok(facts.texts.every((t) => t.covs.length > 0 && t.runs.length > 0),
            "every string carries C coverage and intents");
  assert.equal(facts.texts[5].runs.length, 7, "the state row's glyph runs are facts");
  assert.equal(facts.texts[5].face.font, facts.texts[0].face.font,
               "each text record carries its own face fact");
  assert.ok(facts.pip.w === 5 && facts.pip.h === 5, "the LIKED pip is a 5x5 rect");

  assert.ok(input.length <= x.input_cap(), "the packed input fits the module");
  const memory = new Uint8Array(x.memory.buffer);
  memory.set(input, inputPtr);
  const opsLen = x.drawPage(input.length);
  assert.ok(opsLen > 0, `drawPage returned a positive ops length, got ${opsLen}`);
  assert.equal(x.overflow(), 0, "the AS writer did not overflow");
  assert.equal(x.ops_len(), opsLen, "ops_len agrees with drawPage's return");
  assert.equal(x.ops_segments(), segmentCount(cOps),
               "every C segment, including the final state intent");
  const asOps = Buffer.from(memory.slice(opsPtr, opsPtr + opsLen));

  /* A hosted page draws every frame: a per-record allocation would grow the
   * stub runtime's memory and detach the host's view on a later draw. */
  const bufferBefore = x.memory.buffer;
  for (let frame = 0; frame < 40; frame++) {
    new Uint8Array(x.memory.buffer).set(input, inputPtr);
    assert.equal(x.drawPage(input.length), opsLen, `draw ${frame + 2} is stable`);
  }
  assert.equal(x.memory.buffer, bufferBefore, "draw never grows linear memory");
  assert.equal(memory.buffer, bufferBefore, "the host's view stays attached");
  assert.equal(x.overflow(), 0, "no overflow across 41 draws");
  assert.deepEqual(Buffer.from(memory.slice(opsPtr, opsPtr + opsLen)), asOps,
                   "41 draws of the same packed facts produce the same ops");

  fs.writeFileSync(path.join(tmp, "as_ops0.bin"), asOps);
  const at = firstDifference(cOps, asOps);
  const hex = (buf, i) => (i >= 0 && i < buf.length ? buf[i].toString(16) : "-");
  assert.equal(at, -1,
               `op byte ${at}: C=${hex(cOps, at)} AS=${hex(asOps, at)}` +
               ` (C ${cOps.length} B, AS ${asOps.length} B, fixture ${tmp})`);
  assert.deepEqual(asOps, cOps, "complete op streams are byte-identical");

  /* No captured frame header or RGB444 payload may cross the seam. */
  assert.equal(input.indexOf(cOps.subarray(2, 11)), -1,
               "no captured frame header was copied into the packed input");
  assert.equal(input.indexOf(Buffer.from([0xe0, 0x00, 0xb0, 0x00])), -1,
               "no sprite resource payload was copied into the packed input");

  const verify = run(native, ["verify", tmp, "0"]);
  assert.equal(verify.status, 0,
               `the native verifier failed:\n${verify.stdout}\n${verify.stderr}`);
  assert.match(verify.stdout, /identical=1 hash_equal=1/);
  parity.x = x;
  parity.input = input;
  parity.ops = asOps;
  parity.facts = facts;
  console.log("PLAYING_PARITY identical=1 hash_equal=1");
});

test("ONE packed fact: one line coordinate changes exactly its line_rgba payload", () => {
  assert.ok(parity.x, "the parity fixture ran");
  const { x, input, ops, facts } = parity;
  const inputPtr = x.input_ptr();
  const opsPtr = x.ops_ptr();
  const memory = new Uint8Array(x.memory.buffer);
  const before = opPayloads(ops);

  /* The fifth divider names one line fact; its x0 low byte is one packed
   * scalar, and lineRgba emits exactly one line_rgba payload from it. */
  const chosen = facts.lines[4];
  const mutateAt = chosen.at;
  const original = input[mutateAt];
  memory.set(input, inputPtr);
  memory[inputPtr + mutateAt] = (original + 1) & 0xff;
  const len = x.drawPage(input.length);
  assert.equal(x.overflow(), 0, "the mutated draw did not overflow");
  const after = opPayloads(Buffer.from(memory.slice(opsPtr, opsPtr + len)));
  assert.equal(after.length, before.length, "segment count did not change");
  const changed = [];
  for (let s = 0; s < before.length; s++) {
    assert.equal(after[s].length, before[s].length, `op count in segment ${s}`);
    for (let i = 0; i < before[s].length; i++) {
      const d = firstDifference(before[s][i], after[s][i]);
      if (d !== -1) changed.push({ segment: s, op: i, byte: d,
                                   was: before[s][i][d], now: after[s][i][d],
                                   code: before[s][i][0] });
    }
  }
  assert.equal(changed.length, 1,
               `exactly one op payload follows the line fact: ${JSON.stringify(changed)}`);
  assert.equal(changed[0].code, 0xc5, "the changed payload is a line_rgba");
  assert.equal(changed[0].byte, 1, "only the line's x0 low byte changed");
  assert.equal(changed[0].now, (original + 1) & 0xff);

  memory.set(input, inputPtr);
  const restoredLen = x.drawPage(input.length);
  const restored = Buffer.from(memory.slice(opsPtr, opsPtr + restoredLen));
  assert.deepEqual(restored, ops, "restoring the fact restores every byte");
});
