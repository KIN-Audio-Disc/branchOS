/* leafos-transition-display.test.mjs — the shared AS presentation path turns
 * the core's transition readback into a page-to-page crossfade without a new
 * door, lane or easing authority.
 *
 * The shipped entry is compiled as-is, the core is built from this source and
 * the frame is read as the recorder's op stream. Opcode numbers, field widths
 * and the transition kind numbers come from the pinned table and core header;
 * Q16 and the sine curve come from the generated pin view — the same one BAM
 * table the guest calls, never a second model in this test.
 */
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import {
  appendStateHost, assertCoreFreestanding, assertShippedImportSet,
  buildCore, compileSketch, createCore, decodeRecord, frameBytes,
  importNames, instantiateSketch, EXPECTED_SHIPPED_IMPORTS
} from '../tools/sketch-host.mjs';
import {
  OPS, WIRE_VERSION, fixedPayloadSize
} from '../third_party/kin-engines/kdp/ops/generated/ops_host.mjs';
import { Q16_ONE, bamCosQ16 } from '../tools/pins.generated.mjs';
import { root } from './harness.mjs';

const opsDoc = JSON.parse(fs.readFileSync(path.join(root, 'third_party',
  'kin-engines', 'kdp', 'ops', 'ops.json'), 'utf8'));
const opByName = (name) => OPS.find((op) => op.name === name);
const CODE = (name) => {
  const op = opByName(name);
  assert.ok(op && op.opcode !== undefined, `the pinned table has no ${name}`);
  return op.opcode;
};
const blobOf = (op) => opsDoc.ops.find((row) => row.name === op.name)?.blob;
const width = (type) => Math.max(0, fixedPayloadSize({ wire: [`${type} _`] }));
const fixedLen = (op) => fixedPayloadSize({
  ...op, wire: (op.wire ?? []).filter((f) => fixedPayloadSize({ wire: [f] }) >= 0),
});
const fieldOff = (name, key) => {
  let at = 0;
  for (const field of opByName(name).wire ?? []) {
    const [type, word] = field.split(' ');
    if (word === key) return at;
    at += width(type);
  }
  assert.fail(`${name}.${key}: no pinned field`);
};
const read32 = (bytes, at) =>
  (bytes[at] | (bytes[at + 1] << 8) | (bytes[at + 2] << 16) | (bytes[at + 3] << 24)) | 0;
const read8 = (bytes, at) => bytes[at];

/* The core header owns the transition-kind domain, not this test. */
const coreHeader = fs.readFileSync(path.join(root, 'include', 'leafos', 'leafos_core.h'), 'utf8');
const arena = /#define\s+LK_STATE_ARENA_BYTES\s+(\d+)u/.exec(coreHeader);
assert.ok(arena, 'the core header declares LK_STATE_ARENA_BYTES');
const STATE_ARENA = Number(arena[1]);
const TR = Object.fromEntries(['VISIBLE', 'FADE', 'RISE', 'ZOOM'].map((name) => {
  const m = new RegExp(`LK_TR_${name}\\s*=\\s*(\\d+)`).exec(coreHeader);
  assert.ok(m, `the core header has no LK_TR_${name}`);
  return [name, Number(m[1])];
}));

/* The pin's BAM turn and Q16 one; both halves of the sweep span the SAME
 * 0..Q16_ONE ease, so the midpoint and the end are zero-slope. */
const SWEEP_HALF = Q16_ONE >> 1;
const BAM_HALF_TURN = 32768;

/* The core's eight nav ids are additive state_core fields. A crossfaded
 * presentation must still carry all of them; a page transition is not a
 * reason to lose the resolved hit the guest reads. */
const CORE_NAV_IDS = [16, 17, 18, 19, 20, 21, 22, 23];

/* Walk every closed segment as the replay does: [u16 length][wire frame],
 * each op consumed at its pinned length (blobs from their declared field). */
