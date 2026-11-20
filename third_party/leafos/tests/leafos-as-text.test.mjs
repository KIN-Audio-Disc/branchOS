/* leafos-as-text.test.mjs — the hosted half of the SETTINGS text-seam gate.
 *
 * 1. native driver captures the real C page and writes PAGE FACTS;
 * 2. asc compiles as/entry.ts --runtime stub --use abort= --use trace=;
 * 3. the module instantiates with {} imports and draws through drawPage();
 * 4. the generated pin emitters are the oracle for 0x84 and 0xC2 field order,
 *    and short blobs are refused before reserve (no stale bytes in a CRC'd
 *    frame);
 * 5. one page fact (a byte of the uppercased name) is mutated and exactly
 *    its one run payload follows;
 * 6. the native verifier compares both streams and replays both frames.
 */
import test from "node:test";
import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { fileURLToPath } from "node:url";

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");
const native = path.join(root, "build", "leafos-as-text-tests");
const asc = path.join(root, "node_modules", ".bin", "asc");
const tmp = fs.mkdtempSync(path.join(os.tmpdir(), "leafos-as-text-"));

function run(command, args) {
  const r = spawnSync(command, args, {
    cwd: root, encoding: "utf8", maxBuffer: 16 * 1024 * 1024,
  });
  if (r.error) throw r.error;
  return r;
}

