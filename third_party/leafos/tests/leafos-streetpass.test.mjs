/* leafos-streetpass.test.mjs — Phase 1 on-device Avatar + Charts UI proof.
 *
 * No pin, wire, ops.json, import or generated-view change: the avatar and
 * chart models are AS-only derived views over confirmed state_host facts, the
 * host label BYTES (world.bytes/labelAt/labelLen) and a bounded receiver-side
 * encounter summary. The installed controller has no PaWr, so a @gift tap
 * emits an encounter INTENT and the named PAWR_TRANSPORT_UNSUPPORTED refusal,
 * never an RF or reception claim.
 */
import test from "node:test";
import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import {
  compileSketch, createCore, instantiateSketch, withStateLanes,
  assertShippedImportSet, assertCoreFreestanding, appendStateHost,
  encodeRecord, decodeRecord, RECORDS, STATE_CORE_OP, STATE_HOST_OP, frameBytes, rgba
} from "../tools/sketch-host.mjs";
import { OPS, fixedPayloadSize } from "../third_party/kin-engines/kdp/ops/generated/ops_host.mjs";
import { root } from "./harness.mjs";

const opsDoc = JSON.parse(fs.readFileSync(
  path.join(root, "third_party", "kin-engines", "kdp", "ops", "ops.json"), "utf8"));
const byCode = (code) => OPS.find((op) => op.opcode === code);
const width = (type) => Math.max(0, fixedPayloadSize({ wire: [`${type} _`] }));
const payloadLen = (op) => fixedPayloadSize({
  ...op, wire: (op.wire ?? []).filter((f) => fixedPayloadSize({ wire: [f] }) >= 0),
});
const fieldOff = (name, field) => {
  let at = 0;
  for (const entry of byCode(OPS.find((o) => o.name === name).opcode).wire ?? []) {
    const [type, key] = entry.split(" ");
    if (key === field) return at;
    at += width(type);
  }
  assert.fail(`${name}.${field}: no field in the pinned table`);
};
function frameTexts(stream) {
  const texts = [];
  let at = 0;
  while (at + 2 <= stream.length) {
    const n = stream[at] | (stream[at + 1] << 8);
    at += 2;
    const end = at + n;
    let p = at + opsDoc.wire.header_bytes;
    while (p < end) {
      const op = byCode(stream[p++]);
      assert.ok(op, "an unknown opcode appeared in the frame");
      const start = p;
      p += payloadLen(op);
      if (op.name === "text") {
        const nBytes = stream[start + fieldOff("text", "n")];
        texts.push(Buffer.from(
          stream.subarray(start + payloadLen(op), start + payloadLen(op) + nBytes)));
      }
      const blob = opsDoc.ops.find((r) => r.name === op.name)?.blob;
      if (blob?.fixed !== undefined) p += blob.fixed;
      else if (blob) {
        let off = 0;
        for (const f of op.wire ?? []) {
          const [type, word] = f.split(" ");
          if (word === blob.len_field) break;
          off += width(type);
        }
        p += stream[start + off] * (blob.unit ?? 1);
      }
      if (op.name === "end_frame") break;
    }
    at = end;
  }
  return texts;
}

/* Two pinned lanes copied into the probe's own linear memory. No invented
 * field id: every id and width comes from encodeRecord's generated view. */
function laneBytes(coreFields, hostFields) {
  const c = encodeRecord("state_core", coreFields);
  const h = encodeRecord("state_host", hostFields);
  return Uint8Array.from([STATE_CORE_OP, c.length, ...c, STATE_HOST_OP, h.length, ...h]);
}

const probeOnce = (async () => {
  const wasm = compileSketch(
    path.join(root, "tests", "fixtures", "as-streetpass-probe.ts"), "streetpass-probe");
  const mod = new WebAssembly.Module(fs.readFileSync(wasm));
  assert.deepEqual(WebAssembly.Module.imports(mod), [], "the AS probe needs no imports");
  return (await WebAssembly.instantiate(mod, {})).exports;
})();