function decodeStream(stream) {
  const ops = [];
  let at = 0;
  while (at + 2 <= stream.length) {
    const n = stream[at] | (stream[at + 1] << 8);
    at += 2;
    assert.ok(n > 0 && at + n <= stream.length, 'a recorded segment overruns the stream');
    assert.equal(stream[at], WIRE_VERSION, 'the frame carries the pinned wire version');
    let p = at + opsDoc.wire.header_bytes;
    while (p < at + n) {
      const op = OPS.find((row) => row.opcode === stream[p]);
      assert.ok(op, `unknown opcode 0x${stream[p].toString(16)}`);
      p += 1;
      const start = p;
      p += fixedLen(op);
      assert.ok(p <= at + n, `${op.name}: payload overruns the frame`);
      const blob = blobOf(op);
      let blobBytes = 0;
      if (blob?.fixed !== undefined) blobBytes = blob.fixed;
      else if (blob) {
        const field = op.wire.find((f) => f.endsWith(` ${blob.len_field}`));
        blobBytes = read8(stream, start + fieldOff(op.name, blob.len_field)) * (blob.unit ?? 1);
        assert.ok(field, `${op.name}: no length field for its blob`);
      }
      assert.ok(p + blobBytes <= at + n, `${op.name}: blob overruns the frame`);
      ops.push({ name: op.name, payload: stream.subarray(start, p + blobBytes) });
      p += blobBytes;
      if (op.name === 'end_frame') break;
    }
    assert.equal(p, at + n, 'trailing bytes after END_FRAME');
    at += n;
  }
  assert.equal(at, stream.length, 'a partial [u16 length] record was published');
  return ops;
}

let corePath;
const builtCore = () => (corePath ??= buildCore());

/* Compile the SHIPPED entry with the same asc argv every other seam gate uses. */
let entryWasm;
const entryModule = () => (entryWasm ??= new WebAssembly.Module(fs.readFileSync(
  compileSketch(path.join(root, 'src', 'entry.ts'), 'transition-display'))));

const motion = (core) => {
  const at = core.exports.lk_wasm_state_ptr() >>> 0;
  const coreLen = core.exports.lk_wasm_state_core_len() | 0;
  const bytes = new Uint8Array(core.exports.memory.buffer, at,
                               core.exports.lk_wasm_state_len() | 0);
  assert.equal(bytes[0], CODE('state_core'), 'the core lane opens the channel');
  const hostLen = bytes[coreLen + 1] + 2;
  const len = bytes.length - coreLen - hostLen;
  assert.ok(len > 2, 'the core emitted a motion lane after the shell lane');
  const lane = bytes.subarray(coreLen + hostLen);
  assert.equal(lane[0], CODE('motion_state'), 'the third lane follows the shell lane');
  const { fields } = decodeRecord('motion_state', lane.subarray(2));
  for (const key of ['transition_active', 'transition_kind', 'transition_from',
                     'transition_to', 'transition_prog_q16']) {
    assert.ok(fields[key], `the motion lane carries ${key}`);
  }
  return {
    active: fields.transition_active[0],
    kind: fields.transition_kind[0],
    from: fields.transition_from[0],
    to: fields.transition_to[0],
    prog: read32(fields.transition_prog_q16, 0),
  };
};

function coreNav(core) {
  const ptr = core.exports.lk_wasm_state_ptr() >>> 0;
  const len = core.exports.lk_wasm_state_len() | 0;
  const bytes = new Uint8Array(core.exports.memory.buffer, ptr, len);
  const out = Object.fromEntries(CORE_NAV_IDS.map((id) => [id, -1]));
  assert.equal(bytes[0], CODE('state_core'), 'the core lane opens the channel');
  const end = 2 + bytes[1];
  let at = 2;
  while (at + 2 <= end) {
    const id = bytes[at];
    const width = bytes[at + 1];
    assert.ok(at + 2 + width <= end, 'the core record walks to its end');
    if (Object.hasOwn(out, id)) {
      let value = 0;
      for (let i = 0; i < width; i++) value += bytes[at + 2 + i] * 2 ** (8 * i);
      out[id] = value;
    }
    at += 2 + width;
  }
  assert.equal(at, end, 'the core nav walk lands on the record end');
  for (const id of CORE_NAV_IDS) {
    assert.ok(out[id] >= 0, `state_core still carries nav id ${id}`);
  }
  return out;
}

async function session(route, ticks, tick) {
  const core = await createCore(builtCore());
  const module = entryModule();
  assertShippedImportSet(module);
  assertCoreFreestanding(core.module);
  const sketch = await instantiateSketch(module, core);
  for (const id of route) {
    assert.equal(core.exports.lk_wasm_screen_req(id), 0, `screen ${id} was refused`);
  }
  for (let i = 0; i < ticks; i++) core.exports.lk_wasm_tick();
  const total = appendStateHost(core);
  const lane = motion(core);
  const len = sketch.exports.present(tick);
  assert.ok(len > 0, `present(${tick}) returned ${len}`);
  assert.equal(sketch.exports.overflow(), 0, 'the frame door overflowed');
  const stream = frameBytes(sketch, len);
  return { core, sketch, x: sketch.exports, total, lane, nav: coreNav(core), len,
           stream, ops: decodeStream(stream) };
}

