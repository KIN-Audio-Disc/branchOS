/* leafos-as-world-author.test.mjs — the typed authoring store's byte proof.
 *
 * The C state lanes are still the input, so this gate proves the store's
 * TLV/CRC shape and that its typed view agrees with the pinned generated
 * parse. It compiles the src/authored_probes.ts façade as-is (no harness, no
 * hand-mirrored encoder): world_author.ts owns the store, its codec and the
 * ONE adoptLanes fill method; the façade only exposes its doors and probes.
 * Ids and the lane opcode come from
 * src/generated/state.generated.ts, field widths/order from the generated pinned RECORDS
 * table, and the CRC polynomial from leafos_wire.h. Nothing types an id or a
 * width here; the scratch cap is re-derived from RECORDS below.
 *
 * Gate: `node --test tests/leafos-as-world-author.test.mjs`. The absence row
 * proves the store owns its own defaults: a missing lane calls reset() inside
 * the ONE fill method, never naming fields in a second file.
 */
import test from "node:test";
import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import { compileSketch, decodeRecord, encodeRecord, RECORDS } from "../tools/sketch-host.mjs";
import { root } from "./harness.mjs";

const GENERATED = fs.readFileSync(path.join(root, "src", "generated", "state.generated.ts"), "utf8");
const constOf = (name) => {
  const m = new RegExp(`export const ${name}: (?:i32|u8) = (0x[0-9a-fA-F]+|\\d+);`)
    .exec(GENERATED);
  assert.ok(m, `src/generated/state.generated.ts has no ${name}`);
  return Number(m[1]);
};
const IDS = Object.fromEntries(RECORDS.state_core.map((f) => [
  f.name, constOf(`STATE_CORE_ID_${f.name.toUpperCase()}`)
]));
const AUTHORED_HOST_NAMES = [
  'media_status', 'media_release_id', 'media_track_no', 'queue_index',
  'queue_count', 'queue_repeat', 'queue_context', 'media_refusal'
];
const HOST_IDS = Object.fromEntries(RECORDS.state_host.map((f) => [
  f.name, constOf(`STATE_HOST_ID_${f.name.toUpperCase()}`)
]));
const STATE_CORE_OP = constOf("STATE_CORE_OP");
const STATE_HOST_OP = constOf("STATE_HOST_OP");
/* The CRC convention lives in the EMITTED AS codec (generated from ops.json +
 * contract.json by KIN-AGENTS/tools/contract-emitter/emit.mjs), not in the
 * hand-written store: this checker reads the same generated view the store
 * imports, so a CRC policy change has to be regenerated in both. */
const WIRE_HEADER = fs.readFileSync(path.join(root, "src", "generated", "contract.generated.ts"), "utf8");
assert.match(WIRE_HEADER, /kin-contract-emitter\/1/, "the codec must be a generated view");
const CRC_POLY = (() => {
  const m = /0xEDB88320/i.exec(WIRE_HEADER);
  assert.ok(m, "src/generated/contract.generated.ts must name the reflected CRC-32 polynomial");
  return Number(m[0]);
})();
assert.match(WIRE_HEADER, /init and final 0xFFFFFFFF/,
  "src/generated/contract.generated.ts must name the CRC init/final convention");
const CRC_BYTES = 4; /* CRC-32 is four bytes by definition, not a field width. */
const CRC_INIT_FINAL = 0xffffffff;

const FIELDS = RECORDS.state_core;
const FIXTURE = Object.freeze({
  screen: 3, playing: 1, selection: 319, media_pos: 0x0a0b0c0d, media_dur: 65000,
  seek: 21, scrub: 4, volume: 9, queue_index: 7, queue_count: 12,
  repeat: 1, pack_status: 2, pack_count: 5, cover_id: 277, reason: 6,
  nav_screen: 1, nav_zone: 2, nav_angle_bam16: 49152, nav_seq: 9, nav_radius: 70,
  nav_hit_sector: 3, nav_hit_target: 4, nav_hit_action: 5
});
assert.deepEqual(Object.keys(FIXTURE).sort(), FIELDS.map((f) => f.name).sort(),
  "the fixture must name every field of the pinned state_core record");

function crc32(bytes) {
  let c = CRC_INIT_FINAL;
  for (const b of bytes) {
    c ^= b;
    for (let bit = 0; bit < 8; bit++) c = (c >>> 1) ^ ((c & 1) ? CRC_POLY : 0);
  }
  return (c ^ CRC_INIT_FINAL) >>> 0;
}

