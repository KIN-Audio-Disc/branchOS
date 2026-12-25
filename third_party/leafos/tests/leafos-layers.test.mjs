/* leafos-layers.test.mjs — the AS layer façade is the frame-order authority.
 *
 * The shipped entry is compiled as-is. Every frame is driven through a core
 * built from this source, the shell's state_host gate bytes are set by the
 * host, and the op stream is decoded from the pinned table. Nothing here
 * models a page: the pinned name sequences are the HEAD frames the façade
 * had to preserve, and the gate rows below prove which provider was skipped.
 */
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import {
  appendStateHost, assertCoreFreestanding, assertShippedImportSet, buildCore,
  compileSketch, createCore, EXPECTED_SHIPPED_IMPORTS, frameBytes,
  importNames, instantiateSketch, rgba, UNBOUND_ALBATROSS
} from '../tools/sketch-host.mjs';
import { OPS, fixedPayloadSize } from '../third_party/kin-engines/kdp/ops/generated/ops_host.mjs';
import { root } from './harness.mjs';

const opsDoc = JSON.parse(fs.readFileSync(path.join(root, 'third_party',
  'kin-engines', 'kdp', 'ops', 'ops.json'), 'utf8'));
const width = (type) => Math.max(0, fixedPayloadSize({ wire: [`${type} _`] }));
const fixedLen = (op) => fixedPayloadSize({
  ...op, wire: (op.wire ?? []).filter((f) => fixedPayloadSize({ wire: [f] }) >= 0),
});
const byCode = (code) => OPS.find((op) => op.opcode === code);

/* Walk every CLOSED segment as the mirror does: [u16 length][wire frame],
 * each op consumed at its pinned width (blobs from their declared length). */
function decodeOps(stream) {
  const ops = [];
  let at = 0;
  while (at + 2 <= stream.length) {
    const n = stream[at] | (stream[at + 1] << 8);
    at += 2;
    assert.ok(n > 0 && at + n <= stream.length, 'a segment overruns the stream');
    let p = at + opsDoc.wire.header_bytes;
    while (p < at + n) {
      const op = byCode(stream[p]);
      assert.ok(op, `unknown opcode 0x${stream[p].toString(16)}`);
      p += 1;
      const start = p;
      p += fixedLen(op);
      const blob = opsDoc.ops.find((row) => row.name === op.name)?.blob;
      if (blob?.fixed !== undefined) p += blob.fixed;
      else if (blob) {
        let off = 0;
        for (const field of op.wire ?? []) {
          const [type, word] = field.split(' ');
          if (word === blob.len_field) break;
          off += width(type);
        }
        p += stream[start + off] * (blob.unit ?? 1);
      }
      assert.ok(p <= at + n, `${op.name}: payload overruns the frame`);
      ops.push({ name: op.name, payload: stream.subarray(start, p) });
      if (op.name === 'end_frame') break;
    }
    assert.equal(p, at + n, 'a segment ends exactly at its END_FRAME CRC');
    at += n;
  }
  assert.equal(at, stream.length, 'a partial [u16 length] record was published');
  return ops;
}
const names = (ops) => ops.map((op) => op.name);

/* The pinned frame order. PLAYING (2) still holds its HEAD sequence; BROWSE
 * (1), PLAYLIST (3) and SETTINGS (5) were re-baselined honestly in the
 * PolarGrid/ArcList migration: their cells/rows now project as stroked arcs
 * (§10.5) instead of rects/ellipses, on the same five-layer z order. HOME (0)
 * and HISTORY (4) are re-baselined here for Phase 1 StreetPass: HOME's five
 * consent cells add five stroked PolarGrid arcs (each with its own style
 * triple) and its avatar readout adds one NO_AUTHORITY text op; HISTORY's
 * ArcList now paints six derived chart rows instead of world.packCount rows
 * and adds the named NO_AUTHORITY readout on the same z order. No new opcode
 * or import: every new op is a frozen arc/style/text projection. A page's z
 * assignment may move code between providers; it may not move one op past
 * another in the published stream. */