/* The expected 8-bit pen alpha, derived from the pinned BAM table exactly as
 * the contract states. The guest folds (t * 32768) >> 16 into t >> 1 to avoid
 * an i32 overflow; both are the same integer angle. */
function easedAlpha(prog, fadingOut) {
  const tQ16 = fadingOut ? prog << 1 : (prog - SWEEP_HALF) << 1;
  assert.ok(tQ16 >= 0 && tQ16 <= Q16_ONE, `half-phase ${tQ16} is in Q16 range`);
  const angle = (tQ16 * BAM_HALF_TURN) >> 16;
  const eased = (Q16_ONE - bamCosQ16(angle)) >> 1;
  const alphaQ16 = fadingOut ? Q16_ONE - eased : eased;
  return Math.max(0, Math.min(255, (alphaQ16 * 255) >> 16));
}

/* The band alpha is READ from the pages the sweep draws, never retyped: the
 * façade composes that declared alpha with the wrapper's scoped multiplier.
 * BROWSE's shell label has no textStroke and inherits the same opaque band. */
const bandAlphaOf = (file, name) => {
  const source = fs.readFileSync(path.join(root, 'src', 'pages', file), 'utf8');
  const m = new RegExp(`const ${name}: Colour = \\{[^}]*\\ba:\\s*(\\d+)`).exec(source);
  assert.ok(m, `${file} declares ${name} with an alpha`);
  return Number(m[1]);
};
const HOME_BAND_ALPHA = bandAlphaOf('home.ts', 'HOME_BAND');
const PLAYING_BAND_ALPHA = bandAlphaOf('playing.ts', 'PLAYING_BAND');
assert.equal(HOME_BAND_ALPHA, PLAYING_BAND_ALPHA,
  'the shipped ring labels share one declared band alpha');
const LABEL_BAND_ALPHA = HOME_BAND_ALPHA;
const composedAlpha = (raw, alpha) => Math.max(0, Math.min(255,
  Math.trunc((raw * alpha + 127) / 255)));

const named = (ops, name) => ops.filter((op) => op.name === name);
const styleAlpha = (op, field) => read8(op.payload, fieldOff('style', field));
/* Style, push and pop are the wrapper's only additions; the remaining verbs
 * are the page's own geometry and ink, so the two sequences identify which
 * page was drawn without depending on its alpha. */
const drawingOps = (ops) => ops.map((op) => op.name)
  .filter((name) => name !== 'style' && name !== 'push' &&
                    name !== 'pop' && name !== 'end_frame');
const transforms = (ops) => named(ops, 'transform')
  .map((op) => Buffer.from(op.payload).toString('hex'));

/* Graphics.pop() re-emits the whole saved style, so a restored scope has a
 * style op immediately after its pop — not merely a balanced op count. */
const assertScopeRestored = (ops) => {
  const at = ops.map((op) => op.name).lastIndexOf('pop');
  assert.ok(at >= 0, 'the wrapper emitted a pop');
  assert.equal(ops[at + 1]?.name, 'style', 'the saved style is re-emitted after the pop');
};

/* The wrapper is push -> penAlpha (one style) -> page -> pop. Its alpha is
 * therefore the FIRST style op, and no transform may precede it. */
const assertWrapperAlpha = (ops, expected) => {
  assert.equal(ops[0]?.name, 'push', 'the wrapper opens one scope before the page');
  assert.equal(ops[1]?.name, 'style', 'pen alpha is the wrapper\'s only state change');
  const a = styleAlpha(ops[1], 'fill_a');
  assert.equal(styleAlpha(ops[1], 'stroke_a'), a, 'the wrapper sets stroke alpha too');
  assert.equal(styleAlpha(ops[1], 'text_a'), a, 'the wrapper sets text alpha too');
  assert.ok(Math.abs(a - expected) <= 1,
    `pen alpha ${a} is the sine-eased ${expected} (1/255 quantisation allowed)`);
};

/* The C text_p5 door emits its own style AFTER the façade's, so the LAST
 * style before each run is the one the renderer sees: read both its face and
 * its band alpha, for the crossfaded frame and for the unfaded baseline. */
const renderedInks = (ops) => ops
  .map((op, at) => ({ op, at }))
  .filter(({ op }) => op.name === 'text')
  .map(({ at }) => {
    const styles = ops.slice(0, at).filter((o) => o.name === 'style');
    assert.ok(styles.length >= 2, 'a glyph run has a C-emitted style before its text');
    const final = styles.at(-1);
    return { face: styleAlpha(final, 'fill_a'), band: styleAlpha(final, 'text_a') };
  });

