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
    MAX_FRAME_ERRORS,
    TARGET_FPS,
    attachRingInput,
    createFrameRunner,
    createLocalSource,
    createPlayerImports,
    drainInputEvents,
    instantiateSketch,
    resetImportWarnings,
} from './host.js';
import {
    HOLD_THRESHOLD_MS,
    MAX_PENDING_EVENTS,
    RING_INNER_R,
    RING_OUTER_R,
    ROTATION_MIN_STEPS,
    STALL_GAP_MS,
    WHEEL_STEPS_PER_TURN,
    createRingInput,
    pointerDown,
    pointerMove,
    pointerUp,
    takeEvents,
} from './input.js';
import { isInsideRoot, resolveRequestPath, resolvesOutsideRoot } from './serve.mjs';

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

test('text is a warn-once local no-op; blit of an unknown id draws nothing silently', async () => {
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
        // No resource 5: draws nothing — no fault, and not even one warning.
        imports.player.blit(1, 2, 3, 4, 5, 6);
        imports.player.blit(1, 2, 3, 4, 5, 6);
        assert.equal(fb.at(50, 50), before);
        assert.equal(warnings.length, 1);
        assert.match(warnings[0], /viewer/);
        await instantiateSketch(bytes, imports);
    } finally {
        console.warn = orig;
    }
});

/*
 * Registered resources: the probe sketches below register a 2x2 rgb565
 * image (red, green, blue, white) as id 7 in setup() — where the starter
 * sketch registers too, so this also proves instantiateSketch binds guest
 * memory before setup runs — and draw() issues the blit under test. Pixels
 * are asserted exactly, in RGB565, against the device's own blend equation.
 */
async function buildBlitProbe(tag, drawBody) {
    const src = writeTmp(
        `${tag}.c`,
        `#include <stdint.h>\n` +
            `#include "player_api.h"\n` +
            `static uint16_t img[4] = { 0xF800, 0x07E0, 0x001F, 0xFFFF };\n` +
            `static player_resource_lod_t lods[1];\n` +
            `__attribute__((export_name("setup"))) void setup(void) {\n` +
            `    lods[0].width = 2;\n` +
            `    lods[0].height = 2;\n` +
            `    lods[0].offset = (uint32_t)(uintptr_t)img;\n` +
            `    lods[0].length = (int32_t)sizeof(img);\n` +
            `    player_resource_register(7, 0, 0, 1, lods);\n` +
            `}\n` +
            `__attribute__((export_name("draw"))) void draw(uint32_t elapsed_ms) {\n` +
            `    (void)elapsed_ms;\n` +
            drawBody +
            `}\n`
    );
    const bytes = cc(src, path.join(TMP, `${tag}.wasm`));
    const fb = new Framebuffer();
    const instance = await instantiateSketch(bytes, createPlayerImports(fb));
    return { fb, instance };
}

test('resource: rgb565 registers from guest memory and blits 1:1 with exact pixels', async () => {
    const { fb, instance } = await buildBlitProbe(
        'blit-1x1',
        `    player_clear(0x000000FFU);\n` + `    player_blit(10, 10, 2, 2, 7, 255);\n`
    );
    instance.exports.draw(0);
    assert.equal(fb.at(10, 10), 0xf800);
    assert.equal(fb.at(11, 10), 0x07e0);
    assert.equal(fb.at(10, 11), 0x001f);
    assert.equal(fb.at(11, 11), 0xffff);
    // Untouched surroundings: the blit wrote exactly its rect.
    assert.equal(fb.at(9, 10), 0);
    assert.equal(fb.at(12, 10), 0);
    assert.equal(fb.at(10, 9), 0);
    assert.equal(fb.at(10, 12), 0);
    assert.equal(fb.at(0, 0), 0);
});

