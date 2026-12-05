/* leafos-as-pages.test.mjs — six named sketches, one per LK_SCREEN_* id.
 *
 * The old page suites pinned byte identity against C captures. Those pages
 * are gone. This suite pins the shape that replaced them: six AS page classes
 * under as/pages/, indexed in core-screen order, each drawing from the CORE'S
 * OWN state record through the C façade. The shipped module is an IMPORTING
 * guest: its import set is asserted exactly, the core stays freestanding, and
 * the host binds only the discovered imports. The screen is a CORE fact — the
 * test drives lk_wasm_screen_req and reads the record the tick emitted — so a
 * page can never be handed a fact the core does not hold. Distinct frames
 * still prove six distinct page classes, not merely six successful calls.
 */
import test from "node:test";
import assert from "node:assert/strict";
import { createHash } from "node:crypto";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";
import {
  compileSketch, buildCore, createCore, instantiateSketch, assertCoreFreestanding,
  assertShippedImportSet, appendStateHost, frameBytes, rgba
} from "../tools/sketch-host.mjs";

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");
const PAGES = ["home", "browse", "playing", "playlist", "history", "settings"];

/* Pages name ink and angles semantically. Transport widths belong to
 * graphics.ts/world.ts, at the C boundary, never to sketch source. */
const FORBIDDEN_PAGE_TOKENS = [
  "BAM16", "Colour565", "bam16", "rgb565", "u8Wrap", "i32FromU16", "world.token("
];

test("page code carries no wire-shaped casts", () => {
  const dir = path.join(root, "as/pages");
  const files = fs.readdirSync(dir)
    .filter((name) => name.endsWith(".ts"))
    .map((name) => path.join(dir, name))
    .concat([path.join(root, "as/components.ts")]);
  assert.ok(files.length >= 7, "the page scan must cover six pages and components");
  for (const file of files) {
    const src = fs.readFileSync(file, "utf8");
    for (const token of FORBIDDEN_PAGE_TOKENS) {
      const at = src.indexOf(token);
      const line = at < 0 ? 0 : src.slice(0, at).split("\n").length;
      assert.equal(at, -1, `${path.relative(root, file)}:${line} uses ${token}`);
    }
  }
});

test("six named AS pages route from the core's record and draw distinct frames", async () => {
  for (const name of PAGES) {
    assert.ok(fs.existsSync(path.join(root, "as/pages", `${name}.ts`)),
              `as/pages/${name}.ts is missing`);
  }
  assert.ok(fs.existsSync(path.join(root, "as/pages.ts")), "the page registry is missing");

  const wasm = compileSketch(path.join(root, "as", "entry.ts"), "pages");
  const module = new WebAssembly.Module(fs.readFileSync(wasm));
  assertShippedImportSet(module);

  /* A core built from THIS SOURCE: the state channel is not in the committed
   * artefact until the release publishes it. */
  const core = await createCore(buildCore());
  assertCoreFreestanding(core.module);
  const sketch = await instantiateSketch(module, core);
  const x = sketch.exports;
  const hashes = new Set();

  for (let screen = 0; screen < PAGES.length; screen++) {
    /* The SCREEN is a core fact, so the test drives the core's own verb and
     * then reads the record the tick emitted — the page never gets a fact the
     * core does not hold. */
    assert.equal(core.exports.lk_wasm_screen_req(screen), 0, `screen ${screen} requested`);
    core.exports.lk_wasm_tick();
    appendStateHost(core, { bg: rgba(0, 0, 0), accent: rgba(80, 140, 255), label: "KIN" });
    const len = x.present(screen * 2);
    assert.ok(len > 0, `${PAGES[screen]} emitted no ops`);
    assert.equal(x.overflow(), 0, `${PAGES[screen]} overflowed the op arena`);
    assert.equal(x.state_present(), 1, `${PAGES[screen]} read a live record`);
    assert.equal(x.screen(), core.exports.lk_wasm_screen(), `the router read screen ${screen}`);
    assert.equal(x.active_sketch(), screen, `LK_SCREEN_${screen} selected ${PAGES[screen]}`);
    const bytes = frameBytes(sketch, len);
    hashes.add(createHash("sha256").update(bytes).digest("hex"));
  }
  assert.equal(hashes.size, PAGES.length, "each named page emitted a distinct frame");
  console.log(`AS_PAGES ok=${PAGES.length} distinct=${hashes.size} imports=${sketch.imports.length} ` +
              `crossings=${sketch.crossings.total} exports=${Object.keys(x).length}`);
});

