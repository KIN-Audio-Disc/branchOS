/* leafos-import-spike.test.mjs — option B, measured end to end.
 *
 * The shipped as/entry.ts keeps its zero-import contract. This row compiles a
 * SEPARATE guest (tests/fixtures/as-import-probe.ts) with the same asc flags as
 * tests/leafos-as-pages.test.mjs, asserts its only host calls are the three
 * scalar sketch imports, drives one fixed fill+box frame through the wasm
 * artefact, and compares that C segment with the same frame drawn locally by
 * AssemblyScript's OpWriter. Byte identity here is the decision evidence:
 * a mismatch means the import path is a second producer, not a shorter way to
 * reach the one producer.
 */
import test from "node:test";
import assert from "node:assert/strict";
import { createHash } from "node:crypto";
import { spawnSync } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { fileURLToPath } from "node:url";

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");
const asc = path.join(root, "node_modules", ".bin", "asc");
const tmp = fs.mkdtempSync(path.join(os.tmpdir(), "leafos-import-spike-"));
const IMPORTS = [
  "leafos.lk_wasm_box",
  "leafos.lk_wasm_fill",
  "leafos.lk_wasm_sketch_flush"
];

test("scalar sketch imports emit the C bytes the AS writer emits locally", async () => {
  assert.ok(fs.existsSync(asc), `${asc} is missing: run npm ci`);
  const wasm = path.join(tmp, "probe.wasm");
  const compiled = spawnSync(asc, ["tests/fixtures/as-import-probe.ts", "--outFile", wasm,
                                   "--runtime", "stub", "--use", "abort=", "--use", "trace="],
                             { cwd: root, encoding: "utf8", maxBuffer: 16 * 1024 * 1024 });
  assert.equal(compiled.status, 0, `asc failed:\n${compiled.stdout}\n${compiled.stderr}`);

  const module = await WebAssembly.compile(fs.readFileSync(wasm));
  const imports = WebAssembly.Module.imports(module);
  assert.deepEqual(imports.map((i) => `${i.module}.${i.name}`).sort(), IMPORTS,
                   "the probe must import exactly the three scalar sketch wrappers");
  assert.ok(imports.every((i) => i.kind === "function"),
            "an import other than a scalar function crossed the guest boundary");

  const coreBytes = fs.readFileSync(path.join(root, "dist", "leafos-core.wasm"));
  const coreModule = new WebAssembly.Module(coreBytes);
  assert.deepEqual(WebAssembly.Module.imports(coreModule), [],
                   "the published core must stay freestanding");
  const core = (await WebAssembly.instantiate(coreModule, {})).exports;
  assert.equal(core.lk_wasm_init(), 1, "lk_wasm_init carves the core arena");

  const guest = (await WebAssembly.instantiate(module, { leafos: {
    lk_wasm_fill: core.lk_wasm_fill,
    lk_wasm_box: core.lk_wasm_box,
    lk_wasm_sketch_flush: core.lk_wasm_sketch_flush
  } })).exports;

  assert.equal(guest.emit_imports(), 0, "all three imports must answer GFX_OP_OK");
  assert.equal(guest.fill_rc_get(), 0, "lk_wasm_fill did not answer GFX_OP_OK");
  assert.equal(guest.box_rc_get(), 0, "lk_wasm_box did not answer GFX_OP_OK");
  assert.equal(guest.flush_rc_get(), 0, "lk_wasm_sketch_flush did not answer GFX_OP_OK");

  /* The C buffer is the core's and lasts only until the next verb: copy it,
   * and check the sequence before AND after the copy (a difference is a torn
   * read, not a frame). */
  const ptr = core.lk_wasm_sketch();
  const len = core.lk_wasm_sketch_len();
  const seqBefore = core.lk_wasm_sketch_seq();
  assert.ok(ptr > 0 && len > 0, "the imported frame produced no C segment");
  const imported = Uint8Array.from(new Uint8Array(core.memory.buffer, ptr, len));
  assert.equal(core.lk_wasm_sketch_seq(), seqBefore, "the segment copy was torn");

  const localLen = guest.emit_local();
  assert.equal(localLen, len, "the local writer emitted a different frame length");
  const local = Uint8Array.from(new Uint8Array(guest.memory.buffer, guest.ops_ptr(), guest.ops_len()));
  assert.deepEqual(local, imported, "the AS local frame is not byte-identical to the imported C frame");

  const digest = createHash("sha256").update(Buffer.from(imported)).digest("hex");
  const localDigest = createHash("sha256").update(Buffer.from(local)).digest("hex");
  console.log(`SPIKE imports=${imports.length} crossings=3 bytes=${len} seq=${seqBefore} ` +
              `sha256=${digest} local=${localDigest}`);
});
