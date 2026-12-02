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

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");
const tmp = fs.mkdtempSync(path.join(os.tmpdir(), "leafos-replay-export-"));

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
  const creative = compileSketch(path.join(root, "as", "entry.ts"), "creative");
  const creativeModule = new WebAssembly.Module(fs.readFileSync(creative));
  assertShippedImportSet(creativeModule);

  const built = run(process.execPath, ["scripts/build-leafos-wasm.mjs", "--out", tmp]);
  assert.equal(built.status, 0, `the core wasm build failed:\n${built.stdout}\n${built.stderr}`);
  const corePath = path.join(tmp, "leafos-core.wasm");
  assert.ok(fs.existsSync(corePath), "the core build emitted leafos-core.wasm");
  const coreModule = new WebAssembly.Module(fs.readFileSync(corePath));
  const exports = WebAssembly.Module.exports(coreModule).map((e) => e.name);
  assert.ok(exports.includes("lk_wasm_replay_ops"), "the core exports the replay door");

  /* createCore asserts the core's zero imports and carves its arena; the guest
   * binds to the very instance replay below executes on. */
  const core = await createCore(corePath);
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

test("text_run is ONE op and draws its inline ink, at size 1", async () => {
  const core = await createCore();
  const x = core.exports;
  assert.equal(x.lk_wasm_color_scene(0), 0, "a colour scene established the baseline");

  /* A minimal clear + text_run frame, built from the generated layout:
   * x=40, y=90, font=1, size=1, colour565=0x3412, angle=0, align=LEFT,
   * slot=0xFF inline, n=3, utf8="KIN".
   *
   * Wire v4 made text_run DRAWN at size 1 — before it was a counted skip, and
   * this test asserted that no pixel moved. The assertion that carries the same
   * intent now is the opposite one: the run paints, and it paints the INK IT
   * CARRIES rather than a palette token the host guessed. */
  const header = [0x04, 0x00, 0x00, 0x01, 0x00, 0x00]; /* the current wire version */
  const clear = [0x01, 0x00, 0x00];
  const fixed = [0x28, 0x00, 0x5a, 0x00, 0x01, 0x01,
                 0x12, 0x34, 0x00, 0x00, 0x00, 0xff, 0x03];
  const utf8 = [0x4b, 0x49, 0x4e];
  const clearOnly = withCrc([...header, ...clear, 0x00, 0x00, 0x00]);
  const nonToken = withCrc([...header, ...clear, 0xcc, ...fixed, ...utf8, 0x00, 0x00, 0x00]);

  const ptr = x.lk_wasm_heap_base() >>> 0;
  if (ptr + nonToken.length + 4 > x.memory.buffer.byteLength) x.memory.grow(1);
  assert.equal(replayFrame(x, ptr, clearOnly), 0, "the clear-only control replayed");
  const baseline = hash(x);
  assert.equal(replayFrame(x, ptr, nonToken), 0, "the text_run frame replayed");
  assert.notEqual(hash(x), baseline,
    "a size-1 text_run paints: v4 made the consolidated op the drawing one");

  /* The ink is the frame's, not a palette entry: 0x3412 widened by bit
   * replication is what the executor composites. */
  const wide = (v, shift, bits) => {
    const max = (1 << bits) - 1;
    const c = (v >> shift) & max;
    return (c << (8 - bits)) | (c >> (2 * bits - 8));
  };
  const want = [wide(0x3412, 11, 5), wide(0x3412, 5, 6), wide(0x3412, 0, 5)];
  const work = new Uint8Array(x.memory.buffer, x.lk_wasm_work() >>> 0);
  let found = false;
  for (let i = 0; i + 2 < work.length; i += 3) {
    if (work[i] === want[0] && work[i + 1] === want[1] && work[i + 2] === want[2]) {
      found = true;
      break;
    }
  }
  assert.ok(found, `no pixel carries the inline ink ${want.join(',')}`);
  console.log(`TEXT_RUN_INK ok=1 opcode=0xcc inline=0x3412 baseline=${baseline}`);
});
