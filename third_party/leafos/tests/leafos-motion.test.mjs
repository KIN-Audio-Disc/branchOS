/* leafos-motion.test.mjs — the AS tween surface, proved through real wasm.
 *
 * A standalone fixture (tests/fixtures/as-motion-probe.ts) instantiates the
 * shipped Tween and AngularTween against the published core's existing
 * motion-ease door. Nothing in src/entry.ts or the 24-import shipped contract
 * changes: the probe's one import is that same verb, and its exports are all
 * integer scalars. Intermediate frames — not just endpoints — are what prove
 * sampling, wrap and retarget continuity actually happen.
 */
import test from "node:test";
import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import {
  API, STATE_LANE_CORE, STATE_LANE_HOST, STATE_LANE_MOTION,
  appendStateHost, buildCore, compileSketch, createCore, instantiateSketch
} from "../tools/sketch-host.mjs";
import { OPS } from "../third_party/kin-engines/kdp/ops/generated/ops_host.mjs";
import { root } from './harness.mjs';

const LINEAR = 0;
const SMOOTH = 1;

const wasmPath = compileSketch(path.join(root, "tests", "fixtures", "as-motion-probe.ts"),
                               "motion-probe");
const bytes = fs.readFileSync(wasmPath);
const module = new WebAssembly.Module(bytes);
const core = await createCore();
const sketch = await instantiateSketch(module, core, null);
const x = sketch.exports;

function driveTween(curve, ticks) {
  x.tweenReset(0, 1000, ticks, curve);
  const samples = [];
  for (let i = 0; i <= ticks; i++) {
    samples.push(x.tweenSample());
    x.tweenTick();
  }
  return samples;
}

function driveAngle(from, to, ticks, curve) {
  x.angleReset(from, to, ticks, curve);
  const samples = [];
  for (let i = 0; i <= ticks; i++) {
    samples.push(x.angleSample());
    x.angleTick();
  }
  return samples;
}

test("linear and smoothstep frames are interior, increasing and distinct", () => {
  for (const curve of [LINEAR, SMOOTH]) {
    const samples = driveTween(curve, 8);
    assert.equal(samples[0], 0, "curve did not start at the from value");
    assert.equal(samples[8], 1000, "curve did not land exactly on the to value");
    for (let i = 1; i < 8; i++) {
      assert.ok(samples[i] > samples[i - 1] && samples[i] < 1000,
                `${curve} tick ${i} is not a strict interior frame: ${samples[i]}`);
    }
    assert.equal(new Set(samples).size, 9, "two ticks produced the same sample");
  }
  assert.equal(x.smoothSample(), 500, "smoothstep midpoint is not the exact halfway value");
});

test("BAM16 takes the short path across zero, both ways, and retargets from the last sample", () => {
  assert.equal(x.angleFold(65500, 100), 136, "forward gap was not folded at half a turn");
  assert.equal(x.angleFold(100, 65500), -136, "reverse gap was not folded at half a turn");
  assert.equal(x.angleFold(0, 32768), -32768, "exact half turn must travel backwards");

  assert.deepEqual(driveAngle(65500, 100, 4, LINEAR), [65500, 65534, 32, 66, 100]);
  assert.deepEqual(driveAngle(100, 65500, 4, LINEAR), [100, 66, 32, 65534, 65500]);
  assert.deepEqual(driveAngle(65500, 100, 4, SMOOTH), [65500, 65521, 32, 78, 100]);

  x.tweenReset(0, 1000, 8, LINEAR);
  x.tweenTick(); x.tweenTick();
  const tweenLast = x.tweenSample();
  x.tweenRetarget(2000, 8, LINEAR);
  assert.equal(x.tweenSample(), tweenLast, "linear retarget snapped back to the old origin");

  x.angleReset(65500, 100, 8, LINEAR);
  x.angleTick(); x.angleTick();
  const angleLast = x.angleSample();
  x.angleRetarget(32768, 8, LINEAR);
  assert.equal(x.angleSample(), angleLast, "angular retarget snapped back to the old origin");
  x.angleTick(); x.angleTick();
  const angleNext = x.angleSample();
  assert.notEqual(angleNext, angleLast, "angular retarget produced no motion");
  assert.ok(angleNext >= 0 && angleNext <= 65535, "angular sample escaped BAM16");
});

/* Minimal binary reader: resolve the type of every function import/export and
 * assert its signature is integer-only. WebAssembly.Module.exports() reports
 * only a kind, so a float boundary would otherwise go unnoticed. */
function readUleb(at) {
  let value = 0;
  let shift = 0;
  let byte;
  do {
    byte = bytes[at.i++];
    value |= (byte & 0x7f) << shift;
    shift += 7;
  } while (byte & 0x80);
  return value;
}
function readName(at) {
  const len = readUleb(at);
  const name = Buffer.from(bytes.subarray(at.i, at.i + len)).toString("utf8");
  at.i += len;
  return name;
}
function functionSignatures() {
  const at = { i: 8 };
  const types = [];
  const boundary = [];
  while (at.i < bytes.length) {
    const id = bytes[at.i++];
    const size = readUleb(at);
    const end = at.i + size;
    if (id === 1) {
      const count = readUleb(at);
      for (let i = 0; i < count; i++) {
        assert.equal(bytes[at.i++], 0x60, "unexpected function type form");
        const params = [];
        const nparams = readUleb(at);
        for (let p = 0; p < nparams; p++) params.push(bytes[at.i++]);
        const results = [];
        const nresults = readUleb(at);
        for (let r = 0; r < nresults; r++) results.push(bytes[at.i++]);
        types.push(`(${params.join(",")})->(${results.join(",")})`);
      }
    } else if (id === 2) {
      const count = readUleb(at);
      for (let i = 0; i < count; i++) {
        readName(at); readName(at);
        const kind = bytes[at.i++];
        assert.equal(kind, 0, "the probe imports something other than a function");
        boundary.push(types[readUleb(at)]);
      }
    } else if (id === 7) {
      const count = readUleb(at);
      for (let i = 0; i < count; i++) {
        readName(at);
        const kind = bytes[at.i++];
        const index = readUleb(at);
        if (kind === 0) boundary.push(types[index]);
      }
    }
    at.i = end;
  }
  return boundary;
}

