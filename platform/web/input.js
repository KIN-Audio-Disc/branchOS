/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * input.js — KIN Touch Ring input state machine. Pure and DOM-free: no
 * imports, no browser globals, so node can exercise it directly.
 *
 * Why this shape: the `player` module's imports are resolved at
 * instantiation, so adding a new import would break every sketch until the
 * firmware registers it — and the firmware cannot be rebuilt here. Input is
 * therefore delivered as EXPORTS the sketch implements (on_rotate /
 * on_tap / on_hold), all optional and skipped when absent, the same
 * optionality the loader already gives setup. No new import exists, here
 * or on the device side of this contract.
 *
 * The wheel grid is the device's own: 96 steps per turn, clockwise
 * positive. Each pointer position is quantised to that grid at ingress,
 * so everything downstream — the deltas, the queued events — is integer
 * steps, never degrees or pixels. The host owns the 0°/360° seam
 * (KIN_SPEC O7): consecutive raw samples are differenced and the seam
 * crossing folds to a one-step delta, so a handler never observes a wrap
 * jump when the finger crosses 12 o'clock. Note there is no unwrapped
 * accumulator variable: only the last raw sample (lastRaw) is kept and
 * each move diffs against it.
 *
 * Thresholds below are transport-level DETECTION thresholds only: how long
 * a press must last to count as a hold, and how much motion counts as
 * rotation. What a tap, a hold, or a step MEANS — what it selects, toggles
 * or opens — is the sketch's business. This module must not have opinions
 * about UX. In particular there is no hysteresis, deadband, detent or
 * smoothing here: deltas that the fold cannot resolve are dropped
 * (re-anchored), never filtered or averaged.
 */

/** Steps per full turn: the device's own wheel grid, clockwise positive. */
export const WHEEL_STEPS_PER_TURN = 96;

/** Press duration at or past which release counts as a hold, in integer ms. */
export const HOLD_THRESHOLD_MS = 500;

/** Minimum unwrapped motion that emits a rotate event, in whole steps. */
export const ROTATION_MIN_STEPS = 1;

/** Event queue bound: a stuck source cannot grow memory without limit. */
export const MAX_PENDING_EVENTS = 64;

/*
 * Ring annulus band, in display pixels relative to the ring centre (the
 * same integer coordinate frame as x/y at fit scale 1; host.js normalises
 * CSS pixels by the fit scale before calling in, so this band holds at any
 * window size). Derived from ring.js ringAssembly(240): od ~= 402.7,
 * ro ~= 201.3, rh ~= 126.2, gap ~= 8.1. The electrodes live on rh..ro; the
 * band below is that annulus widened with touch tolerance: inner ~ rh/2
 * (well inside the hole yet far from the centre singularity, where one
 * pixel spans tens of steps) and outer ~ ro + 6*gap (rim plus a finger's
 * overshoot). Samples outside the band are rejected and the anchor reset,
 * so a drag through the middle cannot emit spurious rotation.
 */
export const RING_INNER_R = 64;
export const RING_OUTER_R = 252;

/*
 * Defensive stuck-press timeout. A missed release (e.g. pointerup outside
 * every listener) would otherwise leave pressed true until reload, and
 * pointerDown early-returns while pressed. Window-level release listeners
 * (host.js) are the primary fix; this bound is defence in depth so even a
 * fully missed release recovers on the next press after a long delay.
 */
export const STUCK_PRESS_TIMEOUT_MS = 10000;

/*
 * Stall bound for rotation sampling. The seam fold is the physical reading
 * only while consecutive samples are close in time; past this gap, half a
 * turn of *real* finger motion becomes plausible, so the fold could name the
 * wrong direction. A sample arriving after a longer gap re-anchors and emits
 * nothing rather than guessing. Sized well above a dropped frame (a 30 Hz
 * tick is 33 ms) and below HOLD_THRESHOLD_MS, so a missed frame never looks
 * like a stall.
 */
export const STALL_GAP_MS = 150;

/** Fresh ring-input state; all positions are integers, all times integer ms. */
export function createRingInput() {
    return {
        pressed: false,
        downMs: 0,
        heldFired: false,
        lastRaw: 0,
        lastSampleMs: 0,
        haveAnchor: false,
        activePointerId: undefined,
        events: [],
    };
}

