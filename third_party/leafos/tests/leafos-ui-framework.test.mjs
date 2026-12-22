// leafos-ui-framework.test.mjs — the UI/UX framework core proof (UI §4, §10).
//
// The probe compiles src/ui/* AS-IS through tools/sketch-host.mjs: no JS
// reimplementation of the layout maths or polar geometry. Every assertion
// reads a value the wasm module itself computed.
import test from "node:test";
import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import {
  compileSketch, buildCore, createCore, instantiateSketch, appendStateHost,
  frameBytes
} from "../tools/sketch-host.mjs";
import { root } from "./harness.mjs";

const wasmPath = compileSketch(
  path.join(root, "tests", "fixtures", "as-ui-framework-probe.ts"), "ui-framework");
const mod = new WebAssembly.Module(fs.readFileSync(wasmPath));
assert.deepEqual(WebAssembly.Module.imports(mod), [],
  "the framework probe is pure AS: no imports, no clock, no door");
const wasm = new WebAssembly.Instance(mod, {}).exports;

const Q = 65536;
const call = (name, ...args) => {
  const ret = wasm[name](...args);
  return { ret, q1: wasm.q1(), q2: wasm.q2(), q3: wasm.q3(), q4: wasm.q4() };
};
const pack = (r, g, b, a) => ((r & 255) | ((g & 255) << 8) | ((b & 255) << 16) | ((a & 255) << 24)) | 0;

test("rectangular layout maths: stacks, alignment and SafeCircle refusal", () => {
  /* VStack: child A 40x20, spacing 4, child B 60x30 -> 60x54; y=0/24 */
  const v = call("runVStack");
  assert.equal(v.ret, 0);
  assert.equal(v.q1, 60 * Q);
  assert.equal(v.q2, 54 * Q);
  assert.equal(v.q3, 0);
  assert.equal(v.q4, 24 * Q);

  const h = call("runHStack");
  assert.equal(h.ret, 0);
  assert.equal(h.q1, 104 * Q);
  assert.equal(h.q2, 30 * Q);
  assert.equal(h.q3, 0);
  assert.equal(h.q4, 44 * Q);

  const z = call("runZStack");
  assert.equal(z.ret, 0);
  assert.equal(z.q1, 60 * Q);
  assert.equal(z.q2, 30 * Q);
  assert.equal(z.q3, 10 * Q, "40-wide child is centred in the 60-wide ZStack");
  assert.equal(z.q4, 0, "60-wide child is flush at x=0");

  /* SafeCircle on the full 240 panel: 120x100 child centred inside the
   * 158px safe square; a 200px child is refused by name. */
  const safeOk = call("safeRun", 0);
  assert.equal(safeOk.ret, 0);
  assert.equal(safeOk.q1, 60 * Q);
  assert.equal(safeOk.q2, 70 * Q);
  assert.equal(safeOk.q3, 120 * Q);
  assert.equal(safeOk.q4, 100 * Q);
  const safeBig = call("safeRun", 1);
  assert.equal(safeBig.ret, -2, "LAYOUT_OUTSIDE_CIRCLE");
});

test("environment: one default home, scoped override, global token moves consumers", () => {
  /* The node's .environment(ENV_SAFE_RADIUS, 80) scopes only its subtree:
   * 120px child exceeds 113px safe square -> refused; plain sibling fits. */
  assert.equal(call("envRun", 0).ret, -2, "scoped safeRadius 80 refuses 120px");
  assert.equal(call("envRun", 1).ret, 0, "default safeRadius 112 fits 120px");
  assert.equal(call("envRun", 2).ret, -2,
    "changing the one base default moves the default consumer too");

  const stack = call("envStack");
  assert.equal(stack.ret, -1, "base default fg is opaque white");
  assert.equal(stack.q1, pack(255, 0, 0, 255), "scoped frame sees the override");
  assert.equal(stack.q2, -1, "the base frame is untouched by the scope");
  assert.equal(stack.q3, 1, "one overlay frame pushed");
  assert.equal(stack.q4, -1, "pop restored the base frame");

  const keys = call("envPolarKeys");
  assert.equal(keys.q1, 77, "EnvLabelRadius set/get");
  assert.equal(keys.q2, 3, "EnvBezel set/get");
  assert.equal(keys.q3, 6, "EnvSectorCount default");
  assert.equal(keys.q4, 0, "EnvGridRings default");
  const more = call("envPolarMore");
  assert.equal(more.q1, 8, "EnvSectorCount override");
  assert.equal(more.q2, 3, "EnvGridRings override");
  assert.equal(more.q3, 6, "previous sector count restored");
  assert.equal(more.q4, 0, "previous grid rings restored");
});

