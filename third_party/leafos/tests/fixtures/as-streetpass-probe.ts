/* as-streetpass-probe.ts — compiled-AS proof surface for Phase 1 StreetPass.
 *
 * Compiles src/streetpass/*.ts and src/world.ts as-is so the tests drive the
 * REAL integer-only machines (store, consent-gated avatar readout, derived
 * chart rows) from wasm-computed values, not a JS reimplementation.
 */
import { World } from "../../src/world";
import {
  streetpassStore, SP_NONE, SP_NO_AUTHORITY, SP_PAWR_TRANSPORT_UNSUPPORTED,
  SP_PARTIAL_PROFILE, SP_REPLAY_REJECTED, SP_STORE_FULL, SP_BAD_ARGUMENT
} from "../../src/streetpass/store";
import {
  AvatarReadout, AsciiRun, refusalText
} from "../../src/streetpass/avatar";
import { ChartModel, CHART_ROWS } from "../../src/streetpass/charts";

const LANE = new Uint8Array(384);
const WORLD = new World();
const AVATAR = new AvatarReadout();
const CHART = new ChartModel();
const RUN = new AsciiRun(24);

export function lanePtr(): i32 { return <i32>LANE.dataStart; }
export function laneCap(): i32 { return LANE.length; }
export function bindLane(len: i32): i32 {
  return WORLD.bindCoreHostLanes(LANE, len) ? 1 : 0;
}

export function sReset(): void { streetpassStore().reset(); }
export function sSetAvatar(consent: i32, g0: i32, g1: i32, g2: i32,
                           region: i32, mm: i32, dd: i32): i32 {
  return <i32>streetpassStore().setAvatar(<u8>consent, <u8>g0, <u8>g1, <u8>g2,
                                          <u16>region, <u8>mm, <u8>dd);
}
export function sIntent(): i32 { return <i32>streetpassStore().encounterIntent(); }
export function sRecord(pubLo: i32, pubHi: i32, digLo: i32, digHi: i32,
                        seen: i32, transport: i32, consent: i32,
                        genre: i32): i32 {
  return <i32>streetpassStore().recordEncounter(<u32>pubLo, <u32>pubHi,
    <u32>digLo, <u32>digHi, <u32>seen, <u8>transport, <u8>consent, <u8>genre);
}
export function sAuthority(): i32 { return <i32>streetpassStore().authority(); }
export function sConsent(): i32 { return <i32>streetpassStore().consent; }
export function sCount(): i32 { return <i32>streetpassStore().encounterCount; }
export function sPeerCount(): i32 { return <i32>streetpassStore().peerCount; }
export function sLastSeen(): i32 { return <i32>streetpassStore().lastSeenTicks; }
export function sPartial(): i32 { return <i32>streetpassStore().partial; }
export function sHistogram(i: i32): i32 {
  return <i32>streetpassStore().histogramAt(i);
}
export function sIntentRefusal(): i32 {
  return <i32>streetpassStore().intentRefusal;
}
export function codes(): i32 {
  return <i32>SP_NONE | (<i32>SP_NO_AUTHORITY << 8) |
    (<i32>SP_PAWR_TRANSPORT_UNSUPPORTED << 16) | (<i32>SP_PARTIAL_PROFILE << 24);
}
export function codes2(): i32 {
  return <i32>SP_REPLAY_REJECTED | (<i32>SP_STORE_FULL << 8) |
    (<i32>SP_BAD_ARGUMENT << 16);
}

export function aRead(): void { AVATAR.read(WORLD, streetpassStore()); }
export function aUsernameAt(): i32 { return AVATAR.usernameAt; }
export function aUsernameLen(): i32 { return AVATAR.usernameLen; }
export function aNowPlaying(): i32 { return AVATAR.nowPlaying ? 1 : 0; }
export function aRelease(): i32 { return <i32>AVATAR.releaseId; }
export function aTrack(): i32 { return <i32>AVATAR.trackNo; }
export function aConsent(): i32 { return <i32>AVATAR.consent; }
export function aGenre(i: i32): i32 { return <i32>AVATAR.genreAt(i); }
export function aRegion(): i32 { return <i32>AVATAR.region; }
export function aBirthdayMm(): i32 { return <i32>AVATAR.birthdayMm; }
export function aBirthdayDd(): i32 { return <i32>AVATAR.birthdayDd; }
export function aAuthority(): i32 { return <i32>AVATAR.authority; }
export function aCellOn(i: i32): i32 { return AVATAR.cellOn(i) ? 1 : 0; }
export function aRefusalLen(): i32 {
  return refusalText(AVATAR.authority).length;
}
export function aUsernameByteAt(i: i32): i32 {
  return WORLD.bytes[AVATAR.usernameAt + i];
}

export function cRead(): void { CHART.read(WORLD, streetpassStore(), AVATAR); }
export function cRow(i: i32): i32 { return CHART.rowValue[i]; }
export function cAuthority(): i32 { return <i32>CHART.authority; }
export function cRefusalLen(): i32 { return CHART.refusalText().length; }
export function cRows(): i32 { return CHART_ROWS; }

export function runClear(): void { RUN.clear(); }
export function runChar(c: i32): void { RUN.putChar(c); }
export function runUint(v: i32): void { RUN.putUint(<u32>v); }
export function runLen(): i32 { return RUN.len; }
export function runByte(i: i32): i32 { return RUN.bytes[i]; }