const HEAD_ORDER = [
    /* HOME: seven ring arcs, five consent-cell PolarGrid arcs, seven ring
     * labels + KIN + the avatar readout refusal, and the motion rect. */
    'clear style style style arc style style style arc style style style arc style style style arc style style style arc style style style arc arc arc arc arc arc arc end_frame push transform transform style ' +
    'style style style text pop style end_frame push transform transform style style style ' +
    'style text pop style end_frame push transform transform style style style style text pop ' +
    'style end_frame push transform transform style style style style text pop style ' +
    'end_frame push transform transform style style style style text pop style end_frame push ' +
    'transform transform style style style style text pop style end_frame push ' +
    'transform transform style style style style text pop style end_frame push style style ' +
    'style style text pop style style style text style rect end_frame',
    'clear style rect style style style rect style style style style arc image end_frame ' +
    'arc style style style arc image end_frame arc style style style arc image end_frame ' +
    'arc style style style arc style style text end_frame',
    'clear style rect style style style rect style image end_frame push transform transform ' +
    'style style style style text pop style end_frame push transform transform style style ' +
    'style style text pop style end_frame push transform transform style style style style ' +
    'text pop style end_frame push transform transform style style style style text pop style ' +
    'end_frame push transform transform style style style style text pop style end_frame push ' +
    'transform transform style style style style text pop style style style text end_frame ' +
    'transform_reset style style style ring end_frame',
    'clear style rect style style style rect style style style style arc style style style ' +
    'arc style style style arc style style style arc style style style arc style style style ' +
    'arc style style text end_frame',
    /* HISTORY: six derived chart arcs instead of the pack-count rows, plus
     * the shell label, the named NO_AUTHORITY refusal and the chart readout. */
    'clear style rect style style style rect style style style style line style style style arc style style style arc style style style arc style style style arc style style style arc style style style arc style style text style style text style style text end_frame',
    'clear style rect style style style rect style style style style arc style ellipse style ' +
    'style style arc style ellipse style style style arc style ellipse style style style arc ' +
    'style ellipse style style text style style text style rect ellipse end_frame',
];

let corePath;
const builtCore = () => (corePath ??= buildCore());
let entryWasm;
const entryModule = () => (entryWasm ??= new WebAssembly.Module(fs.readFileSync(
  compileSketch(path.join(root, 'src', 'entry.ts'), 'layers'))));

const ALL_ON = 0x01010101;
const GFX_OFF = 0x01010100;
const TEXT_OFF = 0x01010001;
const MENU_OFF = 0x01000101;
const IND_OFF = 0x00010101;

async function session(screen, {
  ticks = 31, tick = 0, layers = ALL_ON, albatross, mediaStatus = 2, mediaPosMs = 0
} = {}) {
  const core = await createCore(builtCore());
  const module = entryModule();
  assertShippedImportSet(module);
  const sketch = albatross
    ? await instantiateSketch(module, core, undefined, { albatross })
    : await instantiateSketch(module, core);
  assertCoreFreestanding(core.module);
  assert.equal(core.exports.lk_wasm_screen_req(screen), 0, `screen ${screen} was refused`);
  for (let i = 0; i < ticks; i++) core.exports.lk_wasm_tick();
  appendStateHost(core, { label: 'KIN', cover: 7, layers, mediaStatus, mediaPosMs });
  const len = sketch.exports.present(tick);
  assert.ok(len > 0, `present(${tick}) returned ${len}`);
  assert.equal(sketch.exports.overflow(), 0, 'the frame door overflowed');
  const ops = decodeOps(frameBytes(sketch, len));
  assert.ok(ops.at(-1).name === 'end_frame', 'the frame ends at END_FRAME');
  return { core, sketch, x: sketch.exports, len, ops, order: names(ops).join(' ') };
}