function requireNative() {
  /* ALWAYS rebuild the one target: a stale binary would answer the old CLI
   * and write a fixture nobody verified. */
  const build = run("cmake", ["--build", "build", "--target",
                              "leafos-as-text-tests"]);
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
 * as/screens/settings/state.ts. Only their shape is repeated here, never any
 * captured op bytes. */
const FACT_HEADER = 34;

function packedFacts(buf) {
  assert.equal(buf[0], 0x54, "SETTINGS magic");
  assert.equal(buf[1], 2, "the page-fact version");
  const rowCount = buf.readUInt16LE(2);
  const runCount = buf.readUInt16LE(4);
  const nameLen = buf[6];
  const menuLayer = buf[7];
  const menuPolar = buf[8];
  const nameAt = FACT_HEADER;
  let at = nameAt + nameLen;

  const rows = [];
  for (let k = 0; k < rowCount; k++) {
    const n = buf.readUInt16LE(at + 10);
    const size = 16 + n;
    rows.push({ at, size, n });
    at += size;
  }
  const faceNameLen = buf[33];
  const faceAt = at + 6; /* font, flags, weight, fallback, nameLen */
  at = faceAt + faceNameLen;

  const runs = [];
  for (let k = 0; k < runCount; k++) {
    const n = buf[at + 11];
    const size = 12 + n;
    runs.push({ at, size, n, nameAt: buf[at + 10] });
    at += size;
  }
  assert.equal(at, buf.length, "the fact stream ends at the packed length");
  return {
    nameAt, nameLen, name: buf.toString("ascii", nameAt, nameAt + nameLen),
    menuLayer, menuPolar, rows, runs,
    faceAt, faceNameLen,
    faceName: buf.toString("ascii", faceAt, faceAt + faceNameLen),
  };
}

function opLength(bytes, at) {
  const op = bytes[at];
  if (op === 0x47 || op === 0x50) return 3 - (op === 0x50 ? 1 : 0);
  if (op === 0x53) return 5;
  if (op === 0x51) return 9;
  if (op === 0x52) return 7;
  if (op === 0xc8) return 17 + bytes.readUInt16LE(at + 11);
  if (op === 0x84) return 7 + bytes[at + 6];
  if (op === 0x06) return 10 + bytes[at + 9];
  if (op === 0xc2) return 12 + bytes[at + 11];
  throw new Error(`unexpected opcode 0x${op.toString(16)} at ${at}`);
}

/* Opcode + payload, per segment: framing (seq, length, END_FRAME, CRC) is
 * deliberately excluded so the mutation proof measures PAYLOADS only. */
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

let parityInput;
let parityOps;
let parityExports;

test("SETTINGS: AssemblyScript op bytes and frame hash match C", async () => {
  requireNative();
  const fixture = run(native, [tmp]);
  assert.equal(fixture.status, 0,
               `the C fixture writer failed:\n${fixture.stdout}\n${fixture.stderr}`);
  assert.match(fixture.stdout, /^FIXTURE inputs=\d+ c_ops=\d+ rows=\d+ runs=\d+/m);
  assert.match(fixture.stdout, /CAPTURE segments=\d+ rows=\d+ faces=1 runs=\d+ angled=0/);

  const binary = compile("as/entry.ts", path.join(tmp, "leafos-as-text.wasm"));
  const x = await instantiate(binary);
  for (const name of ["draw", "drawPage", "input_ptr", "input_cap", "ops_ptr",
                      "ops_len", "ops_segments", "overflow", "memory"]) {
    assert.ok(x[name], `the module exports ${name}`);
  }

  const input = fs.readFileSync(path.join(tmp, "inputs.bin"));
  const facts = packedFacts(input);
  assert.equal(facts.name, "SETTINGS", "the uppercased registry name is a fact");
  assert.equal(facts.menuLayer, 1, "the menu-layer gate is a fact");
  assert.equal(facts.menuPolar, 1, "the polar-menu gate is a fact");
  assert.ok(facts.rows.length > 0, "the C rasteriser's coverage rows are facts");
  assert.ok(facts.runs.length > 0, "the run intents are facts");
  assert.ok(facts.faceNameLen > 0, "the once-per-segment face is a fact");

  const inputPtr = x.input_ptr();
  assert.ok(input.length <= x.input_cap(), "the packed input fits the module");
  const memory = new Uint8Array(x.memory.buffer);
  memory.set(input, inputPtr);
  const opsLen = x.drawPage(input.length);
  assert.ok(opsLen > 0, `drawPage returned a positive ops length, got ${opsLen}`);
  assert.equal(x.overflow(), 0, "the AS writer did not overflow");
  assert.equal(x.ops_len(), opsLen, "ops_len agrees with drawPage's return");
  const cOps = fs.readFileSync(path.join(tmp, "c_ops.bin"));
  assert.equal(x.ops_segments(), opPayloads(cOps).length,
               "every C segment, including the final flush");

  const opsPtr = x.ops_ptr();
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
                   "41 draws of the same packed input produce the same ops");

  fs.writeFileSync(path.join(tmp, "as_ops.bin"), asOps);
  const at = firstDifference(cOps, asOps);
  const hex = (buf, i) => (i >= 0 && i < buf.length ? buf[i].toString(16) : "-");
  assert.equal(at, -1,
               `op byte ${at}: C=${hex(cOps, at)} AS=${hex(asOps, at)}` +
               ` (C ${cOps.length} B, AS ${asOps.length} B, fixture ${tmp})`);
  assert.deepEqual(asOps, cOps, "complete op streams are byte-identical");

  const verify = run(native, ["verify", tmp]);
  assert.equal(verify.status, 0,
               `the native verifier failed:\n${verify.stdout}\n${verify.stderr}`);
  assert.match(verify.stdout, /TEXT_PARITY identical=1 hash_equal=1/);

  /* The fixture cannot be a whole-frame copy: no captured header or CRC was
   * packed, and the proof below changes exactly one reconstructed payload. */
  assert.equal(input.indexOf(cOps.subarray(2, 11)), -1,
               "no captured frame header was copied into the packed input");

  parityInput = input;
  parityOps = asOps;
  parityExports = x;
  console.log("TEXT_PARITY identical=1 hash_equal=1");
});

