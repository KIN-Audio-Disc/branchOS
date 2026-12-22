/* leafos-imu-world.test.mjs — the AS-only IMU projection, read not invented.
 *
 * There is NO IMU sensor, NO state_core IMU record and NO new wire field in
 * this change. `imuAzimuthBam16` is the core's already-wired generated
 * `nav_angle_bam16` (BAM16); `imuRadiusQ16` is its already-wired generated
 * `motion_value_q16` (Q16). src/world_author.ts reads both through the
 * GENERATED accessors in the store's ONE adoptLanes fill method; src/world.ts
 * only hands it the lane bytes. The test compares the store against the core's
 * OWN emitted lanes and checks that an absent lane resets both fields — it
 * never supplies a value the core did not emit, and never types an id.
 *
 * Gate: node --test tests/leafos-imu-world.test.mjs
 */
import test from "node:test";
import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import {
  compileSketch, buildCore, createCore, instantiateSketch,
  assertShippedImportSet, assertCoreFreestanding, appendStateHost,
  decodeRecord, OPS, RECORDS
} from "../tools/sketch-host.mjs";
import { root } from "./harness.mjs";

const AUTHOR = fs.readFileSync(path.join(root, "src", "world_author.ts"), "utf8");
const WORLD = fs.readFileSync(path.join(root, "src", "world.ts"), "utf8");
const GENERATED = fs.readFileSync(
  path.join(root, "src", "generated", "state.generated.ts"), "utf8");
const MOTION_OP = OPS.find((op) => op.name === "motion_state")?.opcode;
assert.ok(MOTION_OP !== undefined, "the pinned table has no motion_state opcode");

function grid(name) {
  const text = fs.readFileSync(path.join(root, "src", "generated", "nav.generated.ts"), "utf8");
  const m = new RegExp(`export const ${name}(?:: [^=]+)? = \\[([\\s\\S]*?)\\n\\];`).exec(text);
  assert.ok(m, `the generated nav view has no ${name}`);
  return m[1].split("\n").map((line) => line.trim()).filter(Boolean)
    .map((line) => JSON.parse(line.replace(/,$/, "")));
}
const GIFT_SECTOR = grid("RING_IDS")[0].indexOf("gift");
const GIFT_ANGLE = grid("RING_ANGLES")[0][GIFT_SECTOR];
const EVENT_ANGLE = GIFT_ANGLE > 32767 ? GIFT_ANGLE - 65536 : GIFT_ANGLE;
/* A non-zero motion target makes the Q16 projection observable: a zero would
 * be indistinguishable from an absent field. */
const MOTION_TARGET = 123456;

function signed(fields, name) {
  const b = fields[name];
  assert.ok(b, `the core lane has no ${name}`);
  return new DataView(b.buffer, b.byteOffset, b.byteLength).getInt32(0, true);
}
/* A motion lane carries one record per active slot plus a pseudo-slot. The
 * generated accessor takes the FIRST matching id; so must the expectation. */
function firstMotionI32(payload, name) {
  const field = RECORDS.motion_state.find((f) => f.name === name);
  assert.ok(field, `the pinned motion record has no ${name}`);
  let at = 0;
  while (at + 2 <= payload.length) {
    const width = payload[at + 1];
    assert.ok(at + 2 + width <= payload.length, "motion TLV overruns its lane");
    if (payload[at] === field.id)
      return new DataView(payload.buffer, payload.byteOffset + at + 2, width).getInt32(0, true);
    at += 2 + width;
  }
  assert.fail(`the motion lane has no ${name}`);
}
function unsigned(fields, name) {
  const b = fields[name];
  assert.ok(b, `the core lane has no ${name}`);
  return new DataView(b.buffer, b.byteOffset, b.byteLength).getUint16(0, true);
}

/* Both projections are read from the core's own emitted lanes, decoded with
 * the pin's record reader — not from the fixture argument and not from a
 * hand-mirrored table. */
function emitted(core) {
  const ptr = core.exports.lk_wasm_state_ptr() >>> 0;
  const total = core.exports.lk_wasm_state_len() | 0;
  assert.ok(ptr > 0 && total > 2, "the core has a state channel");
  const bytes = new Uint8Array(core.exports.memory.buffer, ptr, total);
  const coreLen = core.exports.lk_wasm_state_core_len() | 0;
  const coreFields = decodeRecord("state_core", bytes.subarray(2, 2 + bytes[1])).fields;
  const motionAt = coreLen + 2 + bytes[coreLen + 1];
  assert.equal(bytes[motionAt], MOTION_OP, "the motion lane follows core|host");
  const motion = bytes.subarray(motionAt + 2, motionAt + 2 + bytes[motionAt + 1]);
  return {
    coreFields,
    radius: firstMotionI32(motion, "motion_value_q16"),
  };
}