test("modifiers: phases, order, paint never moves bounds, 9th refused", () => {
  const c = call("modConstants");
  assert.equal(c.q1, 8, "MODIFIER_LIMIT");
  assert.equal(c.q2, -11, "LAYOUT_MODIFIER_LIMIT");
  assert.equal(c.q3, 0, "padding is LAYOUT_PHASE");
  assert.equal(c.q4, 1, "fill is PAINT_PHASE");
  assert.equal(c.ret, 2, "onTap is EVENT_PHASE");

  /* padding(10) then frame(200x100): frame wraps padding -> 200x100.
   * frame then padding: padding wraps frame -> 220x120. Order matters. */
  const a = call("modRun", 0);
  assert.equal(a.ret, 0);
  assert.equal(a.q1, 200 * Q);
  assert.equal(a.q2, 100 * Q);
  const b = call("modRun", 1);
  assert.equal(b.ret, 0);
  assert.equal(b.q1, 220 * Q);
  assert.equal(b.q2, 120 * Q);
  /* Paint modifiers (opacity/fill/dither) never change bounds */
  const p = call("modRun", 2);
  assert.equal(p.ret, 0);
  assert.equal(p.q1, 40 * Q);
  assert.equal(p.q2, 20 * Q);

  const nine = call("modNine");
  assert.equal(nine.q1, -11, "the 9th modifier is the named limit");
  assert.equal(nine.q2, 8, "the chain stays at 8");
});

test("polar geometry: round-trip, arc/chord, nearest sector, safe box, cell", () => {
  /* angle 0 = 12 o'clock (0, -r) in screen coordinates */
  const up = call("polarXY", 90 * Q, 0);
  assert.equal(up.q1, 120 * Q, "panel centre x");
  assert.ok(Math.abs(up.q2 - 30 * Q) <= 512, `y near 30px, got ${up.q2 / Q}`);
  const right = call("polarXY", 90 * Q, 16384);
  assert.ok(Math.abs(right.q1 - 210 * Q) <= 512, "90deg clockwise is +x");
  assert.ok(Math.abs(right.q2 - 120 * Q) <= 512, "3 o'clock keeps panel centre y");

  const rp = call("xyPolar", (120 + 90) * Q, 120 * Q);
  assert.equal(rp.q1, 90 * Q, "xyToPolar radius Q16");
  assert.ok(Math.abs(rp.q2 - 16384) <= 256, "xyToPolar angle on the table step");

  const rt = call("xyPolar", up.q1, up.q2);
  assert.ok(Math.abs(rt.q1 - 90 * Q) <= 256, "round-trip radius");
  assert.ok(Math.min(Math.abs(rt.q2 - 0), 65536 - Math.abs(rt.q2 - 0)) <= 256,
    "round-trip angle at 12 o'clock");

  /* arc = r * theta; chord = 2 r sin(theta/2); cardinals via the pin table */
  const span = 10922; // 60 degrees
  const math = call("polarMath", 90 * Q, span);
  const expectArc = Number((BigInt(90 * Q) * BigInt(span) * 411775n) / 4294967296n);
  assert.equal(math.q1, expectArc);
  const half = Math.sin((span / 65536) * 2 * Math.PI / 2);
  assert.ok(Math.abs(math.q2 - 2 * 90 * Q * half) < 2 * Q,
    "chord approximates 2r sin(span/2) within one 256-step table step");
  assert.equal(math.q3, 1, "nearestSector(60deg, 6) is sector 1");
  assert.equal(math.q4, span, "angleNormalize keeps a BAM in range");

  const box = call("safeBoxQuery", 112);
  assert.equal(box.ret, 158, "safe square side for r=112");
  assert.equal(box.q1, 41 * Q);
  assert.equal(box.q2, 41 * Q);
  assert.equal(box.q3, 158 * Q);
  assert.equal(box.q4, 158 * Q);

  const cell = call("cellQuery", 40 * Q, 60 * Q, 0, 16384, 50 * Q, 8192);
  assert.equal(cell.q1, 1, "cellContains inside radius+span");
  assert.ok(cell.q2 > 0 && cell.q3 > 0, "cellCentre returns a polar->xy point");
  const out = call("cellQuery", 40 * Q, 60 * Q, 0, 16384, 70 * Q, 8192);
  assert.equal(out.q1, 0, "cellContains outside the radial band");
});

