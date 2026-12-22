/* leafos-state-probe.ts — the pure-AS proof surface for the sound machines.
 *
 * Compiles src/sound/{transport,queue,playing-view}.ts and src/world.ts as-is
 * (no harness, no JS reimplementation) so tests/leafos-state-model.test.mjs
 * drives the REAL machines. Every export is an integer scalar; the only
 * buffers are the fixed caller-filled lane bytes for motion_state and
 * state_host, the same shape as tests/fixtures/as-cover-probe.ts.
 */
import {
  TRANSPORT, TransportState,
  SEEK_STEP, CROSSFADE_STEP, CROSSFADE_FADE_MS_PER_UNIT
} from "../../src/sound/transport";
import { QUEUE, QueueState, QUEUE_CAPACITY } from "../../src/sound/queue";
import {
  PlayingViewState, CURSOR_PRESENTATION,
  SCRUB_WINDOW_TICKS, PROGRESS_SLOT, PROGRESS_TWEEN_TICKS,
  PROGRESS_CURVE_LINEAR, FULL_TURN_DEGREES, MAX_DEGREES
} from "../../src/sound/playing-view";
import { World } from "../../src/world";
import { I32 } from "../../src/types";

const view = new PlayingViewState();

/* ── transport ──────────────────────────────────────────────────────────── */
export function tReset(): void { TRANSPORT.reset(); }
export function tLoad(rel: i32, track: i32, dur: i32, source: i32,
                      asset: i32, codec: i32): i32 {
  return TRANSPORT.loadTrack(<u32>rel, <u16>track, dur, <u8>source, asset, <u8>codec);
}
export function tAdopt(rel: i32, track: i32, dur: i32): i32 {
  return TRANSPORT.adoptAuthorityLoad(<u32>rel, <u16>track, dur);
}
export function tPlay(): i32 { return TRANSPORT.play(); }
export function tPause(): i32 { return TRANSPORT.pause(); }
export function tStop(): i32 { return TRANSPORT.stop(); }
export function tTick(delta: i32): i32 { return TRANSPORT.tick(delta); }
export function tSeek(pos: i32): i32 { return TRANSPORT.seek(pos); }
export function tReportDuration(dur: i32): i32 { return TRANSPORT.reportDuration(dur); }
export function tReportPosition(pos: i32): i32 { return TRANSPORT.reportPosition(pos); }
export function tReportEnded(): i32 { return TRANSPORT.reportEnded(); }
export function tReportError(code: i32): i32 { return TRANSPORT.reportError(<u8>code); }
export function tReportHostPlaying(bit: i32): i32 { return TRANSPORT.reportHostPlaying(bit); }
export function tStatus(): i32 { return <i32>TRANSPORT.status; }
export function tPos(): i32 { return TRANSPORT.positionMs; }
export function tDur(): i32 { return TRANSPORT.durationMs; }
export function tRelease(): i32 { return <i32>TRANSPORT.releaseId; }
export function tTrack(): i32 { return <i32>TRANSPORT.trackNo; }
export function tRefusal(): i32 { return <i32>TRANSPORT.refusal; }
export function tValid(): i32 { return TRANSPORT.valid() ? 1 : 0; }
export function tIsPlaying(): i32 { return TRANSPORT.isPlaying() ? 1 : 0; }

/* ── queue ──────────────────────────────────────────────────────────────── */
export function qReset(): void { QUEUE.reset(); }
export function qLoadBegin(): void { QUEUE.loadBegin(); }
export function qLoadAppend(rel: i32, track: i32): i32 {
  return QUEUE.loadAppend(<u32>rel, <u16>track);
}
export function qLoadContext(context: i32, startRel: i32, startTrack: i32): i32 {
  return QUEUE.loadContext(<u8>context, <u32>startRel, <u16>startTrack);
}
export function qNext(): i32 { return QUEUE.next(); }
export function qPrev(): i32 { return QUEUE.prev(); }
export function qSetRepeat(mode: i32): i32 { return QUEUE.setRepeat(<u8>mode); }
export function qMoveCursor(i: i32): i32 { return QUEUE.moveCursor(i); }
export function qAppend(rel: i32, track: i32): i32 {
  return QUEUE.append(<u32>rel, <u16>track);
}
export function qRemove(i: i32): i32 { return QUEUE.remove(i); }
export function qMove(from: i32, to: i32): i32 { return QUEUE.move(from, to); }
export function qClear(): i32 { return QUEUE.clear(); }
export function qCount(): i32 { return QUEUE.count; }
export function qCursor(): i32 { return QUEUE.cursor; }
export function qWireIndex(): i32 { return <i32>QUEUE.wireIndex(); }
export function qRepeat(): i32 { return <i32>QUEUE.repeatMode; }
export function qContext(): i32 { return <i32>QUEUE.context; }
export function qRefusal(): i32 { return <i32>QUEUE.refusal; }
export function qValid(): i32 { return QUEUE.valid() ? 1 : 0; }
export function qReleaseAt(i: i32): i32 { return <i32>QUEUE.releaseAt(i); }
export function qTrackAt(i: i32): i32 { return <i32>QUEUE.trackAt(i); }
export function qCurrentRelease(): i32 { return <i32>QUEUE.currentRelease(); }
export function qCurrentTrack(): i32 { return <i32>QUEUE.currentTrack(); }
export function qCapacity(): i32 { return QUEUE_CAPACITY; }
export function qRepeatOff(): i32 { return 0; }
export function qRepeatAll(): i32 { return 1; }
export function qRepeatOne(): i32 { return 2; }
export function qContextNone(): i32 { return 0; }
export function qContextRelease(): i32 { return 1; }
export function qContextPlaylist(): i32 { return 2; }
export function qContextQueue(): i32 { return 3; }
export function qContextHistory(): i32 { return 4; }
export function qContextSingle(): i32 { return 5; }