function bindProbe(x, coreFields, hostFields) {
  const bytes = laneBytes(coreFields, hostFields);
  assert.ok(bytes.length <= x.laneCap(), "the synthetic lane fits the guest buffer");
  new Uint8Array(x.memory.buffer, x.lanePtr(), bytes.length).set(bytes);
  assert.equal(x.bindLane(bytes.length), 1, "the probe bound the live lane");
  return bytes;
}

const HOST_FACTS = {
  label: "SPIKE",
  media_status: 2,
  media_release_id: 1234,
  media_track_no: 3,
  media_pos_ms: 2500,
  media_dur_ms: 10000,
  queue_count: 4,
};

test("AS-only store: consent defaults OFF and named refusal vocabulary", async () => {
  const x = await probeOnce;
  x.sReset();
  assert.equal(x.codes(), (0 | (1 << 8) | (2 << 16) | (6 << 24)) | 0,
    "NONE / NO_AUTHORITY / PAWR_TRANSPORT_UNSUPPORTED / PARTIAL_PROFILE");
  assert.equal(x.codes2(), 7 | (5 << 8) | (8 << 16),
    "REPLAY_REJECTED / STORE_FULL / BAD_ARGUMENT");
  assert.equal(x.sConsent(), 0, "every consent bit defaults OFF");
  assert.equal(x.sAuthority(), 1, "no encounter data names NO_AUTHORITY");
  assert.equal(x.sSetAvatar(32, 3, 5, 7, 840, 12, 25), 8,
    "an out-of-range consent mask is BAD_ARGUMENT");
  assert.equal(x.sConsent(), 0, "a refused setAvatar changes no bit");
  assert.equal(x.sSetAvatar(31, 3, 5, 7, 0, 0, 25), 0, "a sparse profile is accepted");
  assert.equal(x.sConsent(), 7,
    "region and birthday default OFF when their values are absent");
  assert.equal(x.sSetAvatar(31, 3, 5, 7, 840, 12, 25), 0, "a full profile is accepted");
  assert.equal(x.sConsent(), 31, "all five consent bits are set");
  assert.equal(x.sIntent(), 2, "an encounter intent names PAWR_TRANSPORT_UNSUPPORTED");
  assert.equal(x.sIntentRefusal(), 2, "the refusal is readable as an AS-only fact");
  assert.equal(x.sCount(), 0, "an intent records NO encounter reception");
  assert.equal(x.sAuthority(), 1, "no PaWr RF claim creates encounter authority");
  console.log("SP_STORE consent=31 intent=2 encounters=0");
});

test("AS-only encounter summary: dedupe, replay, partial profile and store full", async () => {
  const x = await probeOnce;
  x.sReset();
  assert.equal(x.sRecord(0x11223344, 0x55667788, 0xaabbccdd, 0x01020304,
                         100, 1, 7, 3), 0, "a PaWr encounter is accepted");
  assert.equal(x.sCount(), 1, "one unique peer");
  assert.equal(x.sHistogram(2), 1, "genre 3 lands in histogram bucket 2");
  assert.equal(x.sLastSeen(), 100, "last-seen is the reported tick");
  assert.equal(x.sAuthority(), 0, "a confirmed PaWr encounter has authority");
  assert.equal(x.sRecord(0x11223344, 0x55667788, 0xaabbccdd, 0x01020304,
                         100, 1, 7, 3), 7, "a replayed tuple is REPLAY_REJECTED");
  assert.equal(x.sRecord(0x11223344, 0x55667788, 0xaabbccdd, 0x01020304,
                         200, 1, 3, 3), 0, "a newer tuple updates the peer");
  assert.equal(x.sCount(), 1, "dedupe kept one peer");
  assert.equal(x.sLastSeen(), 200, "latest seen_at_ticks wins");
  assert.equal(x.sHistogram(2), 2, "the histogram counted the new observation");
  assert.equal(x.sRecord(0x11223344, 0x55667788, 0xaabbccdd, 0x01020304,
                         300, 2, 7, 5), 0, "legacy adv lite is a distinct transport");
  assert.equal(x.sCount(), 2, "transport is part of the dedupe key");
  assert.equal(x.sPartial(), 1, "adv lite chunk 0 names PARTIAL_PROFILE");
  assert.equal(x.sAuthority(), 6, "the summary carries the named partial refusal");
  assert.equal(x.sHistogram(4), 1, "genre 5 lands in histogram bucket 4");
  assert.equal(x.sRecord(1, 0, 1, 0, 1, 0, 1, 1), 8, "transport 0 is BAD_ARGUMENT");
  for (let i = 0; i < 6; i++) {
    assert.equal(x.sRecord(100 + i, 0, 200 + i, 0, 400 + i, 1, 7, 2), 0,
      `peer ${i + 3} is accepted`);
  }
  assert.equal(x.sPeerCount(), 8, "the bounded peer table is full");
  assert.equal(x.sRecord(999, 0, 999, 0, 500, 1, 7, 2), 5,
    "a ninth peer is STORE_FULL");
  console.log("SP_ENCOUNTERS peers=8 partial=1 replay=7 full=5");
});