let compiled;
async function author() {
  if (!compiled) {
    const wasm = compileSketch(path.join(root, "src", "authored_probes.ts"), "as-world-author");
    const module = new WebAssembly.Module(fs.readFileSync(wasm));
    assert.deepEqual(WebAssembly.Module.imports(module), [],
      "the authored store is pure AS: no door, no host import");
    compiled = (await WebAssembly.instantiate(module, {})).exports;
    for (const name of ["authoredEncode", "authoredWirePtr", "authoredLanePtr",
                        "authoredLaneCap", "authoredAdoptLanes", "authoredSet", "authoredGet"]) {
      assert.equal(typeof compiled[name], "function", `the guest exports ${name}`);
    }
  }
  return compiled;
}

function laneBytes() {
  const payload = encodeRecord("state_core", FIXTURE);
  const lane = new Uint8Array(2 + payload.length);
  lane[0] = STATE_CORE_OP & 0xff;
  lane[1] = payload.length;
  lane.set(payload, 2);
  return lane;
}

function loadFixture(x) {
  const lane = laneBytes();
  assert.ok(lane.length <= (x.authoredLaneCap() | 0), "the fixed lane buffer holds the fixture");
  new Uint8Array(x.memory.buffer).set(lane, x.authoredLanePtr() >>> 0);
  assert.equal(x.authoredAdoptLanes(lane.length, 0) | 0, 1,
    "the store's single fill method adopted the core record");
  return lane;
}

function wireBytes(x) {
  const n = x.authoredEncode() | 0;
  assert.ok(n > 0, `authoredEncode returned ${n}`);
  return new Uint8Array(x.memory.buffer, x.authoredWirePtr() >>> 0, n).slice();
}

/* The C-lane parse's view, derived with the PINNED reader from the same lane
 * bytes — not retyped from the fixture object. */
function expectedFromLane(lane) {
  const decoded = decodeRecord("state_core", lane.subarray(2));
  assert.equal(decoded.unknown.length, 0, "the fixture has no unknown id");
  assert.equal(decoded.end, lane.length - 2, "the fixture fills exactly its lane");
  return Object.fromEntries(FIELDS.map((f) => {
    const bytes = decoded.fields[f.name];
    assert.ok(bytes, `the pinned reader found ${f.name}`);
    const dv = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
    let value;
    switch (f.type) {
      case "u8": value = dv.getUint8(0); break;
      case "i16": value = dv.getInt16(0, true); break;
      case "u16": value = dv.getUint16(0, true); break;
      case "u32": value = dv.getUint32(0, true); break;
      case "i32": value = dv.getInt32(0, true); break;
      default: assert.fail(`${f.name} has unhandled type ${f.type}`);
    }
    return [f.name, value];
  }));
}

test("changing one authored field changes only its value bytes and the CRC", async () => {
  const x = await author();
  loadFixture(x);
  const before = wireBytes(x);
  const target = "selection";
  const index = FIELDS.findIndex((f) => f.name === target);
  const field = FIELDS[index];
  const valueAt = FIELDS.slice(0, index).reduce((n, f) => n + 2 + f.width, 0) + 2;
  const next = 4242;

  x.authoredSet(IDS[target], next);
  const after = wireBytes(x);
  assert.equal(x.authoredGet(IDS[target]) | 0, next, "the authored field took the new value");
  assert.equal(after.length, before.length, "the record keeps its pinned size");

  const crcAt = after.length - CRC_BYTES;
  const allowed = new Set();
  for (let i = valueAt; i < valueAt + field.width; i++) allowed.add(i);
  for (let i = crcAt; i < crcAt + CRC_BYTES; i++) allowed.add(i);
  const diffs = [];
  for (let i = 0; i < before.length; i++) if (before[i] !== after[i]) diffs.push(i);
  assert.ok(diffs.length > 0, "the encoded record changed");
  for (const i of diffs) assert.ok(allowed.has(i), `byte ${i} changed outside ${target}/CRC`);
  assert.ok(diffs.some((i) => i >= valueAt && i < valueAt + field.width),
    "the field's own value bytes changed");
  assert.ok(diffs.some((i) => i >= crcAt), "the CRC changed with the field");

  for (const bytes of [before, after]) {
    const dv = new DataView(bytes.buffer, bytes.byteOffset + bytes.length - CRC_BYTES, CRC_BYTES);
    assert.equal(dv.getUint32(0, true), crc32(bytes.subarray(0, bytes.length - CRC_BYTES)),
      "the trailing CRC covers exactly the record bytes");
  }
  console.log(`AUTHOR_FIELD_DIFF field=${target} width=${field.width} ` +
              `value_at=${valueAt} changed=${diffs.length} crc_at=${crcAt}`);
});