/*
 * Pointer position to grid step 0..95. Coordinates are integers relative to
 * the ring centre; 0 is 12 o'clock, increasing clockwise (screen y down, so
 * atan2(dx, -dy)). Returns null for samples the ring must ignore: the exact
 * centre (no angle exists) and anything outside the electrode annulus
 * (RING_INNER_R..RING_OUTER_R) — the centre singularity and far-field
 * positions carry no usable angle. The single float here (atan2) is
 * quantised to whole steps immediately, at this boundary, so nothing past
 * this point is fractional.
 */
function angleToRawStep(x, y) {
    const dx = x | 0;
    const dy = y | 0;
    if (dx === 0 && dy === 0) {
        return null;
    }
    const r2 = dx * dx + dy * dy;
    if (r2 < RING_INNER_R * RING_INNER_R || r2 > RING_OUTER_R * RING_OUTER_R) {
        return null;
    }
    const a = Math.atan2(dx, -dy);
    const raw = Math.round((a * WHEEL_STEPS_PER_TURN) / (2 * Math.PI));
    return ((raw % WHEEL_STEPS_PER_TURN) + WHEEL_STEPS_PER_TURN) % WHEEL_STEPS_PER_TURN;
}

/*
 * Seam fold. The raw grid difference is folded into (-48, +48] so crossing
 * 12 o'clock reads as a one-step move, never a 95-step jump.
 *
 * The fold is the physical interpretation, not a guess: at the rate the
 * pointer delivers samples, a raw difference beyond half a turn can only be
 * that seam crossing, because a fingertip cannot turn 180 degrees between
 * two samples. That argument holds only while the samples are close in time;
 * the caller's stall guard (STALL_GAP_MS) re-anchors first, so no delta is
 * ever derived across a gap long enough for real half-turn motion.
 *
 * Exactly half a turn (+/-48) is the one value the samples cannot resolve:
 * +48 and -48 name the same raw pair in opposite directions. That returns
 * null, and the caller re-anchors and emits nothing rather than guessing.
 */
function unwrapDelta(raw, lastRaw) {
    let d = raw - lastRaw;
    const half = WHEEL_STEPS_PER_TURN / 2;
    if (d > half) {
        d -= WHEEL_STEPS_PER_TURN;
    } else if (d < -half) {
        d += WHEEL_STEPS_PER_TURN;
    }
    if (d >= half || d <= -half) {
        return null;
    }
    return d;
}

/*
 * Bounded enqueue with control priority. Rotation is expendable but
 * tap/hold classification is not: when full, the oldest ROTATE event is
 * evicted first so a pending hold can never be pushed out by a burst of
 * rotations during a drain stall. Only if the queue holds no rotation at
 * all (64 un-drained control events) is the oldest control dropped — that
 * takes 64 presses without a single drain and cannot be produced by a
 * rotation burst.
 */
function enqueue(input, ev) {
    if (input.events.length >= MAX_PENDING_EVENTS) {
        let victim = -1;
        for (let i = 0; i < input.events.length; i++) {
            if (input.events[i].type === 'rotate') {
                victim = i;
                break;
            }
        }
        if (victim >= 0) {
            input.events.splice(victim, 1);
        } else {
            input.events.shift();
        }
    }
    input.events.push(ev);
}

/*
 * While-held hold detection: a press still down past the hold threshold
 * fires on_hold once, at the crossing — the release afterwards is then
 * silent, so a hold is never reported twice. Checked on every move and on
 * every drain, so a motionless hold still fires on the next tick.
 */
function maybeFireHold(input, nowMs) {
    if (input.pressed && !input.heldFired && ((nowMs | 0) - input.downMs >= HOLD_THRESHOLD_MS)) {
        input.heldFired = true;
        enqueue(input, { type: 'hold' });
    }
}

/*
 * pointerId match: undefined means "legacy caller without ids" and matches
 * anything; two defined ids must be equal. host.js always passes the DOM
 * pointerId consistently, node tests may omit it throughout.
 */