test('resource: scaled blit is nearest-neighbour (each source pixel becomes a 2x2 block)', async () => {
    const { fb, instance } = await buildBlitProbe(
        'blit-2x',
        `    player_clear(0x000000FFU);\n` + `    player_blit(20, 20, 4, 4, 7, 255);\n`
    );
    instance.exports.draw(0);
    for (let dy = 0; dy < 4; dy++) {
        for (let dx = 0; dx < 4; dx++) {
            const sx = dx >> 1;
            const sy = dy >> 1;
            const want = [0xf800, 0x07e0, 0x001f, 0xffff][sy * 2 + sx];
            assert.equal(fb.at(20 + dx, 20 + dy), want, `pixel (${dx},${dy})`);
        }
    }
    assert.equal(fb.at(19, 20), 0);
    assert.equal(fb.at(24, 20), 0);
});

test('resource: alpha blends per channel in RGB565 space', async () => {
    const { fb, instance } = await buildBlitProbe(
        'blit-alpha',
        `    player_clear(0x0000FFFFU);\n` + `    player_blit(10, 10, 2, 2, 7, 128);\n`
    );
    instance.exports.draw(0);
    // dst = (src*128 + blue*127) / 255 per 5/6/5 channel, truncated:
    // red   (31,0,0)   -> (15,0,15)   = 0x780F  (3968/255=15, 3937/255=15)
    // green (0,63,0)   -> (0,31,15)   = 0x03EF  (8064/255=31)
    // blue  over blue  -> unchanged   = 0x001F
    // white (31,63,31) -> (15,31,31)  = 0x7BFF
    assert.equal(fb.at(10, 10), 0x780f);
    assert.equal(fb.at(11, 10), 0x03ef);
    assert.equal(fb.at(10, 11), 0x001f);
    assert.equal(fb.at(11, 11), 0x7bff);
    assert.equal(fb.at(0, 0), 0x001f, 'background untouched outside the rect');
});

test('resource: rgb565a samples the per-pixel alpha plane', async () => {
    const src = writeTmp(
        'blit-a.c',
        `#include <stdint.h>\n` +
            `#include "player_api.h"\n` +
            `static uint8_t payload[12];\n` +
            `static player_resource_lod_t lods[1];\n` +
            `__attribute__((export_name("setup"))) void setup(void) {\n` +
            `    const uint16_t px[4] = { 0xF800, 0x07E0, 0x001F, 0xFFFF };\n` +
            `    const uint8_t pa[4] = { 255, 0, 128, 255 };\n` +
            `    int i;\n` +
            `    for (i = 0; i < 4; i++) {\n` +
            `        payload[2 * i] = (uint8_t)(px[i] & 0xFFU);\n` +
            `        payload[2 * i + 1] = (uint8_t)(px[i] >> 8);\n` +
            `        payload[8 + i] = pa[i];\n` +
            `    }\n` +
            `    lods[0].width = 2;\n` +
            `    lods[0].height = 2;\n` +
            `    lods[0].offset = (uint32_t)(uintptr_t)payload;\n` +
            `    lods[0].length = (int32_t)sizeof(payload);\n` +
            `    player_resource_register(9, 0, 1, 1, lods);\n` +
            `}\n` +
            `__attribute__((export_name("draw"))) void draw(uint32_t elapsed_ms) {\n` +
            `    (void)elapsed_ms;\n` +
            `    player_clear(0x000000FFU);\n` +
            `    player_blit(10, 10, 2, 2, 9, 255);\n` +
            `}\n`
    );
    const bytes = cc(src, path.join(TMP, 'blit-a.wasm'));
    const fb = new Framebuffer();
    const instance = await instantiateSketch(bytes, createPlayerImports(fb));
    instance.exports.draw(0);
    assert.equal(fb.at(10, 10), 0xf800, 'plane 255 replaces');
    assert.equal(fb.at(11, 10), 0, 'plane 0 skips');
    // plane 128 over black: b = (31*128 + 0)/255 = 3968/255 = 15.
    assert.equal(fb.at(10, 11), 0x000f);
    assert.equal(fb.at(11, 11), 0xffff, 'plane 255 replaces');
});

