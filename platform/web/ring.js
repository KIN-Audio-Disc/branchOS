/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * ring.js — KIN Touch Ring electrode geometry. Pure and DOM-free: no imports,
 * no browser globals. Ported from
 * apps/store/src/lib/ring/geometry.ts in the WEBSITE repo (the algorithm's
 * only home); the maths is unchanged, only the language moved.
 *
 * The ring is 4 identical fang electrodes. Each fang spans a rim quadrant at
 * full width and tapers along an Archimedean spiral channel — rim notch at
 * cardinal c, diving to the central hole one sweep back — to a pointed tip
 * hugging the hole. The isolation gap is a round-joined background stroke
 * over every fang outline (two passes: all fills, then all strokes), so each
 * boundary lands exactly half a gap per side — rim notches, spiral channels
 * and hole scallops all come out uniform, order-independently.
 */

/** Hole radius / outer radius, measured ~= 250/399. */
export const MEASURED_HOLE_RATIO = 250 / 399;

/** Isolation gap / pattern diameter, measured ~= 2%. */
export const MEASURED_GAP_RATIO = 0.02;

/** Channel dive per fang, as used by the /kin emulator (RING_SWEEP = 90). */
export const RING_SWEEP_DEG = 90;

/** Four fangs, 90 degrees apart. */
export const RING_FANG_COUNT = 4;

/*
 * Sizing against the display (KIN_SPEC: "centered aperture, hole 0.627 of
 * the ring, emulator canvas 0.596"): the 240 px display is 0.596 of the
 * ring's outer diameter, and the hole is 0.627 of the outer diameter. The
 * hole is slightly larger than the display, so the ring sits just outside
 * the aperture as it does physically. 250/399 (= 0.6266) agrees with 0.627.
 */
export const DISPLAY_TO_RING_OD = 0.596;
export const RING_HOLE_TO_OD = 0.627;

export function polar(cx, cy, r, deg) {
    const a = (deg * Math.PI) / 180;
    return [cx + r * Math.cos(a), cy + r * Math.sin(a)];
}

/*
 * Spiral channel centreline for the notch at cDeg: rim (plus breakthrough
 * overshoot on the stroke pass) diving to the hole one sweep back.
 */
export function channelSamples(cx, cy, cDeg, sweepDeg, ro, rh, over) {
    const N = 48;
    const pts = [];
    for (let i = 0; i <= N; i++) {
        const t = i / N;
        const r = t === 0 ? ro + over : ro - t * (ro - rh);
        pts.push(polar(cx, cy, r, cDeg - t * sweepDeg));
    }
    return pts;
}

/*
 * One fang outline: rim arc, down the next channel, hole arc back, up the
 * own channel. Arc radii are pre-compensated by half a gap so the stroke
 * pass lands the visible rim/hole exactly on ro/rh.
 */
export function fangOutline(cx, cy, cDeg, sweepDeg, ro, rh, gap, strokePass) {
    const notch = ((gap * 0.5) / ro) * (180 / Math.PI);
    const roO = ro + gap / 2;
    const rhO = rh - gap / 2;
    const over = strokePass ? gap * 1.2 : 0;
    const pts = [];
    for (let a = cDeg + notch; a <= cDeg + 90 - notch + 1e-6; a += 2) {
        pts.push(polar(cx, cy, roO, Math.min(a, cDeg + 90 - notch)));
    }
    for (const p of channelSamples(cx, cy, cDeg + 90, sweepDeg, ro, rh, over)) {
        pts.push(p);
    }
    for (let a = cDeg + 90 - sweepDeg; a >= cDeg - sweepDeg - 1e-6; a -= 2) {
        pts.push(polar(cx, cy, rhO, Math.max(a, cDeg - sweepDeg)));
    }
    const up = channelSamples(cx, cy, cDeg, sweepDeg, ro, rh, over);
    for (let i = up.length - 1; i >= 0; i--) {
        pts.push(up[i]);
    }
    return pts;
}

/** Compact SVG path data for an outline polygon (1-decimal rounding). */
export function pathFromPoints(pts) {
    const f = (n) => (Math.round(n * 10) / 10).toString();
    let d = `M${f(pts[0][0])} ${f(pts[0][1])}`;
    for (let i = 1; i < pts.length; i++) {
        d += `L${f(pts[i][0])} ${f(pts[i][1])}`;
    }
    return d + 'Z';
}

/*
 * The full ring assembly around a displayPx-wide panel: outer diameter,
 * radii and gap derived from the display size, plus the two-pass path sets
 * (all fills first, then all outline strokes) for four fangs 90 degrees
 * apart. Coordinates are in display pixels with the origin at the ring
 * centre; the caller scales by one integer factor.
 */
export function ringAssembly(displayPx = 240) {
    const od = displayPx / DISPLAY_TO_RING_OD;
    const ro = od / 2;
    const rh = (RING_HOLE_TO_OD * od) / 2;
    const gap = MEASURED_GAP_RATIO * od;
    const cx = od / 2;
    const cy = od / 2;
    const fills = [];
    const strokes = [];
    for (let k = 0; k < RING_FANG_COUNT; k++) {
        fills.push(
            pathFromPoints(fangOutline(cx, cy, k * 90, RING_SWEEP_DEG, ro, rh, gap, false))
        );
        strokes.push(
            pathFromPoints(fangOutline(cx, cy, k * 90, RING_SWEEP_DEG, ro, rh, gap, true))
        );
    }
    return { od, ro, rh, gap, cx, cy, fills, strokes, sweepDeg: RING_SWEEP_DEG };
}