test("avatar readout: host label bytes and every field consent-gated", async () => {
  const x = await probeOnce;
  x.sReset();
  x.sSetAvatar(0, 0, 0, 0, 0, 0, 0);
  const bytes = bindProbe(x, { screen: 0 }, HOST_FACTS);
  x.aRead();
  assert.equal(x.aUsernameLen(), 0, "no username without CONSENT_USERNAME");
  assert.equal(x.aNowPlaying(), 0, "no now-playing without CONSENT_NOW_PLAYING");
  assert.equal(x.aAuthority(), 1, "NO_AUTHORITY with all consent bits OFF");
  assert.equal(x.aRefusalLen(), "NO_AUTHORITY".length, "the named refusal is drawn");

  x.sSetAvatar(31, 3, 5, 7, 840, 12, 25);
  x.aRead();
  assert.equal(x.aUsernameLen(), 5, "the five host label bytes are read");
  assert.equal(x.aUsernameAt() > 0, true, "the span offsets into the state lane");
  let want = "SPIKE";
  for (let i = 0; i < 5; i++) {
    assert.equal(x.aUsernameByteAt(i), want.charCodeAt(i),
      `zero-copy username byte ${i} matches the host label`);
  }
  assert.ok(bytes[x.aUsernameAt() - 1] == 5, "the str8 length prefix backs the span");
  assert.equal(x.aNowPlaying(), 1, "confirmed playing status enables now playing");
  assert.equal(x.aRelease(), 1234, "now-playing release_id is the confirmed fact");
  assert.equal(x.aTrack(), 3, "now-playing track_no is the confirmed fact");
  assert.equal(x.aGenre(0), 3, "top genre 0 is consent-gated");
  assert.equal(x.aGenre(2), 7, "top genre 2 is consent-gated");
  assert.equal(x.aRegion(), 840, "region is consent-gated");
  assert.equal(x.aBirthdayMm(), 12, "birthday mm is consent-gated");
  assert.equal(x.aBirthdayDd(), 25, "birthday dd is consent-gated");
  assert.equal(x.aAuthority(), 0, "confirmed consented facts have authority");
  for (let i = 0; i < 5; i++) assert.equal(x.aCellOn(i), 1, `consent cell ${i} is lit`);

  x.sSetAvatar(1, 3, 5, 7, 840, 12, 25);
  x.aRead();
  assert.equal(x.aUsernameLen(), 5, "username stays ON with bit 0");
  assert.equal(x.aNowPlaying(), 0, "now-playing is gated off by bit 1");
  assert.equal(x.aGenre(0), 0, "genres are gated off by bit 2");
  assert.equal(x.aRegion(), 0, "region is gated off by bit 4");
  assert.equal(x.aBirthdayMm(), 0, "birthday is gated off by bit 3");
  assert.equal(x.aCellOn(0), 1, "only the username cell is lit");
  assert.equal(x.aCellOn(4), 0, "the region cell is dark");
  console.log("SP_AVATAR label=SPIKE now_playing=1234:3 consent=1");
});