test("encoding into the fixed buffer does not grow linear memory", async () => {
  const x = await author();
  loadFixture(x);
  const buffer = x.memory.buffer;
  const bytes = buffer.byteLength;
  const n = x.authoredEncode() | 0;
  for (let i = 0; i < 64; i++) {
    x.authoredSet(IDS.volume, i & 0xff);
    assert.equal(x.authoredEncode() | 0, n, `encode ${i} reused the buffer`);
  }
  assert.equal(x.memory.buffer, buffer, "no encode replaced the linear memory buffer");
  assert.equal(x.memory.buffer.byteLength, bytes, "no encode grew linear memory");
  console.log(`AUTHOR_NO_GROW encodes=64 bytes=${n} memory=${bytes}`);
});

test("the store's one fill method reads the same typed view as the pinned C-lane parse", async () => {
  const x = await author();
  const lane = loadFixture(x);
  const expected = expectedFromLane(lane);
  for (const f of FIELDS) {
    assert.equal(x.authoredGet(IDS[f.name]) | 0, expected[f.name] | 0,
      `${f.name} differs from the generated C-lane parse`);
  }
  /* The six fields World's getters read are a subset of this typed view. */
  for (const name of ["screen", "playing", "selection", "media_pos", "media_dur", "pack_count"]) {
    assert.equal(x.authoredGet(IDS[name]) | 0, expected[name] | 0,
      `${name} differs from the field World reads today`);
  }
  console.log(`AUTHOR_PARITY fields=${FIELDS.length} world_fields=6 lane_bytes=${lane.length}`);
});

test("host-lane facts live in the SAME typed store", async () => {
  const x = await author();
  /* The generated host reader walks the lane AFTER the core lane, so the
   * fixture must carry the same core|host shape the host actually copies. */
  const core = laneBytes();
  const host = encodeRecord("state_host", {
    fg: 0xffffffff, bg: 0xff112233, accent: 0xff445566,
    layers: 0x01010101, label: "hi", cover: 7,
    media_status: 2, media_release_id: 42, media_track_no: 7,
    queue_index: 1, queue_count: 3, queue_repeat: 2,
    queue_context: 4, media_refusal: 5,
  });
  const wrappedHost = new Uint8Array(2 + host.length);
  wrappedHost[0] = STATE_HOST_OP & 0xff;
  wrappedHost[1] = host.length;
  wrappedHost.set(host, 2);
  const lane = new Uint8Array(core.length + wrappedHost.length);
  lane.set(core);
  lane.set(wrappedHost, core.length);
  assert.ok(lane.length <= (x.authoredLaneCap() | 0), "the host lane fits the scratch");
  new Uint8Array(x.memory.buffer).set(lane, x.authoredLanePtr() >>> 0);
  assert.equal(x.authoredAdoptLanes(lane.length, 0) | 0, 1, "the host lane was adopted");
  assert.equal(x.authoredHostCover() | 0, 7, "the shell's cover handle is in the store");
  assert.equal(x.authoredHostLayers() | 0, 0x01010101 | 0, "the layer word is in the store");
  assert.equal(x.authoredHostBg() | 0, 0xff112233 | 0, "the ink word is in the store");
  assert.equal(x.authoredGet(HOST_IDS.media_status) | 0, 2,
    "the leafOS-authored status is adopted from the host lane");
  assert.equal(x.authoredGet(HOST_IDS.media_release_id) | 0, 42,
    "the leafOS-authored release pair is adopted from the host lane");
  assert.equal(x.authoredGet(HOST_IDS.media_track_no) | 0, 7);
  assert.equal(x.authoredGet(HOST_IDS.queue_index) | 0, 1);
  assert.equal(x.authoredGet(HOST_IDS.queue_count) | 0, 3);
  assert.equal(x.authoredGet(HOST_IDS.queue_repeat) | 0, 2);
  assert.equal(x.authoredGet(HOST_IDS.queue_context) | 0, 4);
  assert.equal(x.authoredGet(HOST_IDS.media_refusal) | 0, 5);
});

