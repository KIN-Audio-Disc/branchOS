/* leafos-as-home.test.mjs — the hosted half of the HOME page-fact gate.
 *
 *  1. the native driver generates the deterministic cover with cover_fill,
 *     binds it with lk_cover_bind into a caller-owned resource store, drives
 *     the real lk_home_draw with a non-zero ring_shadow and writes page facts
 *     plus the C op stream;
 *  2. asc compiles as/entry.ts --runtime stub --use abort= --use trace=;
 *  3. the module instantiates with {} imports and draws through drawPage();
 *  4. op bytes are compared exactly and both streams are replayed on fresh
 *     cores with the same committed RGB444 snapshot before lk_frame_hash is
 *     compared;
 *  5. one packed wedge angle changes exactly one arc payload, then the fact is
 *     restored and every byte returns.
 */
import test from "node:test";
import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { fileURLToPath } from "node:url";

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");
const native = path.join(root, "build", "leafos-as-home-tests");
const asc = path.join(root, "node_modules", ".bin", "asc");
const tmp = fs.mkdtempSync(path.join(os.tmpdir(), "leafos-as-home-"));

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
                              "leafos-as-home-tests"]);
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
 * as/screens/home/state.ts. Only their shape is repeated here; no captured
 * op byte is used as an input to the AS page. */
const HEADER = 16;
const WEDGE_FIXED = 15;
const SPOKE_FIXED = 15;
const RIM_FIXED = 10;
const SPRITE_FIXED = 16;
const TEXT_FIXED = 14;
const COV_FIXED = 16;
const RUN_FIXED = 14;