test('the fixed layer stack declares five named z slots and no dynamic state', () => {
  const src = fs.readFileSync(path.join(root, 'src', 'layers.ts'), 'utf8');
  const declared = [...src.matchAll(/new Layer\("(\w+)", LAYER_(\w+), WORLD_\w+\)/g)]
    .map((m) => `${m[1]}:${m[2]}`);
  assert.deepEqual(declared,
    ['background:BACKGROUND', 'page:PAGE', 'ring:RING', 'text:TEXT', 'indicator:INDICATOR'],
    'the fixed provider order is background, page, ring, text, indicator');
  for (let z = 0; z < 5; z++) {
    assert.match(src, new RegExp(`LAYER_(?:BACKGROUND|PAGE|RING|TEXT|INDICATOR): I32 = ${z};`),
      `slot ${z} has one fixed z number`);
  }
  assert.ok(!/\bsort\s*\(|new Array|new Map|setTimeout|requestAnimationFrame|Date\.now|performance\.|Math\.random|\bfloat\b/.test(src),
    'no sort, cache array, timer, clock, RNG or float in the guest layer façade');
  const runtime = fs.readFileSync(path.join(root, 'src', 'runtime.ts'), 'utf8');
  const loop = runtime.slice(runtime.indexOf('export class PresentationLoop'));
  assert.equal((loop.match(/g\.flush\(\)/g) ?? []).length, 1,
    'the presentation ring flushes exactly once per accepted tick');
});

test('all six pages publish the HEAD op order with every layer visible', async () => {
  for (let screen = 0; screen < HEAD_ORDER.length; screen++) {
    const frame = await session(screen);
    assert.equal(frame.order, HEAD_ORDER[screen],
      `screen ${screen} changed the frame order while every layer was visible`);
    assert.equal(frame.x.screen(), screen, 'the routed page matches the core screen fact');
  }
  console.log(`LAYER_ORDER screens=${HEAD_ORDER.length} ops=${HEAD_ORDER.map((s) => s.split(' ').length).join(',')}`);
});

test('a hidden gate skips only its provider ops; the wrapper scope still opens', async () => {
  const live = await session(1, { ticks: 1 });
  assert.equal(live.ops[0]?.name, 'push', 'a live crossfade opens one outer scope');
  assert.equal(live.ops[1]?.name, 'style', 'the scope sets pen alpha only');
  const hidden = await session(1, { ticks: 1, layers: 0 });
  assert.equal(hidden.x.state_present(), 1, 'hiding every layer does not suppress core state');
  assert.equal(hidden.x.screen(), 1, 'hiding every layer does not change routing');
  assert.deepEqual(names(hidden.ops), ['push', 'style', 'pop', 'style', 'end_frame'],
    'hidden layers emit zero provider ops but keep the wrapper bookkeeping');
  const plainHidden = await session(2, { layers: 0 });
  assert.deepEqual(names(plainHidden.ops), ['end_frame'],
    'with no crossfade and no visible layer only the frame end is published');

  /* One gate off at a time on PLAYING: each named layer's ops disappear, the
   * other layers keep their order. GFX owns the wash, TEXT the cover, MENU
   * the radial labels and shell label, IND the always-on track/sweep. */
  const gfx = await session(2, { layers: GFX_OFF });
  assert.ok(!names(gfx.ops).includes('clear'), 'GFX off emits no background wash');
  assert.ok(names(gfx.ops).includes('image'), 'the page layer still blits the cover');
  const text = await session(2, { layers: TEXT_OFF });
  assert.ok(!names(text.ops).includes('image'), 'TEXT off emits no cover provider op');
  assert.ok(names(text.ops).includes('clear'), 'the background layer is still drawn');
  const menu = await session(2, { layers: MENU_OFF });
  assert.ok(!names(menu.ops).includes('transform'), 'MENU off emits no ring label provider');
  assert.ok(!names(menu.ops).includes('text'), 'MENU off emits no shell text provider op');
  assert.ok(names(menu.ops).includes('image'), 'the cover layer is unaffected');
  assert.ok(names(menu.ops).includes('ring'), 'the indicator sweep is unaffected');
  const ind = await session(2, { layers: IND_OFF });
  assert.ok(!names(ind.ops).includes('transform_reset'),
    'IND off emits no track/sweep provider op');
  assert.ok(names(ind.ops).includes('image'), 'the cover survives an IND hide');
  console.log(`LAYER_GATES gfx=clear text=image menu=transform+text ind=transform_reset`);
});

test('PLAYING keeps ring -> text -> track -> progress op order', async () => {
  /* Exact map: the three ping-pong doors this row does not claim get explicit
   * unbound wrappers, never a silent UNBOUND default merge. */
  const authority = {
    alb_as_pingpong_status: () => UNBOUND_ALBATROSS.alb_as_pingpong_status(),
    alb_as_pingpong_start: () => UNBOUND_ALBATROSS.alb_as_pingpong_start(),
    alb_as_pingpong_stop: () => UNBOUND_ALBATROSS.alb_as_pingpong_stop(),
    alb_as_media_duration: () => 100,
    alb_as_media_position: () => 50,
    alb_as_toggle: () => 0,
  };
  /* Option A: the sweep follows CONFIRMED host facts (state_host ids 73/74),
   * not the one-shot Albatross seconds doors or a core motion tween. */
  const core = await createCore(builtCore());
  const sketch = await instantiateSketch(entryModule(), core, undefined, {
    albatross: authority,
    claim: ['alb_as_media_duration', 'alb_as_media_position', 'alb_as_toggle']
  });
  assert.equal(core.exports.lk_wasm_screen_req(2), 0, 'PLAYING requested');
  for (let i = 0; i < 31; i++) core.exports.lk_wasm_tick();
  appendStateHost(core, {
    label: 'KIN', cover: 7, mediaStatus: 2,
    mediaPosMs: 50000, mediaDurMs: 100000, mediaAudioAsset: 1234
  });
  assert.ok(sketch.exports.present(0) > 0, 'confirmed frame presented');
  for (let i = 0; i < 31; i++) core.exports.lk_wasm_tick();
  appendStateHost(core, {
    label: 'KIN', cover: 7, mediaStatus: 2,
    mediaPosMs: 50000, mediaDurMs: 100000, mediaAudioAsset: 1234
  });
  const len = sketch.exports.present(2);
  const order = names(decodeOps(frameBytes(sketch, len)));
  const ringAt = order.indexOf('transform');
  const trackAt = order.indexOf('transform_reset');
  const progressAt = order.lastIndexOf('transform_reset');
  const labelAt = order.lastIndexOf('text', trackAt);
  assert.ok(ringAt >= 0 && labelAt > ringAt,
    'the ring labels precede the shell text provider');
  assert.ok(trackAt > labelAt, 'the white track follows the text provider');
  assert.ok(progressAt > trackAt && order.slice(progressAt).includes('arc'),
    'the coloured progress sweep follows the track');
  assert.equal(sketch.crossings.byName.lk_wasm_motion_to ?? 0, 0,
    'the ring commissions no motion tween');
  assert.equal(sketch.crossings.byName.lk_wasm_motion_cancel ?? 0, 0,
    'the ring commissions no motion cancel');
  console.log(`PLAYING_LAYERS ring=${ringAt} text=${labelAt} track=${trackAt} progress=${progressAt}`);
});

test('SETTINGS indicator reads the new state_host status and position fields', async () => {
  /* The 4 gate circles are always drawn; the 5th is the playing indicator
   * driven by media_status (id 70), and the indicator bar width by
   * media_pos_ms (id 73). The legacy state_core media fields are frozen and
   * are not the page read path. */
  const playing = await session(5, { mediaStatus: 2, mediaPosMs: 40 });
  assert.equal(names(playing.ops).filter((n) => n === 'ellipse').length, 5,
    'playing draws the 4 gate circles plus the playing indicator');
  const paused = await session(5, { mediaStatus: 3, mediaPosMs: 40 });
  assert.equal(names(paused.ops).filter((n) => n === 'ellipse').length, 4,
    'paused draws no playing indicator');
  const closer = await session(5, { mediaStatus: 2, mediaPosMs: 10 });
  const indicatorRect = (ops) => ops.filter((o) => o.name === 'rect').at(-1).payload;
  assert.notDeepEqual(indicatorRect(playing.ops), indicatorRect(closer.ops),
    'the indicator bar width follows the state_host media_pos_ms fact');
  console.log(`SETTINGS_INDICATOR playing=5 paused=4 pos=40/10`);
});

test('the shipped guest adds no import and the 30 Hz cadence is unchanged', async () => {
  const module = entryModule();
  assert.deepEqual(importNames(module), [...EXPECTED_SHIPPED_IMPORTS],
    'the layer façade adds no wasm import');
  assert.equal(importNames(module).length, 40, '34 leafos + 6 Albatross doors');
  assert.ok(!importNames(module).some((name) => /layer|timer|clock|sort|heap/.test(name)),
    'no layer, timer, clock, sort or heap door was added');

  const { x } = await session(0);
  assert.equal(x.presented_ticks(), 1, 'one even tick presented');
  assert.equal(x.present(1), -5, 'an odd tick is refused');
  assert.equal(x.present(0), -5, 'a repeated tick is refused');
  assert.equal(x.present(2) > 0, true, 'the next even tick presents');
  assert.equal(x.present(2), -5, 'that tick cannot present twice');
  assert.equal(x.presented_ticks(), 2, 'refusals are not counted');
});