test("0x84 / 0xC2 field order and pre-reserve blob guard", async () => {
  requireNative();
  const oracle = run(native, ["wire", tmp]);
  assert.equal(oracle.status, 0,
               `the generated-emitter oracle failed:\n${oracle.stdout}\n${oracle.stderr}`);
  const expected = fs.readFileSync(path.join(tmp, "wire.bin"));
  assert.equal(expected[8], 0x84,
               "the generated frame opens with a font_face op");

  const rel = path.relative(tmp, path.join(root, "as", "wire.ts"))
    .replace(/\\/g, "/").replace(/\.ts$/, "");
  const probePath = path.join(tmp, "text-wire-probe.ts");
  fs.writeFileSync(probePath, `
import { OpWriter, Color } from "${rel.startsWith("..") ? rel : "./" + rel}";

const frame = new Uint8Array(256);
const out = new Uint8Array(256);
const w = new OpWriter(frame, out);
const name = new Uint8Array(5);
const utf8 = new Uint8Array(4);
const short = new Uint8Array(2);
name[0] = 70; name[1] = 79; name[2] = 78; name[3] = 84; name[4] = 33;
utf8[0] = 0x41; utf8[1] = 0xC3; utf8[2] = 0xA9; utf8[3] = 0x7F;
const ink = new Color(238, 238, 242, 255);

export function guard(): i32 {
  const len0 = w.len;
  const out0 = w.outLen;
  w.fontFace(7, 3, 513, 0xFE, short, 5);
  w.textAngle(-1234, 5678, 7, 9, 0xABCD, -16384, short, 4);
  w.text(1, 2, 1, 2, 0xABCD, short, 4);
  w.textStyled(1, 2, 1, 2, 0, 0, 0xABCD, short, 4);
  w.coverageBlit(1, 2, 3, 4, 3, 4, ink, short);
  if (w.len != len0 || w.outLen != out0 || w.overflow) return -1;
  w.fontFace(7, 3, 513, 0xFE, name, 5);
  w.textAngle(-1234, 5678, 7, 9, 0xABCD, -16384, utf8, 4);
  w.flush();
  return w.outLen;
}
export function ops_ptr(): i32 { return <i32>out.dataStart; }
export function ops_len(): i32 { return w.outLen; }
`);
  const x = await instantiate(compile(probePath, path.join(tmp, "text-wire-probe.wasm")));
  assert.equal(x.guard(), expected.length,
               "short blobs wrote nothing; the valid ops closed one segment");
  const view = new Uint8Array(x.memory.buffer, x.ops_ptr(), x.ops_len());
  assert.equal(view[8], 0x84, "the first op is font_face");
  assert.equal(view[8 + 7 + 5], 0xc2, "the second op is text_angle");
  assert.deepEqual(Buffer.from(view), expected,
                   "AS emitters match the pin's generated C emitters byte for byte");
});

test("ONE page fact changes exactly ONE op payload, then restores", () => {
  assert.ok(parityInput && parityOps && parityExports, "the parity fixture ran");
  const x = parityExports;
  const inputPtr = x.input_ptr();
  const opsPtr = x.ops_ptr();
  const memory = new Uint8Array(x.memory.buffer);
  const facts = packedFacts(parityInput);
  const uses = new Map();
  for (const run of facts.runs) {
    const at = facts.nameAt + run.nameAt;
    uses.set(at, (uses.get(at) || 0) + 1);
  }
  const run = facts.runs.find((r) => r.n === 1 &&
                              uses.get(facts.nameAt + r.nameAt) === 1);
  assert.ok(run, "a one-byte run names a name byte used by exactly one run");
  const at = facts.nameAt + run.nameAt;
  const original = parityInput[at];
  const before = opPayloads(parityOps);

  memory.set(parityInput, inputPtr);
  memory[inputPtr + at] = (original + 1) & 0xff;
  const mutatedLen = x.drawPage(parityInput.length);
  const mutated = Buffer.from(memory.slice(opsPtr, opsPtr + mutatedLen));
  const after = opPayloads(mutated);

  assert.equal(after.length, before.length, "segment count did not change");
  const changed = [];
  for (let s = 0; s < before.length; s++) {
    assert.equal(after[s].length, before[s].length, `op count in segment ${s}`);
    for (let i = 0; i < before[s].length; i++) {
      const d = firstDifference(before[s][i], after[s][i]);
      if (d !== -1) changed.push({ segment: s, op: i, byte: d,
                                   was: before[s][i][d], now: after[s][i][d] });
    }
  }
  assert.equal(changed.length, 1,
               `exactly one op payload follows the page fact: ${JSON.stringify(changed)}`);
  assert.equal(before[changed[0].segment][changed[0].op][0], 0x06,
               "the changed payload is a text run");
  assert.equal(changed[0].byte, 10, "only the run's UTF-8 byte changed");
  assert.equal(changed[0].now, (original + 1) & 0xff);

  memory.set(parityInput, inputPtr);
  const restoredLen = x.drawPage(parityInput.length);
  const restored = Buffer.from(memory.slice(opsPtr, opsPtr + restoredLen));
  assert.deepEqual(restored, parityOps, "restoring the fact restores every byte");
});