const assertCrossfade = (frame, plain, expected) => {
  assert.equal(frame.lane.active, 1, 'the transition sweep is live');
  assertWrapperAlpha(frame.ops, expected);
  const inks = renderedInks(frame.ops);
  const plainInks = renderedInks(plain.ops);
  assert.ok(inks.length > 0, 'the crossfaded page emitted glyph runs');
  assert.equal(inks.length, plainInks.length,
    'the unfaded page emitted the same number of glyph runs');
  const faceAlphas = inks.map((i) => i.face);
  assert.ok(faceAlphas.every((a) => Math.abs(a - expected) <= 1),
    `rendered glyph-face alphas ${faceAlphas} follow the wrapper pen alpha ${expected}`);
  const bandAlphas = inks.map((i) => i.band);
  /* A plain frame has no scoped multiplier, so its final text_a is the raw
   * band ink. Compose it with THIS tick's wrapper alpha using the façade's
   * integer rule; the rendered band must follow it in lockstep with the face. */
  const rawBand = plainInks.map((i) => i.band);
  const expectedBand = rawBand.map((a) => composedAlpha(a, expected));
  assert.ok(bandAlphas.every((a, i) => Math.abs(a - expectedBand[i]) <= 1),
    `rendered glyph-band alphas ${bandAlphas} follow ${expectedBand} composed from the plain bands ${rawBand}`);
  assert.deepEqual(bandAlphas, faceAlphas,
    'band and face alphas move in lockstep for the opaque shipped label ink');
  assert.deepEqual(drawingOps(frame.ops), drawingOps(plain.ops),
    'the crossfade draws the core\'s page, with no other geometry change');
  assert.deepEqual(transforms(frame.ops), transforms(plain.ops),
    'the wrapper emits no transform: the page\'s own matrix ops are unchanged');
  /* id 16 is the route itself and legitimately differs between the route and
   * the plain page. ids 17..23 are the core's hit facts: a crossfade must not
   * change any of them. */
  assert.deepEqual(CORE_NAV_IDS.slice(1).map((id) => frame.nav[id]),
    CORE_NAV_IDS.slice(1).map((id) => plain.nav[id]),
    'the crossfade carries the same core nav hit ids 17..23 as the plain page');
  assert.equal(named(frame.ops, 'push').length - named(plain.ops, 'push').length, 1,
    'the wrapper opens exactly one scope');
  assert.equal(named(frame.ops, 'pop').length - named(plain.ops, 'pop').length, 1,
    'the wrapper closes exactly one scope');
  assertScopeRestored(frame.ops);
  return { faceAlphas, bandAlphas };
};

test('the guest reads all three lanes: state_cap is the core arena and a live motion lane presents', async () => {
  const { core, x, total, lane, len } = await session([1], 1, 0);
  assert.equal(x.state_cap(), STATE_ARENA, 'the core|host copy is the core arena, not the old two-lane cap');
  assert.equal(x.motion_cap(), STATE_ARENA, 'the motion-only copy has its own buffer');
  assert.equal(STATE_ARENA, 384, 'the core arena is the three-lane capacity');
  assert.equal(total, core.exports.lk_wasm_state_len(), 'the shell lane was appended');
  assert.equal(x.state_len() + x.motion_len(), total,
    'the guest copied core + shell + motion through the two lane reads');
  assert.ok(x.motion_len() > 0, 'a live transition has a motion lane to read');
  assert.ok(total > 0 && total <= x.state_cap(), 'the copied lanes fit the guest buffer');
  assert.equal(x.state_present(), 1, 'the core lane is present');
  assert.equal(x.screen(), 1, 'the displayed screen fact was read');
  assert.equal(x.active_sketch(), 1, 'BROWSE is the active sketch');
  assert.equal(lane.active, 1, 'the motion lane carries a live transition');
  assert.equal(lane.kind, TR.RISE, 'screen 1 arms RISE in the registry');
  assert.equal(lane.from, 0, 'the motion lane carries the screen the sweep left');
  assert.equal(lane.to, 1, 'the motion lane carries the screen the sweep enters');
  assert.ok(len > 0, 'a live motion lane still presents a positive frame');
});

/* Ticks either side of the midpoint and close to the end. The core's integer
 * step is 2184/tick, so 15 ticks is the last FROM frame and 16 the first TO. */