test('resource: an out-of-range LOD refuses the whole registration', async () => {
    const src = writeTmp(
        'blit-oob.c',
        `#include <stdint.h>\n` +
            `#include "player_api.h"\n` +
            `static uint16_t img[4] = { 0xF800, 0x07E0, 0x001F, 0xFFFF };\n` +
            `static player_resource_lod_t lods_good[1];\n` +
            `static player_resource_lod_t lods_mixed[2];\n` +
            `static int n = 0;\n` +
            `static void describe_mixed(void) {\n` +
            `    lods_mixed[0].width = 2;\n` +
            `    lods_mixed[0].height = 2;\n` +
            `    lods_mixed[0].offset = (uint32_t)(uintptr_t)img;\n` +
            `    lods_mixed[0].length = (int32_t)sizeof(img);\n` +
            `    lods_mixed[1].width = 2;\n` +
            `    lods_mixed[1].height = 2;\n` +
            `    lods_mixed[1].offset = (uint32_t)0x70000000U;\n` +
            `    lods_mixed[1].length = 8;\n` +
            `}\n` +
            `__attribute__((export_name("setup"))) void setup(void) {\n` +
            `    lods_good[0].width = 2;\n` +
            `    lods_good[0].height = 2;\n` +
            `    lods_good[0].offset = (uint32_t)(uintptr_t)img;\n` +
            `    lods_good[0].length = (int32_t)sizeof(img);\n` +
            `    player_resource_register(11, 0, 0, 1, lods_good);\n` +
            `    describe_mixed();\n` +
            `    player_resource_register(12, 0, 0, 2, lods_mixed);\n` +
            `}\n` +
            `__attribute__((export_name("draw"))) void draw(uint32_t elapsed_ms) {\n` +
            `    (void)elapsed_ms;\n` +
            `    player_clear(0x000000FFU);\n` +
            `    if (n == 1) {\n` +
            `        player_resource_register(11, 0, 0, 2, lods_mixed);\n` +
            `    }\n` +
            `    player_blit(10, 10, 2, 2, 11, 255);\n` +
            `    player_blit(30, 30, 2, 2, 12, 255);\n` +
            `    n++;\n` +
            `}\n`
    );
    const bytes = cc(src, path.join(TMP, 'blit-oob.wasm'));
    const fb = new Framebuffer();
    const instance = await instantiateSketch(bytes, createPlayerImports(fb));
    // Registration must not trap. LOD 1's range is outside guest memory, so
    // any chain containing it is rejected whole — valid LOD 0 included —
    // rather than half-taken, and a previous registration stays drawable.
    instance.exports.draw(0);
    assert.equal(fb.at(10, 10), 0xf800, 'good id draws before the bad re-register');
    assert.equal(fb.at(11, 11), 0xffff);
    assert.equal(fb.at(30, 30), 0, 'bad first registration draws nothing');
    assert.equal(fb.at(31, 31), 0);
    instance.exports.draw(1);
    assert.equal(fb.at(10, 10), 0xf800, 'refused re-register leaves the old image intact');
    assert.equal(fb.at(11, 10), 0x07e0);
    assert.equal(fb.at(10, 11), 0x001f);
    assert.equal(fb.at(11, 11), 0xffff);
    assert.equal(fb.at(30, 30), 0);
});

test('resource: blit of an unknown id draws nothing and never throws', async () => {
    const { fb, instance } = await buildBlitProbe(
        'blit-unknown',
        `    player_clear(0xFF0000FFU);\n` +
            `    player_blit(0, 0, 10, 10, 99, 255);\n` +
            `    player_blit(-50, -50, 300, 300, 99, 0);\n` +
            `    player_blit(0, 0, 0, 10, 99, 255);\n`
    );
    // Reset after the build: the warn-once flags are module-global, so
    // without this an earlier test's warning would mask one emitted here.
    resetImportWarnings();
    const warnings = [];
    const orig = console.warn;
    console.warn = (m) => warnings.push(String(m));
    try {
        instance.exports.draw(0);
    } finally {
        console.warn = orig;
    }
    const red = rgba8888ToRgb565(0xff0000ff);
    assert.equal(fb.at(0, 0), red);
    assert.equal(fb.at(9, 9), red);
    assert.deepEqual(warnings, [], 'unknown ids are silent, not even warn-once');
});

