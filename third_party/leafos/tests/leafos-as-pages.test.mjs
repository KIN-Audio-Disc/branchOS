/* leafos-as-pages.test.mjs — six named sketches, one per LK_SCREEN_* id.
 *
 * The old page suites pinned byte identity against C captures. Those pages
 * are gone. This suite pins the shape that replaced them: six AS page classes
 * under as/pages/, indexed in core-screen order, each drawing from the World
 * block alone. It compiles the same export surface, writes one World per
 * screen and proves the router selects that page and emits a distinct frame.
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
const tmp = fs.mkdtempSync(path.join(os.tmpdir(), "leafos-as-pages-"));
const PAGES = ["home", "browse", "playing", "playlist", "history", "settings"];

function writeWorld(view, ptr, screen, tick) {
  for (let i = 0; i < 64; i++) view.setUint8(ptr + i, 0);
  view.setUint16(ptr + 0, 0x574c, true);
  view.setUint8(ptr + 2, 1);
  view.setUint8(ptr + 3, screen);
  view.setUint8(ptr + 4, 1);  /* menuPolar */
  view.setUint8(ptr + 5, 1);  /* menuLayer */
  view.setUint8(ptr + 6, 1);  /* playing */
  view.setUint8(ptr + 7, 1);  /* ringOn */
  view.setUint16(ptr + 10, 2 + screen, true);
  view.setUint16(ptr + 12, 6, true);
  view.setUint32(ptr + 14, tick, true);
  view.setUint8(ptr + 18, 72);
  view.setUint8(ptr + 19, 1);
  view.setUint16(ptr + 20, 20, true);
  view.setUint16(ptr + 22, 7, true);
  view.setUint32(ptr + 24, 12, true);
  view.setUint32(ptr + 28, 180, true);
  view.setUint8(ptr + 33, 1);
  for (let i = 0; i < 4; i++) view.setUint8(ptr + 48 + i, 1);
  view.setUint16(ptr + 52, 3, true);
  new Uint8Array(view.buffer, ptr + 56, 3).set([0x4b, 0x49, 0x4e]);
}

test("six named AS pages route from World facts and draw distinct frames", async () => {
  for (const name of PAGES) {
    assert.ok(fs.existsSync(path.join(root, "as/pages", `${name}.ts`)),
              `as/pages/${name}.ts is missing`);
  }
  assert.ok(fs.existsSync(path.join(root, "as/pages.ts")), "the page registry is missing");
  assert.ok(fs.existsSync(asc), `${asc} is missing: run npm ci`);

  const wasm = path.join(tmp, "pages.wasm");
  const compiled = spawnSync(asc, ["as/entry.ts", "--outFile", wasm,
                                   "--runtime", "stub", "--use", "abort=", "--use", "trace="],
                             { cwd: root, encoding: "utf8", maxBuffer: 16 * 1024 * 1024 });
  assert.equal(compiled.status, 0, `asc failed:\n${compiled.stdout}\n${compiled.stderr}`);

  const module = await WebAssembly.compile(fs.readFileSync(wasm));
  assert.deepEqual(WebAssembly.Module.imports(module), [], "no host imports");
  const x = (await WebAssembly.instantiate(module, {})).exports;
  const view = new DataView(x.memory.buffer);
  const ptr = x.world_ptr();
  const hashes = new Set();

  for (let screen = 0; screen < PAGES.length; screen++) {
    writeWorld(view, ptr, screen, screen * 2);
    const len = x.drawWorld(64);
    assert.ok(len > 0, `${PAGES[screen]} emitted no ops`);
    assert.equal(x.overflow(), 0, `${PAGES[screen]} overflowed the op arena`);
    assert.equal(x.world_screen(), screen, `the router read screen ${screen}`);
    assert.equal(x.active_sketch(), screen, `LK_SCREEN_${screen} selected ${PAGES[screen]}`);
    const bytes = Buffer.from(new Uint8Array(x.memory.buffer, x.ops_ptr(), len));
    hashes.add(createHash("sha256").update(bytes).digest("hex"));
  }
  assert.equal(hashes.size, PAGES.length, "each named page emitted a distinct frame");
  console.log(`AS_PAGES ok=${PAGES.length} distinct=${hashes.size} exports=${Object.keys(x).length}`);
});