const TICKS = [
  { ticks: 1, tick: 0 }, { ticks: 8, tick: 2 }, { ticks: 14, tick: 2 },
  { ticks: 15, tick: 2 }, { ticks: 16, tick: 2 }, { ticks: 18, tick: 2 },
  { ticks: 30, tick: 2 },
];

async function sweep(route, from, to) {
  const alphas = [];
  for (const { ticks, tick } of TICKS) {
    const frame = await session(route, ticks, tick);
    const fadingOut = frame.lane.prog < SWEEP_HALF;
    const plain = await session([fadingOut ? from : to], 31, tick);
    const expected = easedAlpha(frame.lane.prog, fadingOut);
    const inks = assertCrossfade(frame, plain, expected);
    alphas.push({ prog: frame.lane.prog, page: fadingOut ? from : to,
                  half: fadingOut ? 'out' : 'in', alpha: expected, inks });
  }
  const settled = await session(route, 31, 2);
  const plain = await session([to], 31, 2);
  assert.equal(settled.lane.active, 0, 'the sweep settled');
  assert.equal(settled.lane.prog, Q16_ONE, 'progress reached ONE');
  assert.equal(settled.ops[0]?.name, plain.ops[0]?.name,
    'a settled frame opens with the page, not a wrapper push');
  assert.equal(named(settled.ops, 'push').length, named(plain.ops, 'push').length,
    'a settled frame leaves no wrapper scope');
  assert.equal(named(settled.ops, 'pop').length, named(plain.ops, 'pop').length,
    'a settled frame left no scope behind');
  assert.deepEqual(drawingOps(settled.ops), drawingOps(plain.ops),
    'a settled sweep draws the plain routed page');
  assert.deepEqual(settled.stream, plain.stream, 'the settled frame is the plain page byte for byte');
  return alphas;
}

test('the FADE registry row crossfades its FROM page out, then its TO page in', async () => {
  const alphas = await sweep([2, 0], 2, 0);
  assert.deepEqual(alphas.map((a) => a.page), [2, 2, 2, 2, 0, 0, 0],
    'the first four ticks draw PLAYING, the rest draw HOME');
  assert.deepEqual(alphas.map((a) => a.half),
    ['out', 'out', 'out', 'out', 'in', 'in', 'in'], 'the crossfade splits at the midpoint');
  assert.deepEqual(alphas.map((a) => a.alpha), [252, 115, 3, 0, 2, 23, 254],
    'the observed pen alphas are the pinned sine ease at each core progress');
  assert.deepEqual(alphas.map((a) => a.inks.faceAlphas[0]),
    [252, 115, 3, 0, 2, 23, 254],
    'each sampled face alpha is the pinned wrapper alpha');
  assert.deepEqual(alphas.map((a) => a.inks.bandAlphas[0]),
    [252, 115, 3, 0, 2, 23, 254].map((a) => composedAlpha(LABEL_BAND_ALPHA, a)),
    'each sampled band alpha composes the shipped label band with that tick\'s wrapper alpha');
});

test('the RISE registry row has the identical presentation: kind no longer changes it', async () => {
  const alphas = await sweep([1], 0, 1);
  assert.deepEqual(alphas.map((a) => a.page), [0, 0, 0, 0, 1, 1, 1],
    'the first four ticks draw HOME, the rest draw BROWSE');
  assert.deepEqual(alphas.map((a) => a.alpha), [252, 115, 3, 0, 2, 23, 254],
    'the RISE row uses the same sine-eased alphas as the FADE row');
  assert.deepEqual(alphas.map((a) => a.inks.faceAlphas[0]),
    [252, 115, 3, 0, 2, 23, 254],
    'RISE face alphas match the pinned FADE face alphas');
  assert.deepEqual(alphas.map((a) => a.inks.bandAlphas[0]),
    [252, 115, 3, 0, 2, 23, 254].map((a) => composedAlpha(LABEL_BAND_ALPHA, a)),
    'RISE band alphas compose the shipped label band with the same wrapper alphas');
  assert.ok(alphas.every((a) => a.alpha >= 0 && a.alpha <= 255),
    'every pen alpha stays an 8-bit value');
});

test('the shipped guest adds no wasm import for the crossfade', () => {
  const module = entryModule();
  const imports = importNames(module);
  assert.deepEqual(imports, [...EXPECTED_SHIPPED_IMPORTS],
    'the guest still imports only the shipped sketch and Albatross doors');
  assert.equal(imports.length, 39, 'the shipped import set is 33 leafos doors + 6 Albatross doors');
  assert.ok(!imports.some((name) => /transition|bam|cos/.test(name)),
    'no easing, transition or trigonometry door was added');
  assertShippedImportSet(module);
});