function isSamePointer(input, pointerId) {
    if (pointerId === undefined || input.activePointerId === undefined) {
        return true;
    }
    return pointerId === input.activePointerId;
}

/*
 * Press began. Anchors the angle reference; emits nothing by itself — a
 * press is only classified (tap vs hold) by its duration, at threshold
 * crossing or at release. A second press while one is down is ignored:
 * single-touch transport, no multi-touch opinions. One defensive
 * exception: a press held past STUCK_PRESS_TIMEOUT_MS is treated as a
 * missed release and the new press takes over, so a lost pointerup can
 * never wedge input until reload.
 */
export function pointerDown(input, x, y, nowMs, pointerId = undefined) {
    const now = nowMs | 0;
    if (input.pressed) {
        if (now - input.downMs >= STUCK_PRESS_TIMEOUT_MS) {
            input.pressed = false;
            input.activePointerId = undefined;
            input.haveAnchor = false;
        } else {
            return;
        }
    }
    input.pressed = true;
    input.downMs = now;
    input.heldFired = false;
    input.activePointerId = pointerId;
    const raw = angleToRawStep(x, y);
    input.haveAnchor = raw !== null;
    input.lastRaw = raw === null ? 0 : raw;
    input.lastSampleMs = now;
}

/*
 * Press moved. Angular motion becomes signed integer step deltas on the 96
 * grid; sub-step jitter (delta 0) emits nothing. Samples outside the ring
 * annulus reset the anchor without emitting, so pre- and post-centre
 * samples are never differenced across the singularity. An unresolvable
 * half-turn fold, and any sample arriving after a STALL_GAP_MS stall,
 * re-anchor likewise. Motion never cancels a pending hold
 * classification — duration alone decides tap vs hold, and any richer
 * meaning is the sketch's call. Moves with no press down (hover) or from
 * a non-matching pointer are ignored.
 */
export function pointerMove(input, x, y, nowMs, pointerId = undefined) {
    if (!input.pressed) {
        return;
    }
    if (!isSamePointer(input, pointerId)) {
        return;
    }
    maybeFireHold(input, nowMs);
    const raw = angleToRawStep(x, y);
    if (raw === null) {
        input.haveAnchor = false;
        return;
    }
    if (!input.haveAnchor) {
        input.haveAnchor = true;
        input.lastRaw = raw;
        input.lastSampleMs = nowMs;
        return;
    }
    if (nowMs - input.lastSampleMs > STALL_GAP_MS) {
        /* A gap this long makes half a turn of real motion plausible, so the
         * fold could name the wrong direction. Re-anchor, emit nothing. */
        input.lastRaw = raw;
        input.lastSampleMs = nowMs;
        return;
    }
    const d = unwrapDelta(raw, input.lastRaw);
    input.lastRaw = raw;
    input.lastSampleMs = nowMs;
    if (d === null) {
        return;
    }
    if (d !== 0 && Math.abs(d) >= ROTATION_MIN_STEPS) {
        enqueue(input, { type: 'rotate', steps: d | 0 });
    }
}

/*
 * Press released. If the hold already fired while held, the release is
 * silent; otherwise duration decides: at or past the threshold is a hold,
 * before it is a tap. A release with no press down, or from a
 * non-matching pointer, is ignored.
 */
export function pointerUp(input, nowMs, pointerId = undefined) {
    if (!input.pressed) {
        return;
    }
    if (!isSamePointer(input, pointerId)) {
        return;
    }
    input.pressed = false;
    input.activePointerId = undefined;
    if (input.heldFired) {
        return;
    }
    if ((nowMs | 0) - input.downMs >= HOLD_THRESHOLD_MS) {
        enqueue(input, { type: 'hold' });
    } else {
        enqueue(input, { type: 'tap' });
    }
}

/*
 * Take the queued events in order and clear the queue. Passing nowMs runs
 * the while-held hold check first, so the drain-before-draw tick fires a
 * motionless hold on time; omitting it just takes what is queued.
 */
export function takeEvents(input, nowMs = null) {
    if (nowMs !== null && nowMs !== undefined) {
        maybeFireHold(input, nowMs);
    }
    return input.events.splice(0, input.events.length);
}
