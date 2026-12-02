/* bench-import-spike.mjs — host-only timing for the option-B import path.
 *
 * Same setup as tests/leafos-import-spike.test.mjs: compile the standalone
 * probe with the pinned asc flags, instantiate the committed core with ZERO
 * imports, bind its three scalar sketch exports, then time the guest's
 * emit_imports() (fill + box + flush = three wasm crossings per iteration).
 * There is no clock in the core or in the guest; process.hrtime.bigint() is
 * the host's stopwatch, and the core's own work counters are printed beside
 * the timings so a fast frame is not mistaken for a frame that drew nothing.
 *
 * Usage: node tools/bench-import-spike.mjs [--iters N]   (N defaults to 100)
 */
import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { fileURLToPath } from "node:url";

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");
const asc = path.join(root, "node_modules", ".bin", "asc");
const tmp = fs.mkdtempSync(path.join(os.tmpdir(), "leafos-import-bench-"));

const itersArg = process.argv.indexOf("--iters");
const iters = itersArg >= 0 ? Number(process.argv[itersArg + 1]) : 100;
assert.ok(Number.isInteger(iters) && iters > 0,
          `--iters must be a positive integer (got ${process.argv[itersArg + 1] ?? "missing"})`);

assert.ok(fs.existsSync(asc), `${asc} is missing: run npm ci`);
const wasm = path.join(tmp, "probe.wasm");
const compiled = spawnSync(asc, ["tests/fixtures/as-import-probe.ts", "--outFile", wasm,
                                 "--runtime", "stub", "--use", "abort=", "--use", "trace="],
                           { cwd: root, encoding: "utf8", maxBuffer: 16 * 1024 * 1024 });
assert.equal(compiled.status, 0, `asc failed:\n${compiled.stdout}\n${compiled.stderr}`);

const module = await WebAssembly.compile(fs.readFileSync(wasm));
assert.deepEqual(WebAssembly.Module.imports(module)
                   .map((i) => `${i.module}.${i.name}`).sort(),
                 ["leafos.lk_wasm_box", "leafos.lk_wasm_fill", "leafos.lk_wasm_sketch_flush"],
                 "the bench guest must use exactly the three scalar imports");

const coreModule = new WebAssembly.Module(fs.readFileSync(path.join(root, "dist", "leafos-core.wasm")));
assert.deepEqual(WebAssembly.Module.imports(coreModule), [], "the published core must stay freestanding");
const core = (await WebAssembly.instantiate(coreModule, {})).exports;
assert.equal(core.lk_wasm_init(), 1, "lk_wasm_init carves the core arena");

const guest = (await WebAssembly.instantiate(module, { leafos: {
  lk_wasm_fill: core.lk_wasm_fill,
  lk_wasm_box: core.lk_wasm_box,
  lk_wasm_sketch_flush: core.lk_wasm_sketch_flush
} })).exports;

/* Warm up the JIT without polluting the sample. */
for (let i = 0; i < 10; i++) assert.equal(guest.emit_imports(), 0, "warm-up import refused");

const samples = new Float64Array(iters);
for (let i = 0; i < iters; i++) {
  const t0 = process.hrtime.bigint();
  const rc = guest.emit_imports();
  const t1 = process.hrtime.bigint();
  assert.equal(rc, 0, `iteration ${i}: an import refused`);
  samples[i] = Number(t1 - t0);
}
samples.sort();
const min = samples[0];
const median = samples[Math.floor((iters - 1) / 2)];
const p95 = samples[Math.min(iters - 1, Math.ceil(0.95 * iters) - 1)];

console.log(`BENCH iters=${iters} crossings=3 min_ns=${min.toFixed(0)} ` +
            `median_ns=${median.toFixed(0)} p95_ns=${p95.toFixed(0)} ` +
            `gfx_ops=${core.lk_wasm_gfx_ops()} dirty_lines=${core.lk_wasm_dirty_lines()} ` +
            `panel_bytes=${core.lk_wasm_panel_bytes()} touched_pixels=${core.lk_wasm_touched_pixels()} ` +
            `cycles=${core.lk_wasm_cycles()}`);