test("the AS router owns PLAYING's wedge pop: one screenReq, no C double navigation", async () => {
  const guest = compileSketch(path.join(root, "as", "entry.ts"), "wedge-nav");
  const module = new WebAssembly.Module(fs.readFileSync(guest));
  const core = await createCore(buildCore());
  const sketch = await instantiateSketch(module, core);
  const x = sketch.exports;
  const requests = () => sketch.crossings.byName["lk_wasm_screen_req"] ?? 0;

  /* The guest announces itself through the one shipped door. From here the
   * C core records the wedge hit but leaves navigation to this router; the
   * native fallback is proved separately by the C nav-guest-owner gate. */
  assert.equal(core.exports.lk_wasm_screen_req(2), 0, "PLAYING requested");
  core.exports.lk_wasm_tick();
  assert.ok(x.present(0) > 0, "PLAYING presented");
  assert.equal(requests(), 0, "host requests are not guest crossings");
  assert.equal(x.active_sketch(), 2, "PLAYING page selected from world.screen");
  assert.equal(x.navDepth(), 1, "the AS stack starts at HOME");
  assert.equal(x.navCurrent(), 0, "host screen moves never touch the AS stack");

  core.exports.lk_wasm_event(2, 0, 100, 0); // top wedge: back / pop
  core.exports.lk_wasm_tick();
  assert.ok(x.present(2) > 0, "the wedge hit was presented");
  assert.equal(core.exports.lk_wasm_nav_event(1), 2, "the C core recorded a wedge");
  assert.equal(core.exports.lk_wasm_nav_event(5), 255, "its target is the pop link");
  assert.equal(requests(), 1, "the AS router made exactly one screenReq");
  assert.equal(core.exports.lk_wasm_screen(), 0, "pop requested the declared root id");
  assert.equal(x.navDepth(), 1, "a pop at the AS root is refused");
  assert.equal(x.navCurrent(), 0, "the root is still current");

  /* A ring page target pushes once; a later pop returns there. */
  assert.equal(core.exports.lk_wasm_screen_req(2), 0, "back to PLAYING");
  core.exports.lk_wasm_tick();
  assert.ok(x.present(4) > 0, "PLAYING presented again");
  core.exports.lk_wasm_event(2, 10923, 130, 0); // HOME's browse sector
  core.exports.lk_wasm_tick();
  assert.ok(x.present(6) > 0, "the ring hit was presented");
  assert.equal(requests(), 2, "exactly one screenReq for the ring crossing");
  assert.equal(core.exports.lk_wasm_screen(), 1, "the ring target landed");
  assert.equal(x.navDepth(), 2, "a page crossing pushed the AS stack");
  assert.equal(x.navCurrent(), 1, "BROWSE is the AS stack top");

  core.exports.lk_wasm_event(2, 0, 130, 0); // BROWSE's ring back sector: pop
  core.exports.lk_wasm_tick();
  assert.ok(x.present(8) > 0, "the pop hit was presented");
  assert.equal(requests(), 3, "one more crossing, one more screenReq");
  assert.equal(core.exports.lk_wasm_screen(), 0, "the AS pop returned to HOME");
  assert.equal(x.navDepth(), 1, "the AS pop removed exactly one entry");
  assert.equal(x.navCurrent(), 0, "HOME is current again");

  /* Re-presenting the same nav_seq must not navigate a second time. Detach
   * and the native fallback after it are proved by the C nav-guest-owner row. */
  const before = requests();
  assert.ok(x.present(10) > 0, "a repeat presentation still draws");
  assert.equal(requests(), before, "nav_seq dedupe made no second crossing");
  assert.equal(core.exports.lk_wasm_screen(), 0, "the screen stayed at HOME");
});