test("the authored record encodes the leafOS state_host fields and never host facts", async () => {
  const x = await author();
  loadFixture(x);
  // Absent host fields take their documented defaults.
  assert.equal(x.authoredGet(HOST_IDS.media_status) | 0, 0);
  assert.equal(x.authoredGet(HOST_IDS.queue_index) | 0, 0xffff);
  assert.equal(x.authoredGet(HOST_IDS.queue_count) | 0, 0);
  const values = {
    media_status: 4, media_release_id: 0x0a0b0c0d, media_track_no: 7,
    queue_index: 2, queue_count: 5, queue_repeat: 1, queue_context: 3,
    media_refusal: 6
  };
  for (const name of AUTHORED_HOST_NAMES) x.authoredSet(HOST_IDS[name], values[name]);
  for (const name of AUTHORED_HOST_NAMES)
    assert.equal(x.authoredGet(HOST_IDS[name]) | 0, values[name], `${name} round-trips`);
  // Host-fact ids are read-only in leafOS: setting them is ignored and they
  // never enter the encoded record.
  const before = wireBytes(x);
  for (const name of ['media_pos_ms', 'media_dur_ms', 'media_audio_asset',
    'media_codec', 'media_bits', 'media_channels', 'media_rate']) {
    x.authoredSet(HOST_IDS[name], 12345);
    assert.equal(x.authoredGet(HOST_IDS[name]) | 0, 0x7fffffff,
      `${name} is read-only in the leafOS store`);
  }
  const after = wireBytes(x);
  assert.deepEqual([...after], [...before], 'host-fact ids never change the authored record');
  const coreBytes = FIELDS.reduce((n, f) => n + 2 + f.width, 0);
  const hostFields = RECORDS.state_host.filter((f) => AUTHORED_HOST_NAMES.includes(f.name));
  const hostBytes = hostFields.reduce((n, f) => n + 2 + f.width, 0);
  assert.equal(after.length, coreBytes + hostBytes + CRC_BYTES);
  const decodedHost = decodeRecord("state_host", Uint8Array.from(
    after.subarray(coreBytes, coreBytes + hostBytes)));
  assert.equal(decodedHost.unknown.length, 0, 'only generated state_host ids are encoded');
  assert.equal(decodedHost.end, hostBytes, 'the authored host half fills exactly its span');
  const read = (name, bytes) => {
    const dv = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
    return bytes.byteLength === 1 ? dv.getUint8(0)
      : bytes.byteLength === 2 ? dv.getUint16(0, true) : dv.getUint32(0, true);
  };
  for (const name of AUTHORED_HOST_NAMES) {
    assert.ok(decodedHost.fields[name], `the record carries ${name}`);
    assert.equal(read(name, decodedHost.fields[name]), values[name],
      `${name} encodes the authored value`);
  }
  for (const name of ['media_pos_ms', 'media_dur_ms', 'media_audio_asset',
    'media_codec', 'media_bits', 'media_channels', 'media_rate']) {
    assert.equal(decodedHost.fields[name], undefined,
      `host-fact ${name} must not be encoded by leafOS`);
  }
  // reset() restores the documented defaults, including the queue none cursor.
  assert.equal(x.authoredAdoptLanes(0, 0) | 0, 0);
  assert.equal(x.authoredGet(HOST_IDS.media_status) | 0, 0);
  assert.equal(x.authoredGet(HOST_IDS.queue_index) | 0, 0xffff);
  assert.equal(x.authoredGet(HOST_IDS.media_release_id) | 0, 0);
});

test("an absent core lane restores defaults instead of keeping last tick's facts", async () => {
  const x = await author();
  loadFixture(x);
  assert.equal(x.authoredGet(IDS.selection) | 0, FIXTURE.selection,
    "the fixture was adopted into the store");
  assert.equal(x.authoredAdoptLanes(0, 0) | 0, 0,
    "an absent core lane is a named refusal, not a zero record");
  assert.equal(x.authoredGet(IDS.screen) | 0, 0, "screen takes its default");
  assert.equal(x.authoredGet(IDS.selection) | 0, 0, "selection takes its default");
  assert.equal(x.authoredGet(IDS.media_dur) | 0, -1,
    "unknown duration takes -1, never 0");
  assert.equal(x.authoredHostCover() | 0, 0,
    "no stale host handle survives an absent record");
  console.log("AUTHOR_ABSENT defaults restored, no stale fact survived");
});

test("the record scratch cap is re-derived from the pinned field widths", async () => {
  const x = await author();
  loadFixture(x);
  /* The authored record carries the 23 state_core fields AND the eight
   * leafOS-authored state_host fields (ids 70,71,72,75,76,77,78,79), then the
   * CRC. Host-fact ids are read-only and are not encoded. */
  const AUTHORED_HOST = [
    'media_status', 'media_release_id', 'media_track_no', 'queue_index',
    'queue_count', 'queue_repeat', 'queue_context', 'media_refusal'
  ];
  const hostFields = RECORDS.state_host.filter((f) => AUTHORED_HOST.includes(f.name));
  assert.deepEqual(hostFields.map((f) => f.name).sort(), [...AUTHORED_HOST].sort(),
    "the pinned table declares every leafOS-authored state_host field");
  const derived = FIELDS.reduce((n, f) => n + 2 + f.width, 0) +
    hostFields.reduce((n, f) => n + 2 + f.width, 0) + CRC_BYTES;
  assert.equal(x.authoredEncode() | 0, derived,
    "the authored scratch cap must cover every pinned field plus its CRC");
  console.log(`AUTHOR_CAP derived=${derived} fields=${FIELDS.length + hostFields.length}`);
});