test('resource: jpeg warns exactly once naming the limitation and draws nothing', async () => {
    resetImportWarnings();
    const warnings = [];
    const orig = console.warn;
    console.warn = (m) => warnings.push(String(m));
    try {
        const src = writeTmp(
            'blit-jpeg.c',
            `#include <stdint.h>\n` +
                `#include "player_api.h"\n` +
                `static uint8_t payload[8] = { 0xFF, 0xD8, 0xFF, 0xD9, 0, 0, 0, 0 };\n` +
                `static player_resource_lod_t lods[1];\n` +
                `__attribute__((export_name("setup"))) void setup(void) {\n` +
                `    lods[0].width = 2;\n` +
                `    lods[0].height = 2;\n` +
                `    lods[0].offset = (uint32_t)(uintptr_t)payload;\n` +
                `    lods[0].length = (int32_t)sizeof(payload);\n` +
                `    player_resource_register(13, 0, 2, 1, lods);\n` +
                `    player_resource_register(13, 0, 2, 1, lods);\n` +
                `}\n` +
                `__attribute__((export_name("draw"))) void draw(uint32_t elapsed_ms) {\n` +
                `    (void)elapsed_ms;\n` +
                `    player_clear(0x000000FFU);\n` +
                `    player_blit(10, 10, 2, 2, 13, 255);\n` +
                `}\n`
        );
        const bytes = cc(src, path.join(TMP, 'blit-jpeg.wasm'));
        const fb = new Framebuffer();
        const instance = await instantiateSketch(bytes, createPlayerImports(fb));
        instance.exports.draw(0);
        assert.equal(warnings.length, 1, 'warn once, not once per call');
        assert.match(warnings[0], /compressed resource format not decoded locally/);
        for (let dy = 0; dy < 2; dy++) {
            for (let dx = 0; dx < 2; dx++) {
                assert.equal(fb.at(10 + dx, 10 + dy), 0, 'compressed payload never draws');
            }
        }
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
        // resource_register joined the surface after the July host: the device registers
    // it (wasm_engine.c) and the starter sketch declares LOD resources with it, so
    // the host must provide it for current sketches to instantiate.
    assert.match(name, /^player\.(clear|fill_rect|circle|text|blit|resource_register|log_i32)$/);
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
    assert.equal(STALL_GAP_MS, 150);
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

/* D1 — release outside the ring element must not wedge input. */
test('D1: window-level release ends the press; later presses still work', () => {
    const seenEl = {};
    const fakeEl = {
        setPointerCapture(id) {
            fakeEl.captured = id;
        },
        addEventListener(type, fn) {
            (seenEl[type] ??= []).push(fn);
        },
        removeEventListener() {},
        getBoundingClientRect() {
            return { left: 0, top: 0, width: 200, height: 200 };
        },
    };
    const seenWin = {};
    const fakeWin = {
        addEventListener(type, fn) {
            (seenWin[type] ??= []).push(fn);
        },
        removeEventListener() {},
    };
    const prevWin = globalThis.window;
    globalThis.window = fakeWin;
    try {
        const input = createRingInput();
        let now = 0;
        const detach = attachRingInput(fakeEl, input, () => now);
        // Pointer capture keeps the drag addressed to the ring mid-gesture.
        assert.ok(seenWin.pointerup && seenWin.pointerup.length >= 1, 'window release heard');
        now = 10;
        seenEl.pointerdown[0]({ clientX: 100, clientY: 0, pointerId: 9 });
        assert.equal(fakeEl.captured, 9, 'capture requested on down');
        // Release OFF the element: only the window hears it.
        now = 20;
        assert.equal(seenEl.pointerup.length, 1);
        seenWin.pointerup[0]({ pointerId: 9 });
        assert.deepEqual(takeEvents(input, now), [{ type: 'tap' }]);
        // Every later press still works (the old code wedged here: pressed
        // stayed true, so this down early-returned and nothing was queued).
        now = 30;
        seenEl.pointerdown[0]({ clientX: 100, clientY: 0, pointerId: 9 });
        seenEl.pointermove[0]({ clientX: 107, clientY: 0, pointerId: 9 });
        now = 40;
        seenWin.pointerup[0]({ pointerId: 9 });
        const evs = takeEvents(input, now);
        assert.equal(evs.length, 2);
        assert.equal(evs[0].type, 'rotate');
        assert.deepEqual(evs[1], { type: 'tap' });
        detach();
    } finally {
        if (prevWin === undefined) {
            delete globalThis.window;
        } else {
            globalThis.window = prevWin;
        }
    }
});

/* D2 — a half-turn fold (|delta| >= 48) is dropped and re-anchored. */
test('D2: ambiguous half-turn delta is never emitted as a folded value', () => {
    const input = createRingInput();
    const [x0, y0] = ringPoint(0);
    pointerDown(input, x0, y0, 0);
    // 0 -> 48 steps: exactly 180 degrees, direction-ambiguous. Old code
    // emitted { rotate, steps: 48 }; fixed code emits nothing.
    const [xh, yh] = ringPoint(180);
    pointerMove(input, xh, yh, 10);
    assert.deepEqual(takeEvents(input, 10), [], 'half-turn dropped, not folded');
    // Re-anchored: one step further is a clean +1, not a jump.
    const [x1, y1] = ringPoint(183.75);
    pointerMove(input, x1, y1, 20);
    assert.deepEqual(takeEvents(input, 20), [{ type: 'rotate', steps: 1 }]);
    pointerUp(input, 30);
    assert.deepEqual(takeEvents(input, 30), [{ type: 'tap' }]);
});

/* D2b — the stall guard. The fold is the physical reading only while samples
 * are close in time; past STALL_GAP_MS a half turn of real motion is
 * plausible, so the direction cannot be named from the samples alone. Such a
 * sample re-anchors and emits nothing. */
test('D2b: a sample after a STALL_GAP_MS stall re-anchors without emitting', () => {
    const input = createRingInput();
    const [x0, y0] = ringPoint(0);
    pointerDown(input, x0, y0, 0);
    // Normal cadence: one step at 10 ms is a clean +1.
    const [x1, y1] = ringPoint(3.75);
    pointerMove(input, x1, y1, 10);
    assert.deepEqual(takeEvents(input, 10), [{ type: 'rotate', steps: 1 }]);
    // 200 ms later — past STALL_GAP_MS (150), still short of the 500 ms hold
    // threshold — so the fold must not guess a direction here.
    const [x2, y2] = ringPoint(7.5);
    pointerMove(input, x2, y2, 210);
    assert.deepEqual(takeEvents(input, 210), [], 'stalled sample dropped, not folded');
    // Re-anchored at that sample: the next one is measured from there.
    const [x3, y3] = ringPoint(11.25);
    pointerMove(input, x3, y3, 220);
    assert.deepEqual(takeEvents(input, 220), [{ type: 'rotate', steps: 1 }]);
    pointerUp(input, 230);
});

/* D3 — the ring is an annulus: centre/outside samples reset the anchor. */
test('D3: drag through the middle cannot emit spurious rotation', () => {
    assert.ok(RING_INNER_R > 0 && RING_OUTER_R > RING_INNER_R);
    const input = createRingInput();
    const [x0, y0] = ringPoint(0);
    pointerDown(input, x0, y0, 0);
    // Straight through the singularity: centre sample rejected + anchor reset.
    pointerMove(input, 0, 0, 10);
    // Far outside the rim: likewise rejected.
    pointerMove(input, 500, 0, 20);
    // Arriving at the far side re-anchors instead of differencing across.
    const [xb, yb] = ringPoint(180);
    pointerMove(input, xb, yb, 30);
    assert.deepEqual(takeEvents(input, 30), [], 'no spurious cross-singularity jump');
    // One step on from the new anchor is a normal +1.
    const [x1, y1] = ringPoint(183.75);
    pointerMove(input, x1, y1, 40);
    assert.deepEqual(takeEvents(input, 40), [{ type: 'rotate', steps: 1 }]);
    pointerUp(input, 50);
});

/* D4 — one pointerId end to end; a second pointer is ignored. */
test('D4: interleaved second pointer cannot alter or end the press', () => {
    const input = createRingInput();
    const [x0, y0] = ringPoint(0);
    const [xB, yB] = ringPoint(90);
    const [xA, yA] = ringPoint(45);
    pointerDown(input, x0, y0, 0, 7);
    // Finger B's move folds into nothing: ignored, no event, anchor kept.
    pointerMove(input, xB, yB, 10, 8);
    assert.deepEqual(takeEvents(input, 10), [], 'other pointer move ignored');
    // Finger B's release must not end finger A's press.
    pointerUp(input, 20, 8);
    assert.deepEqual(takeEvents(input, 20), [], 'other pointer release ignored');
    assert.equal(input.pressed, true);
    // Finger A's own move is differenced against A's anchor (0 -> 12 steps),
    // not against B's position (which would read -12).
    pointerMove(input, xA, yA, 30, 7);
    assert.deepEqual(takeEvents(input, 30), [{ type: 'rotate', steps: 12 }]);
    pointerUp(input, 40, 7);
    assert.deepEqual(takeEvents(input, 40), [{ type: 'tap' }]);
});

/* D5 — huge radius is bounded; in-range spans match the circle equation. */
test('D5: circle pre-clips rows and clamps before squaring', () => {
    const fb = new Framebuffer();
    const green = 0x00ff00ff;
    fb.circle(20, 20, 3, green);
    // Pin the known r=3 spans exactly (audit-verified against the equation).
    const px = rgba8888ToRgb565(green);
    for (let row = 0; row < 240; row++) {
        for (let col = 0; col < 240; col++) {
            const want = (col - 20) * (col - 20) + (row - 20) * (row - 20) <= 9 ? px : 0;
            assert.equal(fb.at(col, row), want, `pixel (${col},${row})`);
        }
    }
    // One bad integer must not hang the tab: bounded rows, clamped radius.
    const fb2 = new Framebuffer();
    const t0 = Date.now();
    fb2.circle(120, 120, 1000000, green);
    assert.ok(Date.now() - t0 < 5000, 'huge radius returns promptly');
    assert.equal(fb2.at(120, 120), px);
    assert.equal(fb2.at(0, 0), px, 'huge centred circle covers the panel');
    // Far off-panel huge circle stays bounded and paints nothing here.
    const fb3 = new Framebuffer();
    fb3.circle(100000, 100000, 1000000, green);
    assert.ok(fb3.pixels.every((v) => v === 0));
});

/* D6 — a pending hold survives a rotation burst during a drain stall. */
test('D6: control events have priority; a hold is never evicted by rotates', () => {
    const input = createRingInput();
    const [xa, ya] = ringPoint(0);
    const [xb, yb] = ringPoint(3.75);
    pointerDown(input, xa, ya, 0);
    // Fire the hold while held (queued first), then stall the drain while a
    // fast rotation bursts 200 more events into the 64-slot queue.
    pointerMove(input, xb, yb, HOLD_THRESHOLD_MS + 10);
    for (let i = 0; i < 200; i++) {
        const [x, y] = i % 2 === 0 ? [xa, ya] : [xb, yb];
        pointerMove(input, x, y, HOLD_THRESHOLD_MS + 11 + i);
    }
    const evs = takeEvents(input, HOLD_THRESHOLD_MS + 300);
    assert.equal(evs.length, MAX_PENDING_EVENTS);
    assert.ok(
        evs.some((ev) => ev.type === 'hold'),
        'hold survived the rotation burst (old drop-oldest lost it)'
    );
});

/* D7 — separator-boundary containment, symlink refusal, quiet bad escapes. */
test('D7: sibling prefix blocked, symlinks refused, malformed escape quiet', async () => {
    const root = path.join(TMP, 'AP510DL_TEMPLATE');
    // Sibling shares the bare string prefix but is outside: the old
    // `file.startsWith(ROOT)` check passed it; the separator-boundary check
    // refuses it.
    const sibAbs = path.join(path.dirname(root), 'AP510DL_TEMPLATE-evil', 'pwn.js');
    assert.equal(sibAbs.startsWith(root), true, 'documents the old bare-prefix hole');
    assert.equal(isInsideRoot(sibAbs, root), false);
    // Direct .. escape stays blocked (twice over: normalize + relative check).
    assert.equal(isInsideRoot(path.join(root, '..', 'secret.txt'), root), false);
    assert.equal(isInsideRoot(path.join(root, 'sub', 'ok.js'), root), true);
    const ok = resolveRequestPath('/sketches/blank/sketch.wasm', root);
    assert.equal(ok.status, undefined);
    assert.equal(ok.file, path.join(root, 'sketches/blank/sketch.wasm'));
    // Malformed escape is a quiet 400, not a 500 disclosing the exception.
    const bad = resolveRequestPath('/%', root);
    assert.equal(bad.status, 400);
    assert.equal(bad.body, 'bad request');
    // A symlink inside the tree pointing outside is refused.
    const outsideDir = fs.mkdtempSync(path.join(os.tmpdir(), 'kin-out-'));
    const outsideFile = path.join(outsideDir, 'secret.txt');
    fs.writeFileSync(outsideFile, 'secret');
    const inDir = path.join(TMP, 'AP510DL_TEMPLATE', 'sub');
    fs.mkdirSync(inDir, { recursive: true });
    const link = path.join(inDir, 'link.txt');
    try {
        fs.symlinkSync(outsideFile, link);
    } catch {
        return; // No symlink privilege on this machine; path checks above still prove the fix.
    }
    assert.equal(await resolvesOutsideRoot(link, path.join(TMP, 'AP510DL_TEMPLATE')), true);
    assert.equal(
        await resolvesOutsideRoot(path.join(TMP, 'AP510DL_TEMPLATE', 'sub'), path.join(TMP, 'AP510DL_TEMPLATE')),
        false
    );
});

/* D8 — a trapping draw is caught deliberately and stops after N. */
test('D8: trapping draw reports into onError and stops after N, loop survives', () => {
    assert.equal(MAX_FRAME_ERRORS, 10);
    let calls = 0;
    let fail = true;
    const source = {
        tick(ms) {
            calls += 1;
            if (fail) {
                throw new Error(`boom ${ms}`);
            }
        },
    };
    const errors = [];
    const runner = createFrameRunner(source, { onError: (e) => errors.push(String(e.message)) });
    // A few failures: reported, loop alive, count accumulates.
    assert.equal(runner.frame(16), false);
    assert.equal(runner.frame(32), false);
    assert.equal(runner.frame(48), false);
    assert.deepEqual(errors, ['boom 16', 'boom 32', 'boom 48']);
    assert.equal(runner.consecutiveErrors, 3);
    assert.equal(runner.stopped, false);
    // A good frame resets the streak (transients never stop the host).
    fail = false;
    assert.equal(runner.frame(64), true);
    assert.equal(runner.consecutiveErrors, 0);
    // A permanently broken sketch stops after N instead of storming at 30 Hz.
    fail = true;
    for (let i = 0; i < MAX_FRAME_ERRORS; i++) {
        runner.frame(100 + i);
    }
    assert.equal(runner.stopped, true);
    const callsAtStop = calls;
    runner.frame(999);
    assert.equal(calls, callsAtStop, 'no further ticks after stop');
    assert.equal(errors.length, 3 + MAX_FRAME_ERRORS);
});
