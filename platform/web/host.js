/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * host.js — DOM glue for the KIN sketch host. Everything except the final
 * ImageData blit lives in node-testable functions:
 *
 *   createPlayerImports(fb)  build the `player` import object over a
 *                             raster.js Framebuffer (the six symbols from
 *                             src/wasm_engine.c; same module name, same
 *                             signatures, same 0xRRGGBBAA colours).
 *   instantiateSketch(bytes) fetch-free WebAssembly instantiate that
 *                             enforces the device lifecycle: `draw` is
 *                             mandatory, `setup` runs once when present.
 *   createLocalSource(inst)  the frame-source seam (see below): drive the
 *                             surface from a locally-executed sketch.
 *   drainInputEvents(input)  run the queued ring-input events into the
 *                             sketch's optional on_* exports, in order,
 *                             immediately before draw (tick model).
 *   attachRingInput(el)      DOM listeners on the ring element feeding the
 *                             input.js state machine (browser only).
 *
 * boot() wires those to a <canvas> + ring <svg>, drives `draw` on one rAF
 * gated to the panel rate, and integer-scales the assembly. It only runs in
 * a browser; importing this module in node (as host.test.mjs does) has no
 * DOM side effects.
 */

import { DISPLAY_HEIGHT, DISPLAY_WIDTH, Framebuffer } from './raster.js';
import { ringAssembly } from './ring.js';
import {
    createRingInput,
    pointerDown,
    pointerMove,
    pointerUp,
    takeEvents,
} from './input.js';

/* DISPLAY_TARGET_FPS in src/display_service.h. */
export const TARGET_FPS = 30;

let warnedText = false;
let warnedBlit = false;
let warnedResourceRegister = false;

/** Reset the text/blit/resource_register once-warnings (tests). */
export function resetImportWarnings() {
    warnedText = false;
    warnedBlit = false;
    warnedResourceRegister = false;
}

/*
 * The `player` module the device registers in wasm_engine.c: clear,
 * fill_rect and circle rasterise into the framebuffer; log_i32 prints.
 *
 * text/blit/resource_register are display-list ops whose consumer is a
 * connected viewer: per docs/KDP.md they are mirrored to clients as
 * TEXT/BLIT, and RES_DECLARE/CHUNK/COMMIT for registered resources; the
 * panel never rasterises them. That is the design, not a missing device
 * feature. In local sketch-executing mode there is no client resource
 * set — glyphs and images are their own projects — so they warn once
 * and draw nothing.
 */
export function createPlayerImports(fb, hooks = {}) {
    const onLog = hooks.onLog ?? ((v) => console.log(`[WASM] ${v}`));
    return {
        player: {
            clear(rgba) {
                fb.clear(rgba);
            },
            fill_rect(x, y, w, h, rgba) {
                fb.fill_rect(x, y, w, h, rgba);
            },
            circle(cx, cy, r, rgba) {
                fb.circle(cx, cy, r, rgba);
            },
            text() {
                if (!warnedText) {
                    warnedText = true;
                    console.warn(
                        '[kin-host] text() goes to a connected viewer (KDP TEXT); ' +
                            'no client glyph resources here, so it draws nothing locally.'
                    );
                }
            },
            blit() {
                if (!warnedBlit) {
                    warnedBlit = true;
                    console.warn(
                        '[kin-host] blit() goes to a connected viewer (KDP BLIT); ' +
                            'no client image resources here, so it draws nothing locally.'
                    );
                }
            },
            resource_register() {
                if (!warnedResourceRegister) {
                    warnedResourceRegister = true;
                    console.warn(
                        '[kin-host] resource_register() goes to a connected viewer ' +
                            '(KDP RES_DECLARE/CHUNK/COMMIT); no client resource set here, ' +
                            'so it declares nothing locally.'
                    );
                }
            },
            log_i32(v) {
                onLog(v | 0);
            },
        },
    };
}

/*
 * Instantiate a sketch module against the host imports. Rejects modules
 * without a draw export (the device rejects those at load too); calls the
 * optional setup export once before returning, like wasm_engine_reload_commit.
 */
export async function instantiateSketch(bytes, imports, { callSetup = true } = {}) {
    const { instance } = await WebAssembly.instantiate(bytes, imports);
    if (typeof instance.exports.draw !== 'function') {
        throw new Error('module must export draw(i32 elapsed_ms)');
    }
    if (callSetup && typeof instance.exports.setup === 'function') {
        instance.exports.setup();
    }
    return instance;
}

