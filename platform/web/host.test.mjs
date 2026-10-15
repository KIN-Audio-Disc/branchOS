/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * host.test.mjs — correctness proof for the KIN sketch host, with no
 * browser: run `node --test platform/web/host.test.mjs` from the repo root.
 *
 * It compiles real sketches with the repo's wasm32-clang (same flags as the
 * Makefile `sketch` rule), instantiates them against the host's own
 * `player` imports, runs setup + draw, and asserts the framebuffer holds
 * the exact RGB565 pixels the sketch asked for. It also compiles probe
 * sketches exporting the optional input handlers, drives synthetic ring
 * gestures through input.js, and asserts the exact handler arguments —
 * including pre-unwrapped steps across the 0/360 seam, tap vs hold, and
 * events-before-draw ordering.
 */
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

import {
    DISPLAY_HEIGHT,
    DISPLAY_WIDTH,
    Framebuffer,
    rgb565ToRgba8888,
    rgba8888ToRgb565,
} from './raster.js';
import {
    MEASURED_GAP_RATIO,
    MEASURED_HOLE_RATIO,
    channelSamples,
    fangOutline,
    pathFromPoints,
    polar,
    ringAssembly,
} from './ring.js';
import {
    TARGET_FPS,
    attachRingInput,
    createLocalSource,
    createPlayerImports,
    drainInputEvents,
    instantiateSketch,
    resetImportWarnings,
} from './host.js';
import {
    HOLD_THRESHOLD_MS,
    MAX_PENDING_EVENTS,
    ROTATION_MIN_STEPS,
    WHEEL_STEPS_PER_TURN,
    createRingInput,
    pointerDown,
    pointerMove,
    pointerUp,
    takeEvents,
} from './input.js';

const ROOT = fileURLToPath(new URL('../..', import.meta.url));
const WASM_CC = process.env.WASM_CC || '/opt/homebrew/bin/wasm32-clang';
const TMP = fs.mkdtempSync(path.join(os.tmpdir(), 'kin-host-'));

function cc(src, out) {
    execFileSync(
        WASM_CC,
        [
            '--target=wasm32',
            '-Oz',
            '-nostdlib',
            '-Wl,--no-entry',
            '-Wl,--allow-undefined',
            '-Iplatform/wasm',
            src,
            '-o',
            out,
        ],
        { cwd: ROOT, stdio: 'pipe' }
    );
    return fs.readFileSync(out);
}

function writeTmp(name, text) {
    const p = path.join(TMP, name);
    fs.writeFileSync(p, text);
    return p;
}

test('colour conversion matches display_service rgba_to_rgb565 truncation', () => {
    assert.equal(rgba8888ToRgb565(0xff0000ff), 0xf800);
    assert.equal(rgba8888ToRgb565(0x00ff00ff), 0x07e0);
    assert.equal(rgba8888ToRgb565(0x0000ffff), 0x001f);
    assert.equal(rgba8888ToRgb565(0x10141cff), 0x10a3);
    // Alpha is dropped; a negative i32 view of the same word converts alike.
    assert.equal(rgba8888ToRgb565(0xff000000), rgba8888ToRgb565(0xff0000ff));
    assert.equal(rgba8888ToRgb565(-1), 0xffff);
    assert.deepEqual(rgb565ToRgba8888(0xf800), [255, 0, 0, 255]);
    assert.deepEqual(rgb565ToRgba8888(0x07e0), [0, 255, 0, 255]);
    assert.deepEqual(rgb565ToRgba8888(0x0000), [0, 0, 0, 255]);
    assert.equal(TARGET_FPS, 30);
});

test('fill_rect clips like the device and ignores empty rects', () => {
    const fb = new Framebuffer();
    const red = rgba8888ToRgb565(0xff0000ff);
    fb.fill_rect(-5, -5, 10, 10, 0xff0000ff);
    assert.equal(fb.at(0, 0), red);
    assert.equal(fb.at(4, 4), red);
    assert.equal(fb.at(5, 5), 0);
    assert.equal(fb.at(0, 5), 0);
    fb.fill_rect(0, 0, 0, 10, 0xff0000ff);
    fb.fill_rect(0, 0, 10, -1, 0xff0000ff);
    fb.fill_rect(300, 300, 10, 10, 0xff0000ff);
    assert.equal(fb.at(9, 9), 0);
});

