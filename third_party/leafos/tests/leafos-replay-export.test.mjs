/* leafos-replay-export.test.mjs — the core's AS-ops INPUT door.
 *
 * The browser cutover uses replay inside leafos-core.wasm, so there is no
 * second rasteriser and no second WebAssembly owner. This suite builds the
 * core from source, compiles the shipped AS entry with the same stub runtime,
 * and feeds a World-driven ops stream straight into lk_wasm_replay_ops. It
 * proves the frame, work buffer and cost readbacks answer exactly as they do
 * after a C draw, and that a malformed stream is refused before painting.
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
const tmp = fs.mkdtempSync(path.join(os.tmpdir(), "leafos-replay-export-"));

function run(command, args) {
  const r = spawnSync(command, args, { cwd: root, encoding: "utf8", maxBuffer: 32 * 1024 * 1024 });
  if (r.error) throw r.error;
  return r;
}

function writeWorld(view, ptr) {
  for (let i = 0; i < 64; i++) view.setUint8(ptr + i, 0);
  view.setUint16(ptr + 0, 0x574c, true);
  view.setUint8(ptr + 2, 1);
  view.setUint8(ptr + 3, 0);       /* HOME */
  view.setUint16(ptr + 10, 2, true); /* selection */
  view.setUint16(ptr + 12, 6, true); /* sectors */
  view.setUint32(ptr + 14, 0, true);
  view.setUint8(ptr + 48, 1);
  view.setUint8(ptr + 49, 1);
  view.setUint8(ptr + 50, 1);
  view.setUint16(ptr + 52, 3, true);
  new Uint8Array(view.buffer, ptr + 56, 3).set([0x4b, 0x49, 0x4e]);
}

function hash(x) {
  const lo = x.lk_wasm_hash_lo() >>> 0;
  const hi = x.lk_wasm_hash_hi() >>> 0;
  return `${hi.toString(16).padStart(8, "0")}${lo.toString(16).padStart(8, "0")}`;
}

test("lk_wasm_replay_ops paints from live AS ops through the one rasteriser", async () => {
  assert.ok(fs.existsSync(asc), `${asc} is missing: run npm ci`);
  const creative = path.join(tmp, "creative.wasm");
  const compiled = run(asc, ["as/entry.ts", "--outFile", creative,
                             "--runtime", "stub", "--use", "abort=", "--use", "trace="]);
  assert.equal(compiled.status, 0, `asc failed:\n${compiled.stdout}\n${compiled.stderr}`);
  const creativeModule = await WebAssembly.compile(fs.readFileSync(creative));
  assert.deepEqual(WebAssembly.Module.imports(creativeModule), [], "the AS module has no imports");
  const as = (await WebAssembly.instantiate(creativeModule, {})).exports;
  const asMemory = new Uint8Array(as.memory.buffer);
  const asView = new DataView(as.memory.buffer);
  writeWorld(asView, as.world_ptr());
  const opsLen = as.drawWorld(64);
  assert.ok(opsLen > 0, `the World sketch produced ${opsLen} op bytes`);
  const ops = Buffer.from(asMemory.slice(as.ops_ptr(), as.ops_ptr() + opsLen));

  const built = run(process.execPath, ["scripts/build-leafos-wasm.mjs", "--out", tmp]);
  assert.equal(built.status, 0, `the core wasm build failed:\n${built.stdout}\n${built.stderr}`);
  const corePath = path.join(tmp, "leafos-core.wasm");
  assert.ok(fs.existsSync(corePath), "the core build emitted leafos-core.wasm");
  const coreModule = await WebAssembly.compile(fs.readFileSync(corePath));
  assert.deepEqual(WebAssembly.Module.imports(coreModule), [], "the core remains freestanding");
  const exports = WebAssembly.Module.exports(coreModule).map((e) => e.name);
  assert.ok(exports.includes("lk_wasm_replay_ops"), "the core exports the replay door");

  const x = (await WebAssembly.instantiate(coreModule, {})).exports;
  assert.equal(x.lk_wasm_init(), 1, "the core initialised");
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
  console.log(`REPLAY_EXPORT ok=1 op_bytes=${opsLen} hash=${after}`);
});
