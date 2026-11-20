/* leafos-as-playlist.test.mjs — the hosted half of the PLAYLIST byte-identity
 * gate. No golden, no hardcoded op bytes: the fixture comes from the real C
 * page, and the two streams are compared before their frames are compared.
 *
 * 1. native binary writes a deterministic fixture + the C page's op bytes;
 * 2. asc compiles as/entry.ts with --runtime stub --use abort= --use trace=;
 * 3. the module is instantiated with {} imports (no DOM, no allocator, no WASI);
 * 4. the same packed input is fed to draw() and the AS ops are written out;
 * 5. the native binary replays both streams on fresh cores and prints hashes.
 */
import test from "node:test";
import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { fileURLToPath } from "node:url";

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");
const native = path.join(root, "build", "leafos-as-playlist-tests");
const asc = path.join(root, "node_modules", ".bin", "asc");
const tmp = fs.mkdtempSync(path.join(os.tmpdir(), "leafos-as-parity-"));

function run(command, args, options = {}) {
  const r = spawnSync(command, args, {
    cwd: root,
    encoding: "utf8",
    maxBuffer: 16 * 1024 * 1024,
    ...options,
  });
  if (r.error) throw r.error;
  return r;
}

function requireNative() {
  /* ALWAYS rebuild: a stale binary from before a capture-door edit answers
   * the old CLI and silently writes fixture files into a directory named
   * after a mode flag. The build is one target, not the whole tree. */
  const build = run("cmake", ["--build", "build", "--target",
                              "leafos-as-playlist-tests"]);
  assert.equal(build.status, 0,
               `building the native fixture writer failed:\n${build.stdout}\n${build.stderr}`);
  assert.ok(fs.existsSync(native), `missing ${native}`);
}

function firstDifference(a, b) {
  const n = Math.min(a.length, b.length);
  for (let i = 0; i < n; i++) {
    if (a[i] !== b[i]) return i;
  }
  return a.length === b.length ? -1 : n;
}

test("PLAYLIST: AssemblyScript op bytes and frame hash match C", async () => {
  requireNative();
  const seq = run(native, ["seq"]);
  assert.equal(seq.status, 0,
               `the capture-door sequence check failed:\n${seq.stdout}\n${seq.stderr}`);
  assert.match(seq.stdout, /CAPTURE SEQ first=\d+ second=\d+ after_detach=\d+/);

  const fixture = run(native, [tmp]);
  assert.equal(fixture.status, 0,
               `the C fixture writer failed:\n${fixture.stdout}\n${fixture.stderr}`);
  assert.match(fixture.stdout, /^FIXTURE inputs=\d+ c_ops=\d+/m);

  assert.ok(fs.existsSync(asc), `${asc} is missing: run npm ci`);
  const wasm = path.join(tmp, "leafos-as-ops.wasm");
  const compiled = run(asc, [
    "as/entry.ts",
    "--outFile", wasm,
    "--runtime", "stub",
    "--use", "abort=",
    "--use", "trace=",
  ]);
  assert.equal(compiled.status, 0,
               `asc failed:\n${compiled.stdout}\n${compiled.stderr}`);
  assert.ok(fs.existsSync(wasm), "asc produced a module");

  const binary = fs.readFileSync(wasm);
  const module = await WebAssembly.compile(binary);
  assert.deepEqual(WebAssembly.Module.imports(module), [],
                   "the stub module must instantiate with {} imports");
  const instance = await WebAssembly.instantiate(module, {});
  const x = instance.exports;
  for (const name of ["draw", "input_ptr", "input_cap", "ops_ptr", "ops_len",
                      "memory"]) {
    assert.ok(x[name], `the module exports ${name}`);
  }

  const input = fs.readFileSync(path.join(tmp, "inputs.bin"));
  const inputPtr = x.input_ptr();
  assert.ok(input.length <= x.input_cap(), "the packed input fits the module");
  const memory = new Uint8Array(x.memory.buffer);
  memory.set(input, inputPtr);

  const opsLen = x.draw(input.length);
  assert.ok(opsLen > 0, `draw returned a positive ops length, got ${opsLen}`);
  assert.equal(x.overflow(), 0, "the AS writer did not overflow");
  assert.equal(x.ops_len(), opsLen, "ops_len agrees with draw's return");
  assert.ok(x.ops_segments() >= 2, "the page closed more than one segment");

  const opsPtr = x.ops_ptr();
  const asOps = Buffer.from(memory.slice(opsPtr, opsPtr + opsLen));

  /* REUSE: a hosted page draws every frame. A per-frame `new Color()` or a
   * `modeAdjust()` returning a fresh Box grows stub-runtime memory, detaches a
   * host's Uint8Array view and breaks the caller on frame 2 — invisible to a
   * one-shot parity test. Pin buffer identity AND byte stability over 41 draws. */
  const bufferBefore = x.memory.buffer;
  for (let frame = 0; frame < 40; frame++) {
    new Uint8Array(x.memory.buffer).set(input, inputPtr);
    assert.equal(x.draw(input.length), opsLen, `draw ${frame + 2} has the same length`);
  }
  assert.equal(x.memory.buffer, bufferBefore, "draw never grows linear memory");
  assert.equal(memory.buffer, bufferBefore, "the host's view stays attached");
  assert.equal(memory.byteLength, bufferBefore.byteLength, "the view keeps its length");
  assert.equal(x.overflow(), 0, "no writer overflow across reused draws");
  assert.deepEqual(Buffer.from(memory.slice(opsPtr, opsPtr + opsLen)), asOps,
                   "41 draws of the same packed input produce the same ops");

  fs.writeFileSync(path.join(tmp, "as_ops.bin"), asOps);
  const cOps = fs.readFileSync(path.join(tmp, "c_ops.bin"));

  const at = firstDifference(cOps, asOps);
  const hex = (buf, i) => (i >= 0 && i < buf.length ? buf[i].toString(16) : "-");
  assert.equal(at, -1,
               `op byte ${at}: C=${hex(cOps, at)} AS=${hex(asOps, at)}` +
               ` (C ${cOps.length} B, AS ${asOps.length} B, first diff in ${tmp})`);
  assert.deepEqual(asOps, cOps, "complete op streams are byte-identical");

  const verify = run(native, ["verify", tmp]);
  assert.equal(verify.status, 0,
               `the native verifier failed:\n${verify.stdout}\n${verify.stderr}`);
  assert.match(verify.stdout, /AS_PARITY identical=1 hash_equal=1/);
  console.log("AS_PARITY identical=1 hash_equal=1");
});