/*
 * FRAME SOURCE SEAM — one place where "where do the pixels come from" is
 * decided. The surface below (canvas + blit in boot) does not care; it just
 * runs source.tick(elapsedMs) and uploads the framebuffer.
 *
 * Today the only source is a locally-executed sketch (createLocalSource).
 * A device-driven viewer plugs in here as a second source with the same
 * shape — e.g. a KDP display-list decoder or an RGB565 framebuffer mirror
 * fed by frames arriving over a transport (USB; see platform/web/README.md)
 * — decoding each arrival into the framebuffer. No transport, socket,
 * WebUSB, or bridge lives in this file; the seam is the boundary one would
 * implement against.
 */
export function createLocalSource(instance, input = null) {
    const draw = instance.exports.draw;
    return {
        kind: 'local-sketch',
        tick(elapsedMs) {
            /*
             * The device tick model is drain-events-then-draw: pending
             * input handlers run first, in queue order, so draw always sees
             * the state the events produced. A null input keeps the old
             * draw-only behaviour.
             */
            const ms = elapsedMs | 0;
            if (input !== null && input !== undefined) {
                drainInputEvents(input, instance.exports, ms);
            }
            draw(ms);
        },
    };
}

/*
 * Run the queued ring-input events into the sketch's optional input
 * exports, in order: on_rotate(steps) for rotation, on_tap() and
 * on_hold() for press classification. Each export is resolved by name and
 * skipped when absent — the same optionality the loader gives setup — so
 * a sketch implementing none of them still loads and runs. Returns the
 * number of events drained.
 *
 * on_swipe is deliberately NOT synthesised here: the ABI reserves
 * on_swipe(int32 dx, int32 dy), but what counts as a flick and what a
 * flick means is undecided design (see README.md), and the host must not
 * invent that boundary.
 */
export function drainInputEvents(input, wasmExports, nowMs) {
    const pending = takeEvents(input, nowMs);
    for (const ev of pending) {
        if (ev.type === 'rotate' && typeof wasmExports.on_rotate === 'function') {
            wasmExports.on_rotate(ev.steps | 0);
        } else if (ev.type === 'tap' && typeof wasmExports.on_tap === 'function') {
            wasmExports.on_tap();
        } else if (ev.type === 'hold' && typeof wasmExports.on_hold === 'function') {
            wasmExports.on_hold();
        }
    }
    return pending.length;
}

/*
 * Consecutive draw failures before the frame loop stops itself. A
 * permanently trapping draw must not spam a 30 Hz exception storm into
 * the page forever; the loop reports each failure into the error element
 * and gives up after this many in a row (a later good frame resets the
 * count, so a transient glitch never stops the host).
 */
export const MAX_FRAME_ERRORS = 10;

/*
 * Deliberate per-frame resilience for a trapping draw (D8). Returns a
 * runner whose frame() runs one source tick and reports failures via
 * onError instead of throwing; after MAX_FRAME_ERRORS consecutive
 * failures it latches stopped so the caller can stand down. node tests
 * drive this directly with a throwing source.
 */
export function createFrameRunner(source, { onError } = {}) {
    let consecutiveErrors = 0;
    let stopped = false;
    return {
        get stopped() {
            return stopped;
        },
        get consecutiveErrors() {
            return consecutiveErrors;
        },
        frame(elapsedMs) {
            if (stopped) {
                return false;
            }
            try {
                source.tick(elapsedMs);
            } catch (e) {
                consecutiveErrors += 1;
                try {
                    if (typeof onError === 'function') {
                        onError(e);
                    }
                } catch {
                    /* Error reporting must never break the loop. */
                }
                if (consecutiveErrors >= MAX_FRAME_ERRORS) {
                    stopped = true;
                }
                return false;
            }
            consecutiveErrors = 0;
            return true;
        },
    };
}