test('circle is a filled integer rasterisation, no anti-aliasing', () => {
    const fb = new Framebuffer();
    const green = rgba8888ToRgb565(0x00ff00ff);
    fb.circle(20, 20, 3, 0x00ff00ff);
    // Centre row span is cx +/- 3 (3^2 <= 9); one step out is outside.
    assert.equal(fb.at(20, 20), green);
    assert.equal(fb.at(17, 20), green);
    assert.equal(fb.at(23, 20), green);
    assert.equal(fb.at(16, 20), 0);
    assert.equal(fb.at(24, 20), 0);
    // Diagonal (2,2): 4 + 4 <= 9 inside; (3,1): 9 + 1 > 9 outside.
    assert.equal(fb.at(22, 22), green);
    assert.equal(fb.at(23, 21), 0);
    // Degenerate radii paint nothing.
    fb.circle(100, 100, 0, 0x00ff00ff);
    fb.circle(100, 100, -4, 0x00ff00ff);
    assert.equal(fb.at(100, 100), 0);
});

test('probe sketch: setup+draw through the host imports paints exact pixels', async () => {
    const src = writeTmp(
        'probe.c',
        `#include <stdint.h>
#include "player_api.h"
__attribute__((export_name("setup"))) void setup(void) { player_log_i32(7); }
__attribute__((export_name("draw"))) void draw(uint32_t elapsed_ms) {
    (void)elapsed_ms;
    player_clear(0x000000FFU);
    player_fill_rect(10, 20, 30, 40, 0xFF0000FFU);
    player_circle(200, 200, 10, 0x00FF00FFU);
}
`
    );
    const bytes = cc(src, path.join(TMP, 'probe.wasm'));

    const imported = WebAssembly.Module.imports(new WebAssembly.Module(bytes)).map(
        (i) => `${i.module}.${i.name}`
    );
    for (const want of ['player.clear', 'player.fill_rect', 'player.circle', 'player.log_i32']) {
        assert.ok(imported.includes(want), `sketch imports ${want}`);
    }

    const fb = new Framebuffer();
    const logs = [];
    const instance = await instantiateSketch(bytes, createPlayerImports(fb, { onLog: (v) => logs.push(v) }));
    assert.deepEqual(logs, [7]);
    instance.exports.draw(16);

    const red = rgba8888ToRgb565(0xff0000ff);
    const green = rgba8888ToRgb565(0x00ff00ff);
    assert.equal(fb.at(0, 0), 0);
    assert.equal(fb.at(10, 20), red);
    assert.equal(fb.at(39, 59), red);
    assert.equal(fb.at(9, 20), 0);
    assert.equal(fb.at(40, 20), 0);
    assert.equal(fb.at(200, 200), green);
    assert.equal(fb.at(200, 210), green);
    assert.equal(fb.at(200, 211), 0);
    assert.equal(fb.at(211, 200), 0);
});

test('text/blit are warn-once local no-ops that leave pixels alone', async () => {
    resetImportWarnings();
    const warnings = [];
    const orig = console.warn;
    console.warn = (m) => warnings.push(String(m));
    try {
        const bytes = cc(
            path.join(ROOT, 'sketches/starter/sketch.c'),
            path.join(TMP, 'starter-warn.wasm')
        );
        const fb = new Framebuffer();
        const imports = createPlayerImports(fb);
        const before = fb.at(50, 50);
        imports.player.text(1, 2, 3, 4, 5, 0, 0);
        imports.player.text(1, 2, 3, 4, 5, 0, 0);
        imports.player.blit(1, 2, 3, 4, 5, 6);
        imports.player.blit(1, 2, 3, 4, 5, 6);
        assert.equal(fb.at(50, 50), before);
        assert.equal(warnings.length, 2);
        assert.match(warnings[0], /viewer/);
        assert.match(warnings[1], /viewer/);
        await instantiateSketch(bytes, imports);
    } finally {
        console.warn = orig;
    }
});

test('blank sketch builds, instantiates, and paints nothing', async () => {
    const bytes = cc(
        path.join(ROOT, 'sketches/blank/sketch.c'),
        path.join(TMP, 'blank.wasm')
    );
    const fb = new Framebuffer();
    const instance = await instantiateSketch(bytes, createPlayerImports(fb));
    assert.equal(typeof instance.exports.setup, 'function');
    instance.exports.draw(0);
    instance.exports.draw(1000);
    assert.ok(fb.pixels.every((px) => px === 0), 'no auto-clear, no paint: all zero');
});

