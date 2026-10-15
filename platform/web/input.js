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
 * so everything downstream — the unwrapped accumulator, the deltas, the
 * queued events — is integer steps, never degrees or pixels. The host owns
 * the 0°/360° seam (KIN_SPEC O7): a continuous unwrapped position is
 * accumulated internally and only differences are emitted, so a handler
 * never observes a wrap jump when the finger crosses 12 o'clock.
 *
 * Thresholds below are transport-level DETECTION thresholds only: how long
 * a press must last to count as a hold, and how much motion counts as
 * rotation. What a tap, a hold, or a step MEANS — what it selects, toggles
 * or opens — is the sketch's business. This module must not have opinions
 * about UX.
 */

/** Steps per full turn: the device's own wheel grid, clockwise positive. */
export const WHEEL_STEPS_PER_TURN = 96;

/** Press duration at or past which release counts as a hold, in integer ms. */
export const HOLD_THRESHOLD_MS = 500;

/** Minimum unwrapped motion that emits a rotate event, in whole steps. */
export const ROTATION_MIN_STEPS = 1;

/** Event queue bound: a stuck source cannot grow memory without limit. */
export const MAX_PENDING_EVENTS = 64;

/** Fresh ring-input state; all positions are integers, all times integer ms. */
export function createRingInput() {
    return {
        pressed: false,
        downMs: 0,
        heldFired: false,
        lastRaw: 0,
        haveAnchor: false,
        events: [],
    };
}

/*
 * Pointer position to grid step 0..95. Coordinates are integers relative to
 * the ring centre; 0 is 12 o'clock, increasing clockwise (screen y down, so
 * atan2(dx, -dy)). Returns null at the exact centre, where no angle exists.
 * The single float here (atan2) is quantised to whole steps immediately, at
 * this boundary, so nothing past this point is fractional.
 */
function angleToRawStep(x, y) {
    const dx = x | 0;
    const dy = y | 0;
    if (dx === 0 && dy === 0) {
        return null;
    }
    const a = Math.atan2(dx, -dy);
    const raw = Math.round((a * WHEEL_STEPS_PER_TURN) / (2 * Math.PI));
    return ((raw % WHEEL_STEPS_PER_TURN) + WHEEL_STEPS_PER_TURN) % WHEEL_STEPS_PER_TURN;
}

/*
 * Shortest-path unwrap of the seam: the raw grid difference folded into
 * [-48, +48], so crossing 12 o'clock yields a one-step delta, never a
 * 95-step jump. The caller accumulates these deltas; handlers only ever see
 * differences, never the absolute position.
 */
function unwrapDelta(raw, lastRaw) {
    let d = raw - lastRaw;
    const half = WHEEL_STEPS_PER_TURN / 2;
    if (d > half) {
        d -= WHEEL_STEPS_PER_TURN;
    } else if (d < -half) {
        d += WHEEL_STEPS_PER_TURN;
    }
    return d;
}

/*
 * Bounded enqueue. When full the oldest event is dropped: for a live
 * control the freshest input wins, and the queue can never exceed its
 * bound no matter how long a drain is delayed.
 */
function enqueue(input, ev) {
    if (input.events.length >= MAX_PENDING_EVENTS) {
        input.events.shift();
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
 * Press began. Anchors the angle reference; emits nothing by itself — a
 * press is only classified (tap vs hold) by its duration, at threshold
 * crossing or at release. A second press while one is down is ignored:
 * single-touch transport, no multi-touch opinions.
 */
export function pointerDown(input, x, y, nowMs) {
    if (input.pressed) {
        return;
    }
    input.pressed = true;
    input.downMs = nowMs | 0;
    input.heldFired = false;
    const raw = angleToRawStep(x, y);
    input.haveAnchor = raw !== null;
    input.lastRaw = raw === null ? 0 : raw;
}

/*
 * Press moved. Angular motion becomes signed integer step deltas on the 96
 * grid; sub-step jitter (delta 0) emits nothing. Motion never cancels a
 * pending hold classification — duration alone decides tap vs hold, and any
 * richer meaning is the sketch's call. Moves with no press down (hover)
 * are ignored.
 */
export function pointerMove(input, x, y, nowMs) {
    if (!input.pressed) {
        return;
    }
    maybeFireHold(input, nowMs);
    const raw = angleToRawStep(x, y);
    if (raw === null) {
        return;
    }
    if (!input.haveAnchor) {
        input.haveAnchor = true;
        input.lastRaw = raw;
        return;
    }
    const d = unwrapDelta(raw, input.lastRaw);
    input.lastRaw = raw;
    if (d !== 0 && Math.abs(d) >= ROTATION_MIN_STEPS) {
        enqueue(input, { type: 'rotate', steps: d | 0 });
    }
}

/*
 * Press released. If the hold already fired while held, the release is
 * silent; otherwise duration decides: at or past the threshold is a hold,
 * before it is a tap. A release with no press down is ignored.
 */
export function pointerUp(input, nowMs) {
    if (!input.pressed) {
        return;
    }
    input.pressed = false;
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