/* ── playing view + cursor reset ────────────────────────────────────────── */
const MOTION_CAP: i32 = 384;
const motionBytes = new Uint8Array(MOTION_CAP);
export function vBufPtr(): i32 { return <i32>motionBytes.dataStart; }
export function vBufCap(): i32 { return MOTION_CAP; }
export function vReset(): void {
  view.reset();
  CURSOR_PRESENTATION.reset();
}
export function vMode(): i32 { return view.view; }
export function vModeFor(status: i32, timeKnown: i32): i32 {
  return PlayingViewState.modeFor(<u8>status, timeKnown != 0);
}
export function vArmScrub(status: i32, timeKnown: i32): i32 {
  return view.armScrub(<u8>status, timeKnown != 0);
}
export function vTickScrub(status: i32, timeKnown: i32): i32 {
  return view.tickScrub(<u8>status, timeKnown != 0);
}
export function vScrubTicks(): i32 { return view.scrubTicks; }
export function vObserve(len: i32): void { CURSOR_PRESENTATION.observe(motionBytes, len); }
export function vConsumePending(): i32 { return CURSOR_PRESENTATION.consume() ? 1 : 0; }
export function vPending(): i32 { return CURSOR_PRESENTATION.pending ? 1 : 0; }
export function vGeneration(): i32 { return CURSOR_PRESENTATION.generation; }
export function vFrame(len: i32, present: i32, sample: i32, dur: i32,
                       playing: i32, status: i32): i32 {
  return view.frame(motionBytes, len, present != 0, sample, dur,
                    playing != 0, <u8>status);
}
export function vWantsTween(): i32 { return view.wantsTween ? 1 : 0; }
export function vTweenTargetQ16(): i32 { return view.tweenTargetQ16; }
export function vPendingSample(): i32 { return view.pendingSample; }
export function vWantsCancel(): i32 { return view.wantsCancel ? 1 : 0; }
export function vDisplayQ16(): i32 { return view.displayQ16; }
export function vLastSample(): i32 { return view.lastSample; }
export function vLastTargetQ16(): i32 { return view.lastTargetQ16; }
export function vTweenAccepted(): void { view.tweenAccepted(); }
export function vCancelAccepted(): void { view.cancelAccepted(); }
export function vSlot(): i32 { return view.slot(); }
export function vTweenTicks(): i32 { return view.tweenTicks(); }
export function vTweenCurve(): i32 { return view.tweenCurve(); }
export function vScrubWindow(): i32 { return SCRUB_WINDOW_TICKS; }
export function vProgressSlot(): i32 { return PROGRESS_SLOT; }
export function vTweenTicksConst(): i32 { return PROGRESS_TWEEN_TICKS; }
export function vCurveLinear(): i32 { return PROGRESS_CURVE_LINEAR; }
export function vFullTurn(): i32 { return FULL_TURN_DEGREES; }
export function vMaxDegrees(): i32 { return MAX_DEGREES; }
export function vSeekStep(): i32 { return SEEK_STEP; }
export function vCrossfadeStep(): i32 { return CROSSFADE_STEP; }
export function vFadeMsPerUnit(): i32 { return CROSSFADE_FADE_MS_PER_UNIT; }

/* ── World host-fact getters (state_host lane) ──────────────────────────── */
const LANE_CAP: i32 = 384;
const laneBytes = new Uint8Array(LANE_CAP);
const world = new World();
export function wBufPtr(): i32 { return <i32>laneBytes.dataStart; }
export function wBufCap(): i32 { return LANE_CAP; }
export function wBind(len: i32): i32 {
  return world.bindCoreHostLanes(laneBytes, len) ? 1 : 0;
}
export function wPresent(): i32 { return world.present ? 1 : 0; }
export function wMediaStatus(): i32 { return <i32>world.mediaStatus; }
export function wMediaReleaseId(): i32 { return <i32>world.mediaReleaseId; }
export function wMediaTrackNo(): i32 { return <i32>world.mediaTrackNo; }
export function wQueueIndex(): i32 { return <i32>world.queueIndex; }
export function wQueueCount(): i32 { return <i32>world.queueCount; }
export function wQueueRepeat(): i32 { return <i32>world.queueRepeat; }
export function wQueueContext(): i32 { return <i32>world.queueContext; }
export function wMediaRefusal(): i32 { return <i32>world.mediaRefusal; }
export function wMediaPosMs(): i32 { return <i32>world.mediaPosMs; }
export function wMediaDurMs(): i32 { return world.mediaDurMs; }
export function wMediaAudioAsset(): i32 { return world.mediaAudioAsset; }
export function wMediaCodec(): i32 { return <i32>world.mediaCodec; }
export function wMediaBits(): i32 { return <i32>world.mediaBits; }
export function wMediaChannels(): i32 { return <i32>world.mediaChannels; }
export function wMediaRate(): i32 { return <i32>world.mediaRate; }
