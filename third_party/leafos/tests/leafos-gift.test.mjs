/* leafos-gift.test.mjs — one page-owned @gift tap, proved in the ONE AS store.
 *
 * ADR 0001 §"the AS guest authors the fact store": HOME declares the seventh
 * sector, the generated nav view names its @gift action id, and the AS page
 * handler writes the fact. There is NO C producer, NO new ABI door and NO new
 * wire field for a gift: giftSeq/giftAction/giftTap are AS-only fields with no
 * generated id, so the published worldAuthored record keeps exactly the pinned
 * TLV+CRC shape.
 *
 * The OLD gate drove a C core built from this tree, so a C producer's action
 * table was the authority for the hit and the pin could not reproduce the
 * proof. This gate instead writes the hit's state_core lane FROM THE GENERATED
 * RECORD (ids and widths from the pin, the action id/sector from
 * src/generated/nav.generated.ts), runs it through the SHIPPED guest's router
 * on the published wasm's stable doors, and reads the facts through the same
 * module's read-only probes. The tap gesture still comes from the core's own
 * nav_event door — it is the one fact the published wasm does emit.
 *
 * Gate: node --test tests/leafos-gift.test.mjs
 */
import test from "node:test";
import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import {
  compileSketch, createCore, instantiateSketch, withStateLanes,
  assertShippedImportSet, assertCoreFreestanding,
  decodeRecord, RECORDS
} from "../tools/sketch-host.mjs";
import { root } from "./harness.mjs";

/* Angles, action ids, sector indices and the @action link code are READ from
 * the generated nav view. A literal here would let the test drift away from
 * the page declaration. */
const NAV = fs.readFileSync(path.join(root, "src", "generated", "nav.generated.ts"), "utf8");
function grid(name) {
  const m = new RegExp(`export const ${name}(?:: [^=]+)? = \\[([\\s\\S]*?)\\n\\];`).exec(NAV);
  assert.ok(m, `the generated nav view has no ${name}`);
  return m[1].split("\n").map((line) => line.trim()).filter(Boolean)
    .map((line) => JSON.parse(line.replace(/,$/, "")));
}
function navConst(name) {
  const m = new RegExp(`export const ${name}: i32 = (\\d+);`).exec(NAV);
  assert.ok(m, `the generated nav view has no ${name}`);
  return Number(m[1]);
}
const ACTIONS = grid("ACTION_NAMES");
const IDS = grid("RING_IDS")[0];
const ANGLES = grid("RING_ANGLES")[0];
const GIFT_ACTION = ACTIONS.indexOf("gift");
const GIFT_SECTOR = IDS.indexOf("gift");
const LINK_ACTION = navConst('LK_NAV_LINK_ACTION');
assert.ok(GIFT_ACTION > 0 && GIFT_SECTOR > 0, "HOME declares the @gift action and sector");
/* The event's `a` is an int16 clock: (int16_t)(uint16_t)BAM16, as in the
 * nav parity log. The full angle stays a fact of the generated table. */
const GIFT_EVENT_ANGLE = ANGLES[GIFT_SECTOR] > 32767
  ? ANGLES[GIFT_SECTOR] - 65536 : ANGLES[GIFT_SECTOR];

const CRC_POLY = (() => {
  const text = fs.readFileSync(path.join(root, "include", "leafos", "leafos_wire.h"), "utf8");
  const m = /0xEDB88320/i.exec(text);
  assert.ok(m, "leafos_wire.h must name the reflected CRC-32 polynomial");
  return Number(m[0]);
})();
function crc32(bytes) {
  let c = 0xffffffff;
  for (const b of bytes) {
    c ^= b;
    for (let bit = 0; bit < 8; bit++) c = (c >>> 1) ^ ((c & 1) ? CRC_POLY : 0);
  }
  return (c ^ 0xffffffff) >>> 0;
}
function fieldInt(fields, name) {
  const b = fields[name];
  assert.ok(b, `the authored record has no ${name}`);
  const dv = new DataView(b.buffer, b.byteOffset, b.byteLength);
  if (b.byteLength === 1) return dv.getUint8(0);
  if (b.byteLength === 2) return dv.getUint16(0, true);
  if (b.byteLength === 4) return dv.getUint32(0, true);
  assert.fail(`${name} has an unexpected width ${b.byteLength}`);
}