let guestModule;
const shipped = () => (guestModule ??= new WebAssembly.Module(fs.readFileSync(
  compileSketch(path.join(root, "src", "entry.ts"), "imu-world"))));
let corePath;
const coreWasm = () => (corePath ??= buildCore());

test("the projection uses generated accessors, not a sensor or a new id", () => {
  assert.match(AUTHOR, /st\.stateCoreNavAngleBam16\(/,
    "the azimuth projection must read the generated core accessor in the store");
  assert.match(AUTHOR, /st\.motionStateMotionValueQ16\(/,
    "the radius projection must read the generated motion accessor in the store");
  assert.doesNotMatch(WORLD, /imu(?:AzimuthBam16|RadiusQ16)\s*=/,
    "the World view hands over bytes; only the store fills a fact");
  assert.doesNotMatch(GENERATED, /STATE_CORE_ID_(IMU|GIFT)|MOTION_STATE_ID_(IMU|GIFT)/,
    "no IMU/gift id was invented in the generated state table");
  for (const field of RECORDS.state_core) {
    assert.doesNotMatch(field.name, /imu|gift/i,
      "there is no new IMU wire field in the pinned record");
  }
  /* The store names the fields; the codec still writes only generated ids. */
  assert.match(AUTHOR, /imuAzimuthBam16: u16/);
  assert.match(AUTHOR, /imuRadiusQ16: i32/);
  assert.doesNotMatch(AUTHOR, /put\w+\([^)]*STATE_CORE_ID_IMU/,
    "an AS-only field must not be encoded with a fabricated id");
});

test("the store equals the core's generated nav/motion facts", async () => {
  const module = shipped();
  assertShippedImportSet(module);
  const core = await createCore(coreWasm());
  assertCoreFreestanding(core.module);
  const sketch = await instantiateSketch(module, core);
  const x = sketch.exports;
  assert.equal(typeof x.authoredImuAzimuthBam16, "function", "azimuth probe exists");
  assert.equal(typeof x.authoredImuRadiusQ16, "function", "radius probe exists");

  assert.equal(core.exports.lk_wasm_motion_to(0, MOTION_TARGET, 10, 0), 0,
    "the core accepted a motion target through its existing verb");
  core.exports.lk_wasm_event(2, EVENT_ANGLE, 130, 0);
  core.exports.lk_wasm_tick();
  appendStateHost(core, { label: "KIN" });
  assert.ok(x.present(0) > 0, "the projected tick presented");

  const { coreFields, radius: expectedRadius } = emitted(core);
  const expectedAzimuth = unsigned(coreFields, "nav_angle_bam16");
  assert.equal(expectedAzimuth, GIFT_ANGLE, "the core emitted the generated ring angle");
  assert.notEqual(expectedRadius, 0, "the motion value is a real, non-zero Q16 fact");
  assert.equal(x.authoredImuAzimuthBam16(), expectedAzimuth,
    "imuAzimuthBam16 is the core's generated nav_angle_bam16");
  assert.equal(x.authoredImuRadiusQ16(), expectedRadius,
    "imuRadiusQ16 is the core's generated motion_value_q16");
  console.log(`IMU_PROJECT azimuth_bam16=${expectedAzimuth} radius_q16=${expectedRadius} ` +
              `source=generated-nav+motion wire_added=0`);
});

test("an absent lane resets both projections instead of keeping a stale value", async () => {
  const module = shipped();
  const core = await createCore(coreWasm());
  let absent = false;
  const exports = {
    ...core.exports,
    lk_wasm_state_ptr: () => absent ? 0 : core.exports.lk_wasm_state_ptr(),
    lk_wasm_state_len: () => absent ? 0 : core.exports.lk_wasm_state_len(),
  };
  const sketch = await instantiateSketch(module, { ...core, exports });
  const x = sketch.exports;
  core.exports.lk_wasm_motion_to(0, MOTION_TARGET, 10, 0);
  core.exports.lk_wasm_event(2, EVENT_ANGLE, 130, 0);
  core.exports.lk_wasm_tick();
  appendStateHost(core, { label: "KIN" });
  assert.ok(x.present(0) > 0, "the first presentation carried both facts");
  assert.notEqual(x.authoredImuAzimuthBam16(), 0, "an azimuth was present");
  assert.notEqual(x.authoredImuRadiusQ16(), 0, "a radius was present");

  /* The core still emits a record; only the lane COPY is named absent. Both
   * projections must take the documented zero default, not last tick's fact. */
  core.exports.lk_wasm_tick();
  absent = true;
  assert.ok(x.present(2) > 0, "an absent lane still presents");
  assert.equal(x.state_present(), 0, "absence is a named answer");
  assert.equal(x.authoredImuAzimuthBam16(), 0, "the azimuth was reset");
  assert.equal(x.authoredImuRadiusQ16(), 0, "the radius was reset");
  console.log("IMU_ABSENT azimuth_bam16=0 radius_q16=0 defaults restored");
});