test('starter sketch builds and instantiates against the host imports', async () => {
    const bytes = cc(
        path.join(ROOT, 'sketches/starter/sketch.c'),
        path.join(TMP, 'starter.wasm')
    );
    const imported = WebAssembly.Module.imports(new WebAssembly.Module(bytes)).map(
        (i) => `${i.module}.${i.name}`
    );
    assert.ok(imported.includes('player.clear'));
    assert.ok(imported.includes('player.fill_rect'));
    for (const name of imported) {
        assert.match(name, /^player\.(clear|fill_rect|circle|text|blit|log_i32)$/);
    }
    const fb = new Framebuffer();
    const instance = await instantiateSketch(bytes, createPlayerImports(fb));
    instance.exports.draw(0);
    // setup() ran at instantiate: x = 12, so the rect sits at (12, 88).
    assert.equal(fb.at(12, 88), rgba8888ToRgb565(0x36d6ffff));
    assert.equal(fb.at(0, 0), rgba8888ToRgb565(0x10141cff));
    assert.ok(fb.pixels.some((px) => px !== 0));
});

test('module without draw is rejected, like the device loader', async () => {
    const src = writeTmp(
        'nodraw.c',
        `__attribute__((export_name("setup"))) void setup(void) {}\n`
    );
    const bytes = cc(src, path.join(TMP, 'nodraw.wasm'));
    const fb = new Framebuffer();
    await assert.rejects(instantiateSketch(bytes, createPlayerImports(fb)), /draw/);
});

test('frame-source seam: local source ticks draw with the elapsed time', () => {
    const seen = [];
    const instance = { exports: { draw: (ms) => seen.push(ms) } };
    const source = createLocalSource(instance);
    assert.equal(source.kind, 'local-sketch');
    source.tick(41);
    source.tick(41.9);
    assert.deepEqual(seen, [41, 41]);
});

test('ring geometry port matches the measured constants and sizing', () => {
    assert.equal(MEASURED_HOLE_RATIO, 250 / 399);
    assert.equal(MEASURED_GAP_RATIO, 0.02);
    assert.deepEqual(polar(10, 20, 5, 0), [15, 20]);
    const [px, py] = polar(0, 0, 10, 90);
    assert.ok(Math.abs(px) < 1e-9 && Math.abs(py - 10) < 1e-9);
    const ch = channelSamples(0, 0, 0, 90, 100, 60, 0);
    assert.equal(ch.length, 49);
    const gap = MEASURED_GAP_RATIO * 200;
    const fill = pathFromPoints(fangOutline(100, 100, 0, 90, 100, 60, gap, false));
    const stroke = pathFromPoints(fangOutline(100, 100, 0, 90, 100, 60, gap, true));
    assert.ok(fill.startsWith('M') && fill.endsWith('Z') && fill.includes('L'));
    assert.notEqual(fill, stroke);
    assert.equal(
        pathFromPoints(fangOutline(100, 100, 0, 90, 100, 60, gap, false)),
        fill
    );
    const asm = ringAssembly(240);
    assert.ok(Math.abs(asm.od - 240 / 0.596) < 1e-9);
    assert.ok(Math.abs(2 * asm.rh - 0.627 * asm.od) < 1e-9);
    assert.ok(Math.abs(asm.gap - 0.02 * asm.od) < 1e-9);
    assert.equal(asm.fills.length, 4);
    assert.equal(asm.strokes.length, 4);
    assert.equal(DISPLAY_WIDTH, 240);
    assert.equal(DISPLAY_HEIGHT, 240);
});

/*
 * Ring input: the probe sketch below exports the optional input handlers
 * and funnels everything through player_log_i32 with distinct codes, so
 * the host's onLog hook records the exact handler arguments in call order:
 * 1000+steps for on_rotate, 2000 for on_tap, 3000 for on_hold, 4000 for
 * draw. Compiling it also proves the PLAYER_EXPORT helper in
 * platform/wasm/player_api.h declares working export attributes.
 */
async function buildInputProbe(tag) {
    const src = writeTmp(
        `${tag}.c`,
        `#include <stdint.h>\n` +
            `#include "player_api.h"\n` +
            `PLAYER_EXPORT("on_rotate") void on_rotate(int32_t steps) { player_log_i32(1000 + steps); }\n` +
            `PLAYER_EXPORT("on_tap") void on_tap(void) { player_log_i32(2000); }\n` +
            `PLAYER_EXPORT("on_hold") void on_hold(void) { player_log_i32(3000); }\n` +
            `__attribute__((export_name("draw"))) void draw(uint32_t elapsed_ms) {\n` +
            `    (void)elapsed_ms;\n` +
            `    player_log_i32(4000);\n` +
            `}\n`
    );
    const bytes = cc(src, path.join(TMP, `${tag}.wasm`));
    const fb = new Framebuffer();
    const logs = [];
    const instance = await instantiateSketch(
        bytes,
        createPlayerImports(fb, { onLog: (v) => logs.push(v) })
    );
    return { bytes, fb, logs, instance };
}