/* The SHIPPED guest, not the tween probe: a presentation reads core|host once
 * and MOTION once, never a whole-state read followed by a second whole-state
 * read. Mask values and opcodes come from the pin's generated views. */
test("a present makes one core|host read and one motion-only read, with named refusals", async () => {
  const code = (name) => {
    const op = OPS.find((row) => row.name === name);
    assert.ok(op && op.opcode !== undefined, `the table has no ${name} opcode`);
    return op.opcode;
  };
  const core = await createCore(buildCore());
  const module = new WebAssembly.Module(fs.readFileSync(
    compileSketch(path.join(root, 'src', 'entry.ts'), 'motion-lanes')));
  const seen = [];
  const sketch = await instantiateSketch(module, core, null, {}, {
    lk_wasm_state_read_lane: (real) => (ptr, cap, mask) => {
      seen.push(mask | 0);
      return real(ptr, cap, mask);
    }
  });
  const x = sketch.exports;
  assert.equal(x.abi(), API.abi, 'the guest handshake is the table\'s 0x80053');
  const pair = STATE_LANE_CORE | STATE_LANE_HOST;

  core.exports.lk_wasm_tick();
  const total = appendStateHost(core);
  assert.ok(x.present(0) > 0, 'the first presentation drew');
  assert.deepEqual(seen, [pair, STATE_LANE_MOTION],
    'core|host is read once, then MOTION alone');
  assert.equal(sketch.crossings.byName.lk_wasm_state_read_lane, 2,
    'exactly two lane reads crossed the seam');
  assert.equal(sketch.crossings.byName.lk_wasm_state_read ?? 0, 0,
    'the old whole-state read is gone');
  assert.equal(x.state_len() + x.motion_len(), total,
    'the two buffers hold exactly the lanes the core emitted');
  assert.ok(x.motion_len() > 0, 'the motion-only read is not empty');
  assert.equal(new Uint8Array(x.memory.buffer, x.state_ptr() >>> 0, 1)[0],
    code('state_core'), 'the first read begins at the core lane');
  assert.equal(new Uint8Array(x.memory.buffer, x.motion_ptr() >>> 0, 1)[0],
    code('motion_state'), 'the second read contains ONLY the motion lane');

  /* Same shape on the next presentation; the 30 Hz ring still refuses an odd
   * tick and a repeated one, so a lane read cannot become a 60 Hz sampler. */
  seen.length = 0;
  core.exports.lk_wasm_tick();
  appendStateHost(core);
  assert.ok(x.present(2) > 0, 'the second presentation drew');
  assert.deepEqual(seen, [pair, STATE_LANE_MOTION]);
  assert.equal(sketch.crossings.byName.lk_wasm_state_read ?? 0, 0);
  assert.equal(x.present(3), -5, 'an odd tick is not a presentation');
  assert.equal(x.present(2), -5, 'a repeated tick is not a presentation');
  assert.equal(x.presented_ticks(), 2, 'two presentations were counted');

  /* Invalid masks refuse by name instead of copying a buffer no reader can
   * walk: zero, an unknown bit, a skipped host lane and every bit at once. */
  for (const bad of [0, 8, STATE_LANE_CORE, STATE_LANE_HOST,
                     STATE_LANE_CORE | STATE_LANE_MOTION,
                     STATE_LANE_HOST | STATE_LANE_MOTION,
                     pair | STATE_LANE_MOTION]) {
    assert.ok(sketch.host.lk_wasm_state_read_lane(
      x.motion_ptr(), x.motion_cap(), bad) < 0,
    `mask ${bad} must be refused`);
  }
});

test("the probe keeps the shipped import set and an integer-only boundary", () => {
  assert.deepEqual(sketch.imports, ["leafos.lk_wasm_motion_ease"],
                   "the probe must reuse the shipped motion-ease door only");
  assert.ok(sketch.imports.every((name) =>
    name.includes("lk_wasm_motion_ease")), "a new host import crossed the boundary");
  const signatures = functionSignatures();
  assert.ok(signatures.length > 0, "no function signatures were found");
  assert.ok(signatures.every((sig) => !/[fd](32|64)/.test(sig)),
            `a float value crossed the wasm boundary: ${signatures.join(" ")}`);
  const source = fs.readFileSync(path.join(root, "src", "motion.ts"), "utf8");
  assert.ok(!/\b(f32|f64)\b|Math\./.test(source), "src/motion.ts gained a float path");
  console.log(`MOTION ok=1 imports=${sketch.imports.length} ` +
              `crossings=${sketch.crossings.total} signatures=${new Set(signatures).size}`);
});