/* The hit the AS router consumes, authored from the generated view. The seq
 * is the gate's own monotonic clock: one tap per present, never a wheel reuse. */
function hit(seq) {
  return {
    screen: 0,
    nav_screen: 0,
    nav_radius: 130,
    nav_hit_sector: GIFT_SECTOR,
    nav_hit_target: LINK_ACTION,
    nav_hit_action: GIFT_ACTION,
    nav_seq: seq,
    nav_angle_bam16: ANGLES[GIFT_SECTOR],
  };
}
/* Drive the published core's tap gesture only: the action id it emits is the
 * pin's older table, which is exactly why the HIT fields are authored here. */
function tap(core) {
  core.exports.lk_wasm_event(2, GIFT_EVENT_ANGLE, 130, 0);
  core.exports.lk_wasm_tick();
  assert.equal(core.exports.lk_wasm_nav_event(1), 1, 'the core emitted the tap gesture');
  assert.equal(core.exports.lk_wasm_nav_event(7), 0, 'the core emitted no wheel steps');
}

let guestModule;
const shipped = () => (guestModule ??= new WebAssembly.Module(fs.readFileSync(
  compileSketch(path.join(root, "src", "entry.ts"), "gift"))));
let corePromise;
const coreOnce = () => (corePromise ??= createCore());

test("one gift tap is recorded in the authored store, not on the wire", async () => {
  const module = shipped();
  assertShippedImportSet(module);
  const core = await coreOnce();
  assertCoreFreestanding(core.module);
  tap(core);
  const withLanes = withStateLanes(core, {
    coreFields: hit(1),
    hostFields: { label: 'KIN' },
  });
  const sketch = await instantiateSketch(module, withLanes);
  const x = sketch.exports;
  for (const name of ["authoredGiftSeq", "authoredGiftAction", "authoredGiftTap"]) {
    assert.equal(typeof x[name], "function", `the shipped module exports ${name}`);
  }
  assert.equal(x.authoredGiftSeq(), 0, "a fresh store has no gift fact");

  /* ONE generated @gift hit. The router hands the generated action id to
   * HOME's handler, which is the only writer of the AS-only gift fields. */
  assert.ok(x.present(0) > 0, "the gift tick presented");

  assert.equal(x.authoredGiftSeq(), 1, "one tap advanced the monotonic sequence once");
  assert.equal(x.authoredGiftAction(), GIFT_ACTION,
    "giftAction is the generated @gift action id, not an invented number");
  assert.equal(x.authoredGiftTap(), GIFT_SECTOR,
    "giftTap names the generated sector index of the tap");
  assert.equal(sketch.crossings.byName.lk_wasm_world_authored, 1,
    "the one existing authored door published once; no new door was added");
  const coreFields = decodeRecord("state_core", new Uint8Array(
    withLanes.exports.memory.buffer,
    (withLanes.exports.lk_wasm_state_ptr() >>> 0) + 2,
    withLanes.exports.lk_wasm_state_core_len() - 2).slice()).fields;
  assert.equal(fieldInt(coreFields, "nav_hit_action"), GIFT_ACTION,
    "the store's action id is the generated @gift id the lane declared");

  /* The published bytes are the PINNED record: the 23 state_core fields plus
   * the eight leafOS-authored state_host fields (ids 70..79, never a gift/imu
   * id), and the CRC covers exactly those record bytes. */
  const published = sketch.host.lk_wasm_world_authored.published;
  const AUTHORED_HOST = [
    'media_status', 'media_release_id', 'media_track_no', 'queue_index',
    'queue_count', 'queue_repeat', 'queue_context', 'media_refusal'
  ];
  const hostFields = RECORDS.state_host.filter((f) => AUTHORED_HOST.includes(f.name));
  const coreBytes = RECORDS.state_core.reduce((n, f) => n + 2 + f.width, 0);
  const hostBytes = hostFields.reduce((n, f) => n + 2 + f.width, 0);
  const derived = coreBytes + hostBytes + 4;
  assert.equal(published.len, derived, "no AS-only field entered the pinned record");
  const decoded = decodeRecord("state_core", published.bytes.subarray(0, coreBytes));
  assert.equal(decoded.unknown.length, 0, "no invented id in the authored record");
  assert.equal(Object.keys(decoded.fields).length, RECORDS.state_core.length,
    "the authored record carries the pinned state_core fields");
  const decodedHost = decodeRecord("state_host",
    published.bytes.subarray(coreBytes, coreBytes + hostBytes));
  assert.equal(decodedHost.unknown.length, 0, "the authored host half names only pinned ids");
  assert.equal(Object.keys(decodedHost.fields).length, hostFields.length,
    "the authored host half carries the leafOS-authored fields");
  const crc = new DataView(published.bytes.buffer, published.bytes.byteOffset,
    published.bytes.byteLength).getUint32(published.len - 4, true);
  assert.equal(crc, crc32(published.bytes.subarray(0, published.len - 4)),
    "the trailing CRC covers the record, not an AS-only extension");
  for (const field of RECORDS.state_core) {
    assert.doesNotMatch(field.name, /gift|imu/i,
      "the pinned wire table declares no gift/imu field in this change");
  }
  const generated = fs.readFileSync(path.join(root, "src", "generated", "state.generated.ts"), "utf8");
  assert.doesNotMatch(generated, /STATE_CORE_ID_(GIFT|IMU)/,
    "no generated state_core id was invented for an AS-only fact");
  console.log(`GIFT_TAP seq=1 action=${GIFT_ACTION} sector=${GIFT_SECTOR} ` +
              `published=${published.len}B fields=${RECORDS.state_core.length}`);
});