/* The parity page never calls push/pop, so a diff stack that restores the keys
 * dirty at push time instead of the keys CHANGED in the scope would pass it.
 * p5's States.takeDiff/applyDiff is the contract; this probe compiles against
 * the shipped operations layer and reads the style record directly. */
test("p5 style stack: pop restores what the scope changed, not what push saw", async () => {
  assert.ok(fs.existsSync(asc), `${asc} is missing: run npm ci`);
  const rel = (file) => {
    const p = path.relative(tmp, path.join(root, "as", file)).replace(/\\/g, "/");
    return (p.startsWith("..") ? p : `./${p}`).replace(/\.ts$/, "");
  };
  const probe = path.join(tmp, "state-probe.ts");
  fs.writeFileSync(probe, `
import { Graphics, StyleDiffStack, DIFF_DEPTH, DIFF_KEYS } from "${rel("graphics.ts")}";
import { OpWriter, Color } from "${rel("wire.ts")}";

const frame = new Uint8Array(4096);
const out = new Uint8Array(4096);
const verts = new Uint8Array(1020);
const keys = new Uint8Array(DIFF_DEPTH * DIFF_KEYS);
const prev = new Uint32Array(DIFF_DEPTH * DIFF_KEYS);
const bases = new Uint32Array(DIFF_DEPTH);
const parents = new Uint32Array(DIFF_DEPTH);
const result = new Uint8Array(8);
const writer = new OpWriter(frame, out);
const diffs = new StyleDiffStack(keys, prev, bases, parents);
const g = new Graphics(writer, diffs, verts);

export function result_ptr(): i32 { return <i32>result.dataStart; }
export function run(): i32 {
  result[0] = g.states.fillColor.r;                  // 255, clean at outer push
  g.push();
  g.fill(new Color(10, 0, 0, 255));
  result[1] = g.states.fillColor.r;                  // 10
  g.push();
  g.fill(new Color(20, 0, 0, 255));
  result[2] = g.states.fillColor.r;                  // 20
  g.pop();
  result[3] = g.states.fillColor.r;                  // 10: inner scope restored
  g.pop();
  result[4] = g.states.fillColor.r;                  // 255: outer scope restored
  g.fill(new Color(70, 0, 0, 255));                  // parent's own dirty key
  g.push();
  g.fill(new Color(30, 0, 0, 255));
  result[5] = g.states.fillColor.r;                  // 30
  g.pop();
  result[6] = g.states.fillColor.r;                  // 70, parent's value kept
  g.push();                                         // empty scope
  g.pop();
  result[7] = g.states.fillColor.r;                  // 70
  return diffs.overflow ? -1 : 8;
}
`);

  const wasm = path.join(tmp, "state-probe.wasm");
  const compiled = run(asc, [
    probe, "--outFile", wasm, "--runtime", "stub",
    "--use", "abort=", "--use", "trace=",
  ]);
  assert.equal(compiled.status, 0,
               `the state probe did not compile:\n${compiled.stdout}\n${compiled.stderr}`);
  const module = await WebAssembly.compile(fs.readFileSync(wasm));
  assert.deepEqual(WebAssembly.Module.imports(module), [],
                   "the state probe is freestanding too");
  const x = (await WebAssembly.instantiate(module, {})).exports;
  assert.equal(x.run(), 8, "the diff stack stayed within its fixed depth");
  const view = new Uint8Array(x.memory.buffer, x.result_ptr(), 8);
  assert.deepEqual([...view], [255, 10, 20, 10, 255, 30, 70, 70],
                   "nested pop follows p5 States.takeDiff/applyDiff");
});