test("derived chart rows: confirmed host facts, genre rank, histogram, last-seen", async () => {
  const x = await probeOnce;
  x.sReset();
  bindProbe(x, { screen: 4 }, {
    fg: rgba(250, 250, 250), bg: rgba(0, 0, 0), accent: rgba(80, 140, 255),
    layers: 0x01010101, label: "KIN", media_status: 0
  });
  x.aRead(); x.cRead();
  assert.equal(x.cRows(), 6, "six chart rows");
  assert.equal(x.cAuthority(), 1, "NO_AUTHORITY with no host or encounter data");
  assert.equal(x.cRefusalLen(), "NO_AUTHORITY".length, "named NO_AUTHORITY is drawn");
  for (let i = 0; i < 6; i++) assert.equal(x.cRow(i), 0, `empty row ${i} is zero`);

  x.sSetAvatar(31, 4, 2, 0, 0, 0, 0);
  bindProbe(x, { screen: 4 }, HOST_FACTS);
  x.aRead(); x.cRead();
  assert.equal(x.cRow(0), 62, "now-playing row has confirmed 25% progress");
  assert.equal(x.cRow(1), 100, "top genre rank 0 is full");
  assert.equal(x.cRow(2), 75, "top genre rank 1 is 75");
  assert.equal(x.cRow(3), 0, "absent top genre is zero");
  assert.equal(x.cRow(4), 0, "no encounter histogram yet");
  assert.equal(x.cRow(5), 0, "no last-seen yet");
  assert.equal(x.cAuthority(), 0, "confirmed host facts give chart authority");

  x.sRecord(1, 0, 2, 0, 900, 1, 7, 5);
  x.sRecord(3, 0, 4, 0, 1200, 1, 7, 5);
  x.aRead(); x.cRead();
  assert.equal(x.cRow(4), 40, "two observations in one bucket scale to 40");
  assert.equal(x.cRow(5), 100, "confirmed last-seen is full");
  assert.equal(x.cAuthority(), 0, "confirmed encounter summary has authority");

  x.sRecord(5, 0, 6, 0, 1300, 2, 3, 1);
  x.aRead(); x.cRead();
  assert.equal(x.cAuthority(), 6, "a partial profile names PARTIAL_PROFILE");
  assert.equal(x.cRefusalLen(), "PARTIAL_PROFILE".length, "the named refusal is drawn");
  assert.equal(x.cRow(5), 50, "last-seen is half authority on a partial profile");

  /* Fixed ASCII scratch: decimal formatting without draw-time allocation. */
  x.runClear(); x.runUint(1234); x.runChar(58); x.runUint(3);
  assert.equal(x.runLen(), 6, "the packed readout is 6 bytes");
  const run = [...Array(x.runLen()).keys()].map((i) => x.runByte(i));
  assert.equal(Buffer.from(run).toString(), "1234:3", "decimal digits are exact");
  console.log("SP_CHARTS rows=62,100,75,0,40,50 authority=partial");
});

let entryWasm;
const shipped = () => (entryWasm ??= new WebAssembly.Module(fs.readFileSync(
  compileSketch(path.join(root, "src", "entry.ts"), "streetpass-shipped"))));
let corePromise;
const coreOnce = () => (corePromise ??= createCore());