test("the sequence is monotonic and an absent lane resets every gift field", async () => {
  const module = shipped();
  const core = await coreOnce();
  /* ONE guest instance must see two present lanes and then a NAMED absent
   * one. The door reads a mutable pair of exports, so the second wrapper is
   * swapped in after the taps — no second core and no hand-mirrored store. */
  let lanes = withStateLanes(core, { coreFields: hit(1), hostFields: { label: 'KIN' } });
  const exportsProxy = {
    ...core.exports,
    lk_wasm_state_ptr: () => lanes.exports.lk_wasm_state_ptr(),
    lk_wasm_state_len: () => lanes.exports.lk_wasm_state_len(),
    lk_wasm_state_core_len: () => lanes.exports.lk_wasm_state_core_len(),
  };
  const sketch = await instantiateSketch(module, { ...core, exports: exportsProxy });
  const x = sketch.exports;

  tap(core);
  assert.ok(x.present(0) > 0, "tap tick 0 presented");
  assert.equal(x.authoredGiftSeq(), 1, "the first tap incremented once");
  tap(core);
  lanes = withStateLanes(core, { coreFields: hit(2), hostFields: { label: 'KIN' } });
  assert.ok(x.present(2) > 0, "tap tick 2 presented");
  assert.equal(x.authoredGiftSeq(), 2, "the second tap incremented, never wrapped");
  assert.equal(x.authoredGiftAction(), GIFT_ACTION, "the action id is stable across taps");
  assert.equal(x.authoredGiftTap(), GIFT_SECTOR, "the sector is stable across taps");

  /* The lane is NAMED absent to the guest. A last tick's gift must not
   * survive: reset() is the one default home. */
  lanes = withStateLanes(core, { absent: true });
  assert.ok(x.present(4) > 0, "an absent lane still presents");
  assert.equal(x.state_present(), 0, "absence is a named answer");
  assert.equal(x.authoredGiftSeq(), 0, "the sequence was reset, not left stale");
  assert.equal(x.authoredGiftAction(), 0, "the action was reset");
  assert.equal(x.authoredGiftTap(), 0, "the sector was reset");
  console.log("GIFT_ABSENT seq=0 action=0 tap=0 defaults restored");
});
