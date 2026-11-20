/* leafos-as-browse.test.mjs — the hosted half of the BROWSE page-fact gate.
 *
 *  1. the native driver mounts the pinned catalog pack exactly as
 *     test_pack_bind.c does, drives the REAL lk_browse_page_draw through the
 *     capture door and writes page facts plus the C op stream;
 *  2. asc compiles as/entry.ts --runtime stub --use abort= --use trace=;
 *  3. the module instantiates with {} imports and draws through drawPage();
 *  4. op bytes are compared exactly and both streams are replayed on fresh
 *     cores, with the same caller-owned tile store, before lk_frame_hash is
 *     compared;
 *  5. one packed image flag changes exactly its matching image payload, then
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
const native = path.join(root, "build", "leafos-as-browse-tests");
const asc = path.join(root, "node_modules", ".bin", "asc");
const tmp = fs.mkdtempSync(path.join(os.tmpdir(), "leafos-as-browse-"));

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
                              "leafos-as-browse-tests"]);
  assert.equal(build.status, 0,
               `building the native fixture writer failed:\n${build.stdout}\n${build.stderr}`);
  assert.ok(fs.existsSync(native), `missing ${native}`);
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

function opLength(bytes, at) {
  const op = bytes[at];
  if (op === 0x00 || op === 0x45 || op === 0x46 || op === 0x48 || op === 0x4a) return 1;
  if (op === 0x50) return 2;
  if (op === 0x01 || op === 0x47) return 3;
  if (op === 0x49) return 4;
  if (op === 0x53) return 5;
  if (op === 0x4b || op === 0x52) return 7;
  if (op === 0x04 || op === 0x4d || op === 0x51) return 9;
  if (op === 0x02 || op === 0x4c) return 11;
  if (op === 0x03 || op === 0x05 || op === 0x07) return 12;
  if (op === 0xc5 || op === 0xca || op === 0xc6) return 14;
  if (op === 0xc9) return 16;
  if (op === 0xc8) return 17 + bytes.readUInt16LE(at + 11);
  if (op === 0x84) return 7 + bytes[at + 6];
  if (op === 0x06) return 10 + bytes[at + 9];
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

test("BROWSE: AssemblyScript op bytes and frame hash match the real C page", async () => {
  requireNative();
  const fixture = run(native, [tmp]);
  assert.equal(fixture.status, 0,
               `the C fixture writer failed:\n${fixture.stdout}\n${fixture.stderr}`);
  assert.match(fixture.stdout,
               /CAPTURE segments=23 sides=20 ellipse=1 sprite_facts=1 reflect_flags=0b rects=0 texts=0/);
  assert.match(fixture.stdout, /FIXTURE case=0 inputs=\d+ c_ops=585 segments=23 sides=20/);

  const binary = compile("as/entry.ts", path.join(tmp, "leafos-as-browse.wasm"));
  const x = await instantiate(binary);
  for (const name of ["draw", "drawPage", "input_ptr", "input_cap", "ops_ptr",
                      "ops_len", "ops_segments", "overflow", "memory"]) {
    assert.ok(x[name], `the module exports ${name}`);
  }
  const inputPtr = x.input_ptr();
  const opsPtr = x.ops_ptr();

  const input = fs.readFileSync(path.join(tmp, "inputs0.bin"));
  const cOps = fs.readFileSync(path.join(tmp, "c_ops0.bin"));
  assert.equal(input[0], 0x58, "BROWSE magic");
  assert.equal(input[1], 1, "the page-fact version");
  assert.equal(input[6], 20, "twenty side image facts: ten covers and ten feet");
  assert.equal(input[8], 1, "one medallion sprite fact is packed");
  assert.equal(input.readUInt16LE(40 + 20 * 14 + 12), 0xe000,
               "the medallion fact names the 0xE000 snapshot");
  assert.equal(input[40 + 20 * 14 + 12 + 15], 0,
               "emit is zero: C's 128 centre is a direct walk, no 0xC9 op");
  assert.equal(input[9], 0, "no placeholder rect facts");
  assert.equal(input[10], 0, "no caption facts: the medallion is the whole centre");
  assert.equal(input[11], 1, "the dim shadow ellipse fact");
  assert.equal(input.readInt32LE(12), 1, "the fixed browse cursor");
  assert.equal(input[5], 0, "the filter mask is zero");

  function draw(bytes) {
    new Uint8Array(x.memory.buffer, inputPtr, bytes.length).set(bytes);
    const len = x.drawPage(bytes.length);
    assert.ok(len > 0, `drawPage accepted the packed facts (${len})`);
    assert.equal(x.overflow(), 0, "no bounded arena overflowed");
    return Buffer.from(new Uint8Array(x.memory.buffer, opsPtr, len));
  }

  const asOps = draw(input);
  fs.writeFileSync(path.join(tmp, "as_ops0.bin"), asOps);
  assert.equal(asOps.length, cOps.length, "identical op-stream length");
  assert.deepEqual(asOps, cOps, "identical op bytes");
  assert.equal(segmentCount(asOps), 23, "same closed segment count as C");

  const verified = run(native, ["verify", tmp, "0"]);
  assert.equal(verified.status, 0,
               `the native verifier failed:\n${verified.stdout}\n${verified.stderr}`);
  assert.match(verified.stdout,
               /VERIFY case=0 identical=1 hash_equal=1 c_hash=([0-9a-f]{16}) as_hash=\1/);
  console.log("BROWSE_PARITY identical=1 hash_equal=1");

  /* MUTATION PROOF: one packed image flag (the first side cover's reverse-Y
   * bit) changes exactly that cover's 0xCA payload. The frame's CRC moves with
   * it, so compare opcode + payload only, then restore and compare all bytes. */
  const factAt = 40;        // IMAGE[0] after the 40-byte header
  const flagAt = factAt + 10;
  const before = opPayloads(asOps);
  const mutated = Buffer.from(input);
  assert.equal(mutated[flagAt], 0, "the first side cover has no flags");
  mutated[flagAt] = 0x01;   // IMAGE_FLAG_REVERSE_Y
  const mutOps = draw(mutated);
  assert.equal(mutOps.length, asOps.length, "the mutation changes no lengths");
  const after = opPayloads(mutOps);
  assert.equal(before.length, after.length, "the mutation changes no segments");
  const changed = [];
  for (let s = 0; s < before.length; s++) {
    assert.equal(before[s].length, after[s].length, "one op per segment stays");
    for (let o = 0; o < before[s].length; o++) {
      if (!before[s][o].equals(after[s][o])) changed.push({ s, o, op: before[s][o][0] });
    }
  }
  assert.deepEqual(changed, [{ s: 1, o: 0, op: 0xca }],
                   "exactly the first side cover image payload follows the flag");
  assert.equal(after[1][0][11], 0x01, "the payload carries the mutated flag byte");
  assert.equal(after[1][0].subarray(1, 10).toString("hex"),
               before[1][0].subarray(1, 10).toString("hex"),
               "the resource id and box are untouched");

  const restored = draw(input);
  assert.deepEqual(restored, cOps, "restoring the fact restores every byte");
  console.log("BROWSE_MUTATION changed_ops=1 segment=1 op=ca flag=01 restored=1");
});