test("shipped @gift tap emits an encounter intent, no PaWr RF claim and no new wire field", async () => {
  const module = shipped();
  assertShippedImportSet(module);
  const core = await coreOnce();
  assertCoreFreestanding(core.module);
  const NAV = fs.readFileSync(path.join(root, "src", "generated", "nav.generated.ts"), "utf8");
  const grid = (name) => {
    const m = new RegExp(`export const ${name}(?:: [^=]+)? = \\[([\\s\\S]*?)\\n\\];`).exec(NAV);
    return m[1].split("\n").map((l) => l.trim()).filter(Boolean)
      .map((l) => JSON.parse(l.replace(/,$/, "")));
  };
  const ACTIONS = grid("ACTION_NAMES");
  const IDS = grid("RING_IDS")[0];
  const ANGLES = grid("RING_ANGLES")[0];
  const navConst = (name) => {
    const m = new RegExp(`export const ${name}: i32 = (\\d+);`).exec(NAV);
    return Number(m[1]);
  };
  const LINK_ACTION = navConst("LK_NAV_LINK_ACTION");
  const giftAction = ACTIONS.indexOf("gift");
  const giftSector = IDS.indexOf("gift");
  const giftAngle = ANGLES[giftSector] > 32767 ? ANGLES[giftSector] - 65536 : ANGLES[giftSector];
  core.exports.lk_wasm_event(2, giftAngle, 130, 0);
  core.exports.lk_wasm_tick();
  assert.equal(core.exports.lk_wasm_nav_event(1), 1, "the core emitted the tap gesture");
  const lanes = withStateLanes(core, {
    coreFields: {
      screen: 0, nav_screen: 0, nav_hit_sector: giftSector,
      nav_hit_target: LINK_ACTION, nav_hit_action: giftAction,
      nav_radius: 130, nav_seq: 1, nav_angle_bam16: ANGLES[giftSector],
    },
    hostFields: { label: "KIN" },
  });
  const sketch = await instantiateSketch(module, lanes);
  const x = sketch.exports;
  assert.equal(x.authoredGiftSeq(), 0, "no gift fact before the tap");
  assert.equal(x.streetPassIntentRefusal(), 0, "no refusal before the tap");
  assert.ok(x.present(0) > 0, "HOME presented");
  assert.equal(x.authoredGiftSeq(), 1, "one @gift tap recorded once");
  assert.equal(x.streetPassIntentRefusal(), 2, "PAWR_TRANSPORT_UNSUPPORTED surfaced by host");
  assert.equal(x.streetPassEncounterCount(), 0, "no encounter reception was claimed");
  assert.equal(x.streetPassAuthority(), 1, "NO_AUTHORITY remains the chart authority");
  const published = sketch.host.lk_wasm_world_authored.published;
  const AUTHORED_HOST = [
    "media_status", "media_release_id", "media_track_no", "queue_index",
    "queue_count", "queue_repeat", "queue_context", "media_refusal"
  ];
  const hostFields = RECORDS.state_host.filter((f) => AUTHORED_HOST.includes(f.name));
  const derived = RECORDS.state_core.reduce((n, f) => n + 2 + f.width, 0) +
    hostFields.reduce((n, f) => n + 2 + f.width, 0) + 4;
  assert.equal(published.len, derived,
    "the pinned authored record shape did not grow");
  assert.equal(decodeRecord("state_host",
    published.bytes.subarray(published.len - 4 - hostFields.reduce((n, f) => n + 2 + f.width, 0),
                             published.len - 4)).unknown.length, 0,
    "no invented id entered the authored host half");
  console.log(`SP_INTENT action=${giftAction} sector=${giftSector} angle=${giftAngle} refusal=2 published=${published.len}B`);
});