test("polar Ring fixed sectors: region, polar hit and out-of-ring control", () => {
  const r = call("ringRun");
  assert.equal(r.ret, 0);
  assert.equal(r.q1, 104 * Q, "sector 0 inner r Q16");
  assert.equal(r.q2, 116 * Q, "sector 0 outer r Q16");
  assert.equal(r.q3, 60074, "sector 0 starts at the 330deg midpoint");
  assert.equal(r.q4, 60074 + 10923, "sector 0 spans 60 degrees in BAM");

  const hit = call("ringHitQ", 0, 110 * Q);
  assert.equal(hit.ret, 1);
  assert.equal(hit.q2, 100, "sector 0 carries onTap action 100");
  const outR = call("ringHitQ", 0, 90 * Q);
  assert.equal(outR.ret, 0, "r=90 is inside the hub, not the ring band");
  assert.equal(wasm.ringHitSector(0, 110 * Q), 0,
    "the framework sector index matches the RING declaration index (nav resolver)");
  assert.equal(wasm.ringHitSector(10923, 110 * Q), 1,
    "60deg resolves to the declared browse sector");
});

test("PolarGrid: cell assignment, spanning children and polar hit agreement", () => {
  const run = call("gridPolarRun");
  assert.equal(run.ret, 0);
  assert.equal(run.q1, 40 * Q, "ring 0 inner");
  assert.equal(run.q2, 60 * Q, "ring 0 outer");
  assert.equal(run.q3, 57344, "spanning child starts 45deg before sector 0");
  assert.equal(run.q4, 57344 + 32768, "two cells = 180 degrees span");

  const c1 = call("gridPolarChild", 1);
  assert.equal(c1.q1, 40 * Q);
  assert.equal(c1.q2, 60 * Q);
  assert.equal(c1.q3, 24576, "next child starts at sector 2 midpoint 135deg");
  assert.equal(c1.q4, 24576 + 16384);
  const c3 = call("gridPolarChild", 3);
  assert.equal(c3.q1, 60 * Q, "ring 1 inner after ring 0 filled");
  assert.equal(c3.q2, 80 * Q);
  assert.equal(c3.q3, 57344, "ring 1 starts at its own sector 0");
  assert.equal(c3.q4, 57344 + 16384);

  const hit0 = call("gridPolarHit", 0, 50 * Q);
  assert.equal(hit0.ret, 1);
  assert.equal(hit0.q2, 30, "spanning child owns sector 0");
  const hit1 = call("gridPolarHit", 32768, 50 * Q);
  assert.equal(hit1.ret, 1);
  assert.equal(hit1.q2, 31, "angle 180deg is in the next child sector");
  const out = call("gridPolarHit", 0, 90 * Q);
  assert.equal(out.ret, 0, "out-of-ring hit is refused");
});

test("ArcList, Sector, AlongArc and Radial polar containers", () => {
  const a = call("arcListRun");
  assert.equal(a.ret, 0);
  assert.equal(a.q1, 50 * Q);
  assert.equal(a.q2, 70 * Q);
  assert.equal(a.q3, 0);
  assert.equal(a.q4, 16384, "row 0 is the first 90-degree slice");
  const aHit = call("arcListHitQ", 32768, 60 * Q);
  assert.equal(aHit.ret, 1);
  assert.equal(aHit.q2, 62, "row 2 action id");
  const aOut = call("arcListHitQ", 32768, 80 * Q);
  assert.equal(aOut.ret, 0, "outside the ArcList band");

  const s = call("sectorRun");
  assert.equal(s.ret, 0);
  assert.equal(s.q1, 20 * Q, "child 0 inner");
  assert.equal(s.q2, 50 * Q, "child 0 outer (radial stack midpoint)");
  assert.equal(s.q3, 50 * Q);
  assert.equal(s.q4, 80 * Q);

  const al = call("alongRun", 0);
  assert.equal(al.ret, 0);
  assert.ok(Math.abs(al.q1 - 120 * Q) <= 512, "anchor at polarToXY(90, 0) x");
  assert.ok(Math.abs(al.q2 - 30 * Q) <= 512, "anchor y");
  assert.equal(al.q3, 20 * Q);
  assert.equal(al.q4, 10 * Q);
  const alBig = call("alongRun", 1);
  assert.equal(alBig.ret, -3, "LAYOUT_ARC_TOO_WIDE for a run wider than the chord");

  const rad = call("radialRun");
  assert.equal(rad.ret, 0);
  assert.equal(rad.q1, 0 | (2 << 8) | (3 << 16) | (4 << 24),
    "Radial maps wash=bg, ring=ring, hub label=text, progress=indicator");
});