/*
 * Integer point on the ring at deg clockwise from 12 o'clock, in the
 * input.js coordinate frame (integers relative to the ring centre).
 */
function ringPoint(deg, r = 100) {
    const a = (deg * Math.PI) / 180;
    return [Math.round(r * Math.sin(a)), Math.round(-r * Math.cos(a))];
}

test('input thresholds are named constants with device-grid values', () => {
    assert.equal(WHEEL_STEPS_PER_TURN, 96);
    assert.equal(HOLD_THRESHOLD_MS, 500);
    assert.equal(ROTATION_MIN_STEPS, 1);
    assert.equal(MAX_PENDING_EVENTS, 64);
});

test('input: rotation arrives as signed integer steps, pre-unwrapped across the seam', async () => {
    const { instance, logs } = await buildInputProbe('input-rotate');
    const input = createRingInput();
    // Anchor just before 12 o'clock, then walk clockwise across the seam in
    // ~one-step increments: raw steps 93 -> 94 -> 95 -> 0 -> 1.
    const [x0, y0] = ringPoint(350);
    pointerDown(input, x0, y0, 0);
    assert.deepEqual(takeEvents(input, 0), [], 'press alone emits nothing');
    for (const deg of [353.75, 357.5, 361.25, 365]) {
        const [x, y] = ringPoint(deg);
        pointerMove(input, x, y, 10);
    }
    const drained = drainInputEvents(input, instance.exports, 10);
    assert.equal(drained, 4);
    assert.deepEqual(logs, [1001, 1001, 1001, 1001]);
    // One step back counter-clockwise is a signed -1, not a +95 jump.
    const [xb, yb] = ringPoint(361.25);
    pointerMove(input, xb, yb, 20);
    drainInputEvents(input, instance.exports, 20);
    assert.deepEqual(logs, [1001, 1001, 1001, 1001, 999]);
    pointerUp(input, 30);
});

test('input: multi-step sweep arrives as one signed event', async () => {
    const { instance, logs } = await buildInputProbe('input-sweep');
    const input = createRingInput();
    const [x0, y0] = ringPoint(0);
    pointerDown(input, x0, y0, 0);
    // A quarter turn clockwise in a single move: 0 -> 24 steps.
    const [x1, y1] = ringPoint(90);
    pointerMove(input, x1, y1, 10);
    pointerUp(input, 20);
    drainInputEvents(input, instance.exports, 20);
    // +24 for the sweep, then the short press classifies as a tap.
    assert.deepEqual(logs, [1024, 2000]);
});

test('input: press released before the threshold is a tap', async () => {
    const { instance, logs } = await buildInputProbe('input-tap');
    const input = createRingInput();
    const [x, y] = ringPoint(0);
    pointerDown(input, x, y, 1000);
    pointerUp(input, 1000 + HOLD_THRESHOLD_MS - 100);
    assert.equal(drainInputEvents(input, instance.exports, 1100), 1);
    assert.deepEqual(logs, [2000]);
});

test('input: press released at/past the threshold is a hold', async () => {
    const { instance, logs } = await buildInputProbe('input-hold');
    const input = createRingInput();
    const [x, y] = ringPoint(180);
    pointerDown(input, x, y, 2000);
    pointerUp(input, 2000 + HOLD_THRESHOLD_MS + 200);
    assert.equal(drainInputEvents(input, instance.exports, 2800), 1);
    assert.deepEqual(logs, [3000]);
});

test('input: a motionless hold fires on the next drain, exactly once', async () => {
    const { instance, logs } = await buildInputProbe('input-held');
    const input = createRingInput();
    const [x, y] = ringPoint(45);
    pointerDown(input, x, y, 0);
    // Still held, threshold crossed: the drain itself reports the hold.
    assert.equal(drainInputEvents(input, instance.exports, HOLD_THRESHOLD_MS + 50), 1);
    assert.deepEqual(logs, [3000]);
    // The later release is silent: a hold is never reported twice.
    pointerUp(input, HOLD_THRESHOLD_MS + 100);
    assert.equal(drainInputEvents(input, instance.exports, HOLD_THRESHOLD_MS + 100), 0);
    assert.deepEqual(logs, [3000]);
});

test('input: events drain in order immediately before draw', async () => {
    const { instance, logs } = await buildInputProbe('input-order');
    const input = createRingInput();
    const source = createLocalSource(instance, input);
    const [x0, y0] = ringPoint(0);
    pointerDown(input, x0, y0, 0);
    const [x1, y1] = ringPoint(7.5);
    pointerMove(input, x1, y1, 10);
    pointerUp(input, 100);
    source.tick(500);
    // Rotate (+2), then tap, then draw — drain-events-then-draw.
    assert.deepEqual(logs, [1002, 2000, 4000]);
});