/*
 * Browser wiring: DOM listeners on the ring element feed the input.js
 * state machine. Positions are converted to integers relative to the ring
 * centre in display pixels (CSS pixels divided by the integer fit scale,
 * so the input.js annulus band holds at any window size); times are
 * stamped with nowFn so the caller owns the clock. nowFn must share its
 * domain with the elapsed_ms the tick drains with (boot passes ms-since-t0
 * for both). pointercancel is treated as a release: best-effort transport.
 * pointerleave is deliberately NOT a release: with pointer capture held on
 * the ring, a drag stays addressed to the ring while over the centre panel
 * overlay, and a leave without capture is just a gap between samples (the
 * annulus gate re-anchors on return). Releases are observed two ways so a
 * release outside the ring can never wedge the press: pointer capture is
 * requested on down (keeps moves AND the release addressed to the ring
 * while the panel overlays its centre), and pointerup/pointercancel are
 * also heard on the window, so a release anywhere still ends the press.
 * input.js adds a stuck-press timeout as defence in depth.
 */
export function attachRingInput(el, input, nowFn = () => 0) {
    const asm = ringAssembly(DISPLAY_WIDTH);
    const centreRelative = (e) => {
        const r = el.getBoundingClientRect();
        const scale = r && r.width && asm.od ? r.width / asm.od : 1;
        const s = scale > 0 ? scale : 1;
        return [
            Math.round((e.clientX - (r.left + r.width / 2)) / s),
            Math.round((e.clientY - (r.top + r.height / 2)) / s),
        ];
    };
    const down = (e) => {
        const [x, y] = centreRelative(e);
        try {
            if (typeof el.setPointerCapture === 'function' && e && e.pointerId !== undefined) {
                el.setPointerCapture(e.pointerId);
            }
        } catch {
            /* Capture is best effort (absent on fake elements); the window
             * release listeners below still guarantee the release is seen. */
        }
        pointerDown(input, x, y, nowFn(), e ? e.pointerId : undefined);
    };
    const move = (e) => {
        const [x, y] = centreRelative(e);
        pointerMove(input, x, y, nowFn(), e ? e.pointerId : undefined);
    };
    const release = (e) => {
        pointerUp(input, nowFn(), e ? e.pointerId : undefined);
    };
    el.addEventListener('pointerdown', down);
    el.addEventListener('pointermove', move);
    el.addEventListener('pointerup', release);
    el.addEventListener('pointercancel', release);
    const root =
        typeof window !== 'undefined' &&
        window &&
        typeof window.addEventListener === 'function'
            ? window
            : null;
    if (root && root !== el) {
        root.addEventListener('pointerup', release);
        root.addEventListener('pointercancel', release);
    }
    return () => {
        try {
            if (typeof el.removeEventListener === 'function') {
                el.removeEventListener('pointerdown', down);
                el.removeEventListener('pointermove', move);
                el.removeEventListener('pointerup', release);
                el.removeEventListener('pointercancel', release);
            }
        } catch {}
        try {
            if (root && root !== el && typeof root.removeEventListener === 'function') {
                root.removeEventListener('pointerup', release);
                root.removeEventListener('pointercancel', release);
            }
        } catch {}
    };
}

/* Neutral chrome for the ring line art; the sketch framebuffer is untouched. */
const RING_FILL = '#d7d7d4';
const RING_RIM = '#8f8f8c';

function buildRingSvg(svg, asm, bg) {
    const ns = 'http://www.w3.org/2000/svg';
    while (svg.firstChild) {
        svg.removeChild(svg.firstChild);
    }
    svg.setAttribute('viewBox', `0 0 ${asm.od} ${asm.od}`);
    for (const d of asm.fills) {
        const p = document.createElementNS(ns, 'path');
        p.setAttribute('d', d);
        p.setAttribute('fill', RING_FILL);
        svg.appendChild(p);
    }
    for (const d of asm.strokes) {
        const p = document.createElementNS(ns, 'path');
        p.setAttribute('d', d);
        p.setAttribute('fill', 'none');
        p.setAttribute('stroke', bg);
        p.setAttribute('stroke-width', String(asm.gap));
        p.setAttribute('stroke-linejoin', 'round');
        svg.appendChild(p);
    }
    for (const r of [asm.ro, asm.rh]) {
        const c = document.createElementNS(ns, 'circle');
        c.setAttribute('cx', String(asm.cx));
        c.setAttribute('cy', String(asm.cy));
        c.setAttribute('r', String(r));
        c.setAttribute('fill', 'none');
        c.setAttribute('stroke', RING_RIM);
        c.setAttribute('stroke-width', '0.75');
        svg.appendChild(c);
    }
}