test("shipped HOME and HISTORY draw consent-gated avatar and real chart rows", async () => {
  const module = shipped();
  assertShippedImportSet(module);
  /* HOME: consent + label bytes + confirmed now-playing facts change the
   * PolarGrid consent cells and the avatar text readout. */
  const homeCore = await createCore();
  const home = await instantiateSketch(module, homeCore);
  assert.equal(home.exports.hostAvatarProfile(31, 4, 2, 0, 840, 12, 25), 0,
    "the host supplied AS-only avatar facts");
  /* Shape A: the host binds the audible authority so the transport machine's
   * published status/pair agree with the confirmed state_host facts. */
  assert.equal(home.exports.hostTrackLoad(1234, 3, 10000), 1,
    "the host loaded the confirmed track");
  assert.equal(home.exports.hostPlaying(1), 2, "the host reported playing");
  assert.equal(homeCore.exports.lk_wasm_screen_req(0), 0, "HOME requested");
  homeCore.exports.lk_wasm_tick();
  appendStateHost(homeCore, { label: "SPIKE", mediaStatus: 2,
    mediaReleaseId: 1234, mediaTrackNo: 3, mediaPosMs: 2500, mediaDurMs: 10000 });
  const homeBytes = frameBytes(home, home.exports.present(0));
  const homeTexts = frameTexts(homeBytes).map((b) => b.toString("utf8"));
  assert.ok(homeTexts.includes("SPIKE"), "the username is drawn from state_host label bytes");
  assert.ok(homeTexts.some((t) => t.startsWith("NP 1234:3")),
    "the consent-gated now-playing pair is drawn");
  assert.ok(homeTexts.some((t) => t.includes("G4") && t.includes("G2") &&
                           t.includes("R840") && t.includes("B12/25")),
    "consent-gated genre, region and birthday indicators are drawn");
  assert.equal(home.exports.streetPassChartRow(0), 62,
    "the confirmed host progress feeds the chart model too");

  /* HISTORY: AS-only encounter summary drives the six ArcList rows and the
   * named refusal / chart readout. */
  const histCore = await createCore();
  const hist = await instantiateSketch(module, histCore);
  assert.equal(histCore.exports.lk_wasm_screen_req(4), 0, "HISTORY requested");
  histCore.exports.lk_wasm_tick();
  appendStateHost(histCore, { label: "KIN" });
  const emptyBytes = frameBytes(hist, hist.exports.present(0));
  const emptyTexts = frameTexts(emptyBytes).map((b) => b.toString("utf8"));
  assert.ok(emptyTexts.includes("NO_AUTHORITY"),
    "NO_AUTHORITY is named when no encounter data exists");
  assert.equal(hist.exports.streetPassChartRow(4), 0, "empty histogram row");

  histCore.exports.lk_wasm_tick();
  appendStateHost(histCore, { label: "KIN" });
  assert.equal(hist.exports.hostEncounter(1, 0, 2, 0, 900, 1, 7, 5), 0,
    "a confirmed encounter is adopted");
  assert.equal(hist.exports.hostEncounter(3, 0, 4, 0, 1200, 1, 7, 5), 0,
    "a second encounter is adopted");
  assert.equal(hist.exports.streetPassEncounterCount(), 2, "two unique peers");
  assert.equal(hist.exports.streetPassLastSeenTicks(), 1200, "last-seen is reported");
  assert.equal(hist.exports.streetPassHistogramAt(4), 2, "genre 5 bucket has two");
  assert.equal(hist.exports.streetPassChartRow(4), 40, "the histogram row scaled to 40");
  assert.equal(hist.exports.streetPassChartRow(5), 100, "last-seen row is full");
  const fullBytes = frameBytes(hist, hist.exports.present(2));
  assert.notDeepEqual([...fullBytes], [...emptyBytes],
    "the derived chart rows changed the HISTORY frame");
  const fullTexts = frameTexts(fullBytes).map((b) => b.toString("utf8"));
  assert.ok(!fullTexts.includes("NO_AUTHORITY"),
    "NO_AUTHORITY clears once encounter authority exists");
  assert.ok(fullTexts.includes("CH 0/0/0/0/40/100"),
    "the chart readout prints the derived six rows");
  assert.equal(hist.exports.hostEncounter(5, 0, 6, 0, 1300, 2, 3, 1), 0,
    "a legacy adv lite encounter is adopted");
  assert.equal(hist.exports.streetPassAuthority(), 6, "PARTIAL_PROFILE is named");
  histCore.exports.lk_wasm_tick();
  appendStateHost(histCore, { label: "KIN" });
  const partialTexts = frameTexts(frameBytes(hist, hist.exports.present(4)))
    .map((b) => b.toString("utf8"));
  assert.ok(partialTexts.includes("PARTIAL_PROFILE"),
    "PARTIAL_PROFILE is displayed on a partial profile");
  console.log("SP_UI username=SPIKE np=1234:3 charts=0/0/0/0/40/100 partial=6");
});