test('input: a draw-only sketch with no handlers still loads and runs', async () => {
    const bytes = cc(path.join(ROOT, 'sketches/blank/sketch.c'), path.join(TMP, 'blank-input.wasm'));
    const fb = new Framebuffer();
    const instance = await instantiateSketch(bytes, createPlayerImports(fb));
    assert.equal(instance.exports.on_rotate, undefined);
    assert.equal(instance.exports.on_tap, undefined);
    assert.equal(instance.exports.on_hold, undefined);
    // Draining real gestures into no exports drops them without throwing.
    const input = createRingInput();
    const [x0, y0] = ringPoint(0);
    pointerDown(input, x0, y0, 0);
    const [x1, y1] = ringPoint(30);
    pointerMove(input, x1, y1, 10);
    pointerUp(input, 20);
    const source = createLocalSource(instance, input);
    source.tick(100);
    source.tick(200);
    assert.ok(fb.pixels.every((px) => px === 0), 'no handlers, no paint: all zero');
    // Draining against a bare object (no exports at all) is equally silent.
    const input2 = createRingInput();
    pointerDown(input2, x0, y0, 0);
    pointerUp(input2, 10);
    assert.equal(drainInputEvents(input2, {}, 10), 1);
});

test('input: the event queue is bounded and keeps the freshest events', () => {
    const input = createRingInput();
    const [xa, ya] = ringPoint(0);
    const [xb, yb] = ringPoint(3.75);
    pointerDown(input, xa, ya, 0);
    // 200 alternating single-step moves: every one is a nonzero delta.
    for (let i = 0; i < 200; i++) {
        const [x, y] = i % 2 === 0 ? [xb, yb] : [xa, ya];
        pointerMove(input, x, y, i + 1);
    }
    const evs = takeEvents(input, 201);
    assert.equal(evs.length, MAX_PENDING_EVENTS);
    assert.ok(evs.every((ev) => ev.type === 'rotate' && Number.isInteger(ev.steps)));
    // Freshest wins: 200 moves ending on an odd index, so the tail is +1, -1, +1, -1.
    assert.deepEqual(
        evs.slice(-4).map((ev) => ev.steps),
        [1, -1, 1, -1]
    );
    assert.deepEqual(takeEvents(input, 202), [], 'take clears the queue');
});

test('input: hover without press, stray releases and second fingers are ignored', () => {
    const input = createRingInput();
    const [x0, y0] = ringPoint(0);
    const [x1, y1] = ringPoint(30);
    pointerMove(input, x1, y1, 1);
    pointerUp(input, 2);
    assert.deepEqual(takeEvents(input, 3), []);
    pointerDown(input, x0, y0, 10);
    pointerDown(input, x1, y1, 11);
    pointerMove(input, x1, y1, 12);
    pointerUp(input, 20);
    // The second-finger down was ignored: one rotate from the real press,
    // then its short duration classifies as a tap.
    assert.deepEqual(takeEvents(input, 20), [
        { type: 'rotate', steps: 8 },
        { type: 'tap' },
    ]);
});

test('input: ring element listeners feed the state machine (no browser)', () => {
    const seen = {};
    const fakeEl = {
        addEventListener(type, fn) {
            (seen[type] ??= []).push(fn);
        },
        // 200x200 box centred on (100, 100).
        getBoundingClientRect() {
            return { left: 0, top: 0, width: 200, height: 200 };
        },
    };
    const input = createRingInput();
    let now = 42;
    attachRingInput(fakeEl, input, () => now);
    assert.deepEqual(Object.keys(seen).sort(), ['pointercancel', 'pointerdown', 'pointermove', 'pointerup']);
    // Press at top centre of the box = 12 o'clock on the ring.
    seen.pointerdown[0]({ clientX: 100, clientY: 0 });
    // A small clockwise slide: still before the hold threshold.
    seen.pointermove[0]({ clientX: 107, clientY: 0 });
    seen.pointerup[0]({});
    const evs = takeEvents(input, now);
    assert.equal(evs.length, 2);
    assert.equal(evs[0].type, 'rotate');
    assert.ok(Number.isInteger(evs[0].steps) && evs[0].steps > 0);
    assert.deepEqual(evs[1], { type: 'tap' });
    // pointercancel releases like pointerup.
    now = 1000;
    seen.pointerdown[0]({ clientX: 100, clientY: 0 });
    seen.pointercancel[0]({});
    assert.deepEqual(takeEvents(input, 1000), [{ type: 'tap' }]);
});