async function boot() {
    const params = new URLSearchParams(window.location.search);
    const wasmUrl = params.get('wasm') || '/sketches/blank/sketch.wasm';
    const meta = document.getElementById('meta');
    const errBox = document.getElementById('err');
    const fail = (msg) => {
        errBox.textContent = String(msg?.message ?? msg);
        throw msg;
    };

    const asm = ringAssembly(DISPLAY_WIDTH);
    const svg = document.getElementById('ring');
    const stage = document.getElementById('stage');
    const canvas = document.getElementById('panel');
    const bg = getComputedStyle(document.body).backgroundColor || '#ffffff';
    buildRingSvg(svg, asm, bg === 'rgba(0, 0, 0, 0)' ? '#ffffff' : bg);

    const fit = () => {
        const pad = 48;
        const availW = Math.max(1, window.innerWidth - pad);
        const availH = Math.max(1, window.innerHeight - pad);
        const scale = Math.max(1, Math.floor(Math.min(availW / asm.od, availH / asm.od)));
        const px = (n) => `${Math.round(n * scale)}px`;
        svg.style.width = px(asm.od);
        svg.style.height = px(asm.od);
        stage.style.width = px(asm.od);
        stage.style.height = px(asm.od);
        canvas.style.width = px(DISPLAY_WIDTH);
        canvas.style.height = px(DISPLAY_HEIGHT);
        canvas.style.left = px((asm.od - DISPLAY_WIDTH) / 2);
        canvas.style.top = px((asm.od - DISPLAY_HEIGHT) / 2);
        return scale;
    };
    let scale = fit();
    window.addEventListener('resize', () => {
        scale = fit();
    });

    let bytes;
    try {
        const res = await fetch(wasmUrl);
        if (!res.ok) {
            fail(`fetch ${wasmUrl}: HTTP ${res.status}`);
        }
        bytes = await res.arrayBuffer();
    } catch (e) {
        fail(e);
    }

    /*
     * Ring input shares the frame clock: pointer times are stamped as ms
     * since t0, the same domain as the elapsed_ms each tick drains with,
     * so tap/hold classification never mixes clocks.
     */
    const t0 = performance.now();
    const clockMs = () => (performance.now() - t0) | 0;
    const ringInput = createRingInput();
    attachRingInput(svg, ringInput, clockMs);

    const fb = new Framebuffer();
    let source;
    try {
        const instance = await instantiateSketch(bytes, createPlayerImports(fb));
        source = createLocalSource(instance, ringInput);
    } catch (e) {
        fail(e);
    }

    const ctx = canvas.getContext('2d');
    ctx.imageSmoothingEnabled = false;
    const image = ctx.createImageData(DISPLAY_WIDTH, DISPLAY_HEIGHT);
    const dest = new Uint8ClampedArray(image.data.buffer);

    meta.textContent = `${wasmUrl} · 240x240 RGB565 · ${TARGET_FPS}Hz · x${scale}`;
    /*
     * The re-queue stays first deliberately, and the tick is guarded: a
     * trapping draw is reported into the error element instead of killing
     * (or silently storming) the loop, and a permanently broken sketch
     * stops after MAX_FRAME_ERRORS consecutive failures. setup() throwing
     * already fails loudly above; this matches that quality per frame.
     */
    const runner = createFrameRunner(source, {
        onError: (e) => {
            errBox.textContent = String(e?.stack ?? e?.message ?? e);
        },
    });
    let last = -1e9;
    const frame = (t) => {
        requestAnimationFrame(frame);
        if (runner.stopped) {
            return;
        }
        if (t - last < 1000 / TARGET_FPS) {
            return;
        }
        last = t;
        if (!runner.frame(t - t0)) {
            if (runner.stopped) {
                errBox.textContent += `\n[kin-host] draw failed ${MAX_FRAME_ERRORS} times in a row; stopped.`;
            }
            return;
        }
        fb.blitToRgba8888(dest);
        ctx.putImageData(image, 0, 0);
    };
    requestAnimationFrame(frame);
}

/* Browser only: node imports this module for the pure half with no DOM. */
if (typeof window !== 'undefined' && typeof document !== 'undefined') {
    boot().catch(() => {});
}