test("preferredRing scopes the polar ring keys for its subtree only", () => {
  const p = call("preferredRun");
  assert.equal(p.ret, 0);
  assert.equal(p.q1, 100 * Q, "inner radius from .preferredRing");
  assert.equal(p.q2, 110 * Q, "outer radius from .preferredRing");
  assert.equal(p.q3, 90, "the base EnvLabelRadius is unchanged");
  assert.equal(p.q4, 0, "the env stack was popped back to base");
});

test("negative controls: 9th modifier, third motion slot, disabled/tile/out-of-band", () => {
  const nine = call("modNine");
  assert.equal(nine.q1, -11);
  assert.equal(nine.q2, 8);

  assert.equal(call("motionSlot", 0).ret, 0, "slots 0 and 1 are legal");
  assert.equal(call("motionSlot", 1).ret, -12, "a repeated slot is the third tween");
  assert.equal(call("motionSlot", 2).ret, -12, "slot outside 0..1 is refused");
  const mc = call("motionConsts");
  assert.equal(mc.q1, 2);
  assert.equal(mc.q2, -12);

  assert.equal(call("tileNeg", 5 * Q, 5 * Q).ret, 0,
    "a tile rect outside the panel circle cannot be hit");
  assert.equal(call("disabledRun").q1, 1, "disabled flag folded from the modifier");
  assert.equal(call("disabledHit").ret, 0, "disabled nodes are skipped by hitTest");
});

test("geometry <-> hit agreement: row band, tile rect∩circle, polar ring", () => {
  const l = call("listRun");
  assert.equal(l.ret, 0);
  assert.equal(l.q1, 42 * Q, "row0 band starts at cy - r");
  assert.equal(l.q2, 12 * Q, "row0 band height is 2r");
  const inRow = call("listHitY", 48 * Q);
  assert.equal(inRow.ret, 1);
  assert.equal(inRow.q2, 40, "row0 onTap action");
  const outRow = call("listHitY", 100 * Q);
  assert.equal(outRow.ret, 0);

  const g = call("gridRun");
  assert.equal(g.ret, 0);
  assert.equal(g.q1, 41 * Q, "Grid safe box origin x");
  assert.equal(g.q2, 41 * Q);
  assert.equal(g.q3, 77 * Q, "tile width from the safe square");
  assert.equal(g.q4, 74 * Q);
  const gHit = call("gridHit", 0);
  assert.equal(gHit.ret, 1);
  assert.equal(gHit.q2, 50, "tile 0 action");
});

test("determinism, cache reuse, no allocation after init, op-count sanity", async () => {
  const c = call("cacheRun");
  assert.equal(c.q1, 1, "first layout ran once");
  assert.equal(c.q2, 0, "no reuse on first layout");
  assert.equal(c.q3, 1, "same epoch did not run layout again");
  assert.equal(c.q4, 1, "same epoch reused the cached bounds");

  /* All measured operations ran with no growth of the probe's linear memory
   * after module init: the framework allocates only while views are built. */
  const before = wasm.memory.buffer.byteLength;
  call("ringRun"); call("gridPolarRun"); call("arcListRun"); call("sectorRun");
  call("alongRun", 0); call("radialRun"); call("preferredRun"); call("ringHitQ", 0, 110 * Q);
  assert.equal(wasm.memory.buffer.byteLength, before,
    "no allocation after init (probe memory is unchanged)");

  /* The shipped guest: same (screen, shell, tick) gives byte-identical
   * frames, the frame is non-empty and stays well under the 8192 B cap. */
  const guestWasm = compileSketch(path.join(root, "src", "entry.ts"), "ui-guest");
  const guestMod = new WebAssembly.Module(fs.readFileSync(guestWasm));
  const run = async (screen) => {
    const core = await createCore(buildCore());
    const sketch = await instantiateSketch(guestMod, core);
    assert.equal(core.exports.lk_wasm_screen_req(screen), 0);
    for (let i = 0; i < 31; i++) core.exports.lk_wasm_tick();
    appendStateHost(core, { label: "KIN", cover: 7 });
    const memBefore = sketch.exports.memory.buffer.byteLength;
    const len = sketch.exports.present(0);
    assert.ok(len > 0 && len <= 8192, `frame ${screen} length ${len}`);
    assert.equal(sketch.exports.overflow(), 0, "no overflow");
    assert.equal(sketch.exports.memory.buffer.byteLength, memBefore,
      "present allocates no linear memory");
    return Buffer.from(frameBytes(sketch, len));
  };
  const a0 = await run(0), b0 = await run(0);
  assert.deepEqual(a0, b0, "HOME frame is deterministic");
  const a2 = await run(2), b2 = await run(2);
  assert.deepEqual(a2, b2, "PLAYING frame is deterministic");
  assert.notDeepEqual(a0, a2, "distinct pages emit distinct frames");
});
