#!/usr/bin/env node
/* bench-live.mjs — measure the LIVE leafOS draw path through shipped imports.
 *
 * The C scene corpus in tests/scenes_expect.c is historical: those pages were
 * retired and their scenes no longer paint a frame. A benchmark of them would
 * report timings for a blank panel. This tool drives what actually ships:
 *
 *   AS World fact -> drawWorld() -> the module's 14 Sketch imports -> C op
 *   segment -> host framing -> lk_wasm_replay_ops -> panel
 *
 * Both halves are built from source with the same commands the replay suite
 * uses. The shared host in tools/sketch-host.mjs discovers the guest's real
 * imports, asserts they are the shipped fourteen, counts every crossing, and
 * keeps the core freestanding. The clock lives in this host tool only; the
 * core and the AS module remain freestanding and clock-free. For each screen
 * it prints the median producer time, the median replay time, the crossings
 * per producer frame, and the core's deterministic work counters and frame
 * hash. Byte and replay hashes are checked on every iteration, so a timing
 * row can never hide a non-deterministic draw.
 *
 * usage: node tools/bench-live.mjs [--iters N] [--screen NAME]
 */
import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import { createHash } from "node:crypto";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { performance } from "node:perf_hooks";
import { fileURLToPath } from "node:url";
import {
  compileSketch, createCore, instantiateSketch, assertShippedImportSet,
  appendStateHost, frameBytes, rgba
} from "./sketch-host.mjs";

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");
const tmp = fs.mkdtempSync(path.join(os.tmpdir(), "leafos-bench-live-"));
const PAGES = ["home", "browse", "playing", "playlist", "history", "settings"];

function run(command, args) {
  const r = spawnSync(command, args, { cwd: root, encoding: "utf8", maxBuffer: 32 * 1024 * 1024 });
  if (r.error) throw r.error;
  if (r.status !== 0) {
    console.error(r.stdout, r.stderr);
    process.exit(1);
  }
  return r;
}

function stats(samples) {
  const sorted = samples.slice().sort((a, b) => a - b);
  return {
    min: sorted[0],
    median: sorted[Math.floor(sorted.length / 2)],
    p95: sorted[Math.floor((sorted.length - 1) * 95 / 100)],
  };
}

function hashCore(x) {
  const lo = x.lk_wasm_hash_lo() >>> 0;
  const hi = x.lk_wasm_hash_hi() >>> 0;
  return `${hi.toString(16).padStart(8, "0")}${lo.toString(16).padStart(8, "0")}`;
}

function parseArgs(argv) {
  let iters = 50;
  let only = null;
  for (let i = 0; i < argv.length; i++) {
    if (argv[i] === "--iters" && i + 1 < argv.length) {
      iters = Number(argv[++i]);
      if (!Number.isInteger(iters) || iters < 1) {
        console.error("bench-live: --iters needs a positive integer");
        process.exit(2);
      }
    } else if (argv[i] === "--screen" && i + 1 < argv.length) {
      only = argv[++i];
      if (!PAGES.includes(only)) {
        console.error(`bench-live: unknown screen '${only}'`);
        process.exit(2);
      }
    } else {
      console.error(`bench-live: unknown argument '${argv[i]}'`);
      process.exit(2);
    }
  }
  return { iters, only };
}

async function main() {
  const { iters, only } = parseArgs(process.argv.slice(2));

  const wasm = compileSketch(path.join(root, "src", "entry.ts"), "bench-live");
  const module = new WebAssembly.Module(fs.readFileSync(wasm));
  assertShippedImportSet(module);
  run(process.execPath, ["scripts/build-leafos-wasm.mjs", "--out", tmp]);

  const core = await createCore(path.join(tmp, "leafos-core.wasm"));
  const x = core.exports;
  x.lk_wasm_color_scene(0);
  const dst = x.lk_wasm_heap_base() >>> 0;

  for (let screen = 0; screen < PAGES.length; screen++) {
    const name = PAGES[screen];
    if (only !== null && only !== name) continue;

    /* The presentation loop refuses a repeated tick, so each producer sample
     * gets a fresh guest instance on the SAME core. The state is the core's own
     * record (one tick plus the shell's half); instantiation and that setup are
     * outside the clock. */
    x.lk_wasm_screen_req(screen);
    x.lk_wasm_tick();
    appendStateHost(core, { bg: rgba(0, 0, 0), accent: rgba(80, 140, 255), label: "KIN" });
    const first = await instantiateSketch(module, core);
    const len = first.exports.present(screen * 2);
    if (len <= 0 || first.exports.overflow() !== 0) {
      console.error(`bench-live: ${name} produced no ops or overflowed`);
      process.exit(1);
    }
    const ops = frameBytes(first, len);
    const opHash = createHash("sha256").update(ops).digest("hex");
    const segments = first.exports.ops_segments();
    const crossings = first.crossings.total;
    const produce = [];

    for (let i = 0; i < iters; i++) {
      const sketch = await instantiateSketch(module, core);
      const as = sketch.exports;
      const t0 = performance.now();
      const got = as.present(screen * 2);
      produce.push((performance.now() - t0) * 1e6);
      if (got !== len || as.overflow() !== 0 || sketch.crossings.total !== crossings ||
          createHash("sha256").update(frameBytes(sketch, got)).digest("hex") !== opHash) {
        console.error(`bench-live: ${name} is not deterministic in the producer`);
        process.exit(1);
      }
    }

    if (dst + ops.length > x.memory.buffer.byteLength) x.memory.grow(1);
    new Uint8Array(x.memory.buffer).set(ops, dst);
    if (x.lk_wasm_replay_ops(dst, len) !== 0) {
      console.error(`bench-live: ${name} ops were refused by the core`);
      process.exit(1);
    }
    const frame = hashCore(x);
    const replay = [];
    for (let i = 0; i < iters; i++) {
      new Uint8Array(x.memory.buffer).set(ops, dst);
      const t0 = performance.now();
      if (x.lk_wasm_replay_ops(dst, len) !== 0) {
        console.error(`bench-live: ${name} replay failed on iteration ${i}`);
        process.exit(1);
      }
      replay.push((performance.now() - t0) * 1e6);
      if (hashCore(x) !== frame) {
        console.error(`bench-live: ${name} is not deterministic in the executor`);
        process.exit(1);
      }
    }

    const p = stats(produce);
    const r = stats(replay);
    console.log(`BENCH ${name} iters=${iters} ops=${len} segments=${segments} ` +
                `crossings=${crossings} produce_ns_min=${Math.round(p.min)} ` +
                `produce_ns_median=${Math.round(p.median)} replay_ns_min=${Math.round(r.min)} ` +
                `replay_ns_median=${Math.round(r.median)} replay_ns_p95=${Math.round(r.p95)} ` +
                `gfx_ops=${x.lk_wasm_gfx_ops()} dirty_lines=${x.lk_wasm_dirty_lines()} ` +
                `touched_pixels=${x.lk_wasm_touched_pixels()} ` +
                `ops_sha256=${opHash.slice(0, 16)} frame=${frame}`);
  }
}

main();