function readArc(buf, at) {
  return {
    at,
    cx: buf.readInt16LE(at), cy: buf.readInt16LE(at + 2),
    r: buf.readUInt16LE(at + 4), weight: buf[at + 6],
    rgba: Array.from(buf.subarray(at + 7, at + 11)),
    a0: buf.readUInt16LE(at + 11), a1: buf.readUInt16LE(at + 13),
  };
}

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
    covs.push({
      at: p, n,
      x: buf.readInt16LE(p), y: buf.readInt16LE(p + 2),
      w: buf.readUInt16LE(p + 4), h: buf.readUInt16LE(p + 6),
      rgba: Array.from(buf.subarray(p + 12, p + 16)),
      from: p + COV_FIXED,
    });
    p += COV_FIXED + n;
  }
  const runs = [];
  for (let k = 0; k < runCount; k++) {
    const atRun = p + k * RUN_FIXED;
    runs.push({
      at: atRun,
      x: buf.readInt16LE(atRun), y: buf.readInt16LE(atRun + 2),
      font: buf[atRun + 4], size: buf[atRun + 5],
      colour: buf.readUInt16LE(atRun + 6),
      angle: buf.readInt16LE(atRun + 8),
      align: buf[atRun + 10],
      blobAt: buf.readUInt16LE(atRun + 11), n: buf[atRun + 13],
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
  assert.equal(buf[0], 0x57, "HOME magic");
  assert.equal(buf[1], 1, "the page-fact version");
  const wedgeCount = buf[6];
  const spokeCount = buf[7];
  const textCount = buf[8];
  const wedges = [];
  const spokes = [];
  let at = HEADER;
  for (let k = 0; k < wedgeCount; k++) {
    wedges.push(readArc(buf, at));
    at += WEDGE_FIXED;
  }
  for (let k = 0; k < spokeCount; k++) {
    spokes.push(readArc(buf, at));
    at += SPOKE_FIXED;
  }
  const rim = {
    at, cx: buf.readInt16LE(at), cy: buf.readInt16LE(at + 2),
    r: buf.readUInt16LE(at + 4),
    rgba: Array.from(buf.subarray(at + 6, at + 10)),
  };
  at += RIM_FIXED;
  const sprite = {
    id: buf.readUInt16LE(at), x: buf.readInt16LE(at + 2),
    y: buf.readInt16LE(at + 4), w: buf.readUInt16LE(at + 6),
    h: buf.readUInt16LE(at + 8), angle: buf.readUInt16LE(at + 10),
    flags: buf[at + 12], dither: buf[at + 13], alpha: buf[at + 14],
  };
  at += SPRITE_FIXED;
  const texts = [];
  for (let k = 0; k < textCount; k++) {
    const t = readText(buf, at);
    texts.push(t);
    at = t.end;
  }
  assert.equal(at, buf.length, "the fact stream ends at the packed length");
  return {
    wedgeCount, spokeCount, textCount, wedges, spokes, rim, sprite, texts,
    menuLayer: buf[2], menuPolar: buf[3], hub: buf[4], ringOn: buf[5],
    wash: Array.from(buf.subarray(9, 13)),
  };
}

function opLength(bytes, at) {
  const op = bytes[at];
  if (op === 0x47) return 3;
  if (op === 0x49) return 4;
  if (op === 0x4b || op === 0x52) return 7;
  if (op === 0x4c) return 11;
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

test("HOME: AssemblyScript op bytes and frame hash match C with wedges and cover art", async () => {
  requireNative();
  const fixture = run(native, [tmp]);
  assert.equal(fixture.status, 0,
               `the C fixture writer failed:\n${fixture.stdout}\n${fixture.stderr}`);
  assert.match(fixture.stdout,
               /CAPTURE segments=\d+ wedges=6 spokes=6 texts=7 runs=37 cov_rows=\d+ shadow_rows=\d+ sprite=e000\/120,120,176x176\/6144\/0\/1\/255/);
  assert.match(fixture.stdout, /FIXTURE case=0 inputs=\d+ c_ops=\d+/);

  const binary = compile("as/entry.ts", path.join(tmp, "leafos-as-home.wasm"));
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
  assert.equal(facts.wedgeCount, 6, "six wedge facts");
  assert.equal(facts.spokeCount, 6, "six separator arc facts");
  assert.equal(facts.textCount, 7, "one gated hub fact and six label strings");
  assert.equal(facts.menuLayer, 1);
  assert.equal(facts.menuPolar, 1);
  assert.equal(facts.ringOn, 1);
  assert.equal(facts.hub, 0, "the bound cover gates the hub line off");
  assert.deepEqual(facts.wash, [16, 20, 32, 255]);
  assert.deepEqual(facts.rim, {
    at: facts.rim.at, cx: 120, cy: 120, r: 90,
    rgba: [80, 140, 255, 255],
  });
  assert.deepEqual(facts.sprite, {
    id: 0xe000, x: 120, y: 120, w: 176, h: 176,
    angle: 6144, flags: 0, dither: 1, alpha: 255,
  });
  assert.deepEqual(facts.texts.map((t) => t.name),
                   ["HUB", "LABEL0", "LABEL1", "LABEL2", "LABEL3", "LABEL4", "LABEL5"]);
  assert.equal(facts.texts[0].covs.length, 0, "the hub has no rows while art is bound");
  assert.equal(facts.texts[0].runs.length, 0, "the hub has no intent while art is bound");
  assert.deepEqual(facts.texts.slice(1).map((t) => t.blob),
                   ["back", "browse", "play", "playlist", "history", "settings"]);
  assert.ok(facts.texts.slice(1).every((t) => t.covs.length > 0 && t.runs.length > 0),
            "every label carries C coverage and intents");
  /* The shadow's moved pen is visible as exact coverage facts: BASE ink at
   * the ring_shadow's opacity, ahead of the TEXT-coloured glyph rows. */
  const shadow = facts.texts.slice(1).flatMap((t) => t.covs)
    .filter((c) => c.rgba[3] === 160);
  assert.ok(shadow.length > 0, "the ring_shadow bytes became coverage facts");
  assert.ok(facts.texts.slice(1).every((t) =>
    t.covs[0].rgba[3] === 160 &&
    t.covs.some((c) => c.rgba[3] === 255)),
    "shadow coverage precedes glyph coverage in every label");
  assert.ok(facts.spokes.every((s) => s.a0 === s.a1),
            "every separator is a one-spoke arc");
  assert.deepEqual(facts.wedges[2].rgba, [85, 170, 255, 255],
                   "the selected sector carries the accent ink");
  assert.ok(facts.wedges.filter((w, i) => i !== 2)
    .every((w) => w.rgba[0] === 0 && w.rgba[1] === 0 && w.rgba[2] === 85),
    "the five unselected sectors carry the dim ink as a fact");
  assert.ok(facts.spokes.every((s) => s.rgba[0] === 0 && s.rgba[1] === 85 &&
                               s.rgba[2] === 85),
            "the separators carry the spike ink as a fact");

  assert.ok(input.length <= x.input_cap(), "the packed input fits the module");
  const memory = new Uint8Array(x.memory.buffer);
  memory.set(input, inputPtr);
  const opsLen = x.drawPage(input.length);
  assert.ok(opsLen > 0, `drawPage returned a positive ops length, got ${opsLen}`);
  assert.equal(x.overflow(), 0, "the AS writer did not overflow");
  assert.equal(x.ops_len(), opsLen, "ops_len agrees with drawPage's return");
  assert.equal(x.ops_segments(), segmentCount(cOps),
               "every C segment, including the last label intent");
  const asOps = Buffer.from(memory.slice(opsPtr, opsPtr + opsLen));

  /* A hosted page draws every frame: a per-record allocation would grow the
   * stub runtime's memory and detach the host's view on a later draw. */
  const bufferBefore = x.memory.buffer;
  for (let frame = 0; frame < 12; frame++) {
    new Uint8Array(x.memory.buffer).set(input, inputPtr);
    assert.equal(x.drawPage(input.length), opsLen, `draw ${frame + 2} is stable`);
  }
  assert.equal(x.memory.buffer, bufferBefore, "draw never grows linear memory");
  assert.equal(memory.buffer, bufferBefore, "the host's view stays attached");
  assert.equal(x.overflow(), 0, "no overflow across 13 draws");
  assert.deepEqual(Buffer.from(memory.slice(opsPtr, opsPtr + opsLen)), asOps,
                   "13 draws of the same packed facts produce the same ops");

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
  console.log("HOME_PARITY identical=1 hash_equal=1");
});

test("ONE packed fact: one wedge angle changes exactly its arc payload", () => {
  assert.ok(parity.x, "the parity fixture ran");
  const { x, input, ops, facts } = parity;
  const inputPtr = x.input_ptr();
  const opsPtr = x.ops_ptr();
  const memory = new Uint8Array(x.memory.buffer);
  const before = opPayloads(ops);

  /* The first wedge's a0 low byte is one packed scalar; the AS page emits
   * exactly one arc op from it. Segments are kept, payloads compared. */
  const chosen = facts.wedges[0];
  const mutateAt = chosen.at + 11;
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
               `exactly one op payload follows the wedge fact: ${JSON.stringify(changed)}`);
  assert.equal(changed[0].code, 0x4c, "the changed payload is an arc");
  assert.equal(changed[0].byte, 7, "only the arc's a0 low byte changed");
  assert.equal(changed[0].now, (original + 1) & 0xff);

  memory.set(input, inputPtr);
  const restoredLen = x.drawPage(input.length);
  const restored = Buffer.from(memory.slice(opsPtr, opsPtr + restoredLen));
  assert.deepEqual(restored, ops, "restoring the fact restores every byte");
});
