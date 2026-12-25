/* sketch-host.mjs — the Node host import builder for the shipped AS module.
 *
 * The core is instantiated with ZERO imports; only the guest imports. The
 * builder DISCOVERS the module's real import list and binds exactly those
 * names — no phantom bindings from the mapping table, and no silent skip —
 * then asserts that the shipped guest's set is the checked-in forty:
 * thirty-four legacy `leafos` doors (the v8 transform pair, text align, the
 * two queue-step doors PLAYING binds to its control ring, the progress ring's
 * motionTo/motionCancel commands, SETTINGS' two generic setting doors and the
 * one guest→host authored-world publish) plus six `albatross` doors: the three
 * PLAYING uses (duration, position and the play/pause toggle) and the three the
 * SETTINGS ping-pong sector binds (status, start and stop). The second module
 * is deliberate: those doors need a host that bound noctilio's authority /
 * the WEBSITE bridge and are not part of the 86-door `leafos` handshake table.
 * Blob verbs name guest bytes; this builder copies them into the documented
 * core scratch BEFORE the call, so the core only ever sees (ptr, len) in its
 * own linear memory. No clock lives in either wasm module.
 *
 * THE STATE CHANNEL IS THE COPIED-IN DOOR: the core emits its own record into
 * its arena and a guest cannot read another module's memory. The shipped guest
 * asks for LANES through lk_wasm_state_read_lane (the whole-channel
 * lk_wasm_state_read stays in the table for older guests) — same copy shape as
 * the frame door below, and the reason the AS reader never parses pointers.
 * THE FRAME DOOR IS THE ONE COPIED-OUT STREAM (lk_wasm_sketch_stream): the
 * core records every CLOSED segment and the host copies the recorder, because
 * a blit closes its segment and one segment is not a frame.
 * Lane bits and lane opcodes come from the PIN's generated ops_host.mjs, so a
 * host never types a mask, an id or an opcode: `STATE_LANE_*`, `RECORDS`,
 * `encodeRecord` and `decodeRecord` are exported here for that. */
import { OPS, RECORDS, encodeRecord, decodeRecord } from
  '../third_party/kin-engines/kdp/ops/generated/ops_host.mjs';

export { OPS, RECORDS, encodeRecord, decodeRecord };
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { readFileSync } from 'node:fs';
import { mkdtempSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';

export const root = fileURLToPath(new URL('..', import.meta.url));
export const API = JSON.parse(readFileSync(join(root, 'tools', 'sketch-api.json'), 'utf8'));

/* THE HOST HALF of the authored-world door. These are host-side bounds and
 * NAMED REFUSALS, not product C facts: the door is implemented here, so its
 * contract is stated here once. The byte cap must cover the pin's whole
 * record plus its trailing CRC — tests/leafos-abi.test.mjs re-derives that
 * length from RECORDS and refuses a cap that has gone stale. */
export const AUTHORED_BYTES = 128;
export const AUTHORED_REFUSALS = Object.freeze({
  present: -1, len: -2, ptr: -3, absent: -4,
});

/* Documented defaults for the host-fact fields (state_host ids 73, 74,
 * 80..84), matching WEBSITE/apps/store/src/lib/leafos/hostContract.ts
 * HOST_FACT_DEFAULTS as consumed by creativeBridge/wasmPanelHost.hostFacts().
 * An absent lane takes these values, never last tick's confirmed fact. */
export const HOST_FACT_DEFAULTS = Object.freeze({
  media_pos_ms: 0,
  media_dur_ms: -1,
  media_audio_asset: -1,
  media_codec: 0,
  media_bits: 0,
  media_channels: 0,
  media_rate: 0
});
const AUTHORED_REFUSED_PRESENT = AUTHORED_REFUSALS.present;
const AUTHORED_REFUSED_LEN = AUTHORED_REFUSALS.len;
const AUTHORED_REFUSED_PTR = AUTHORED_REFUSALS.ptr;

/* One lane bit per RECORDS row, whose order IS the pinned record-op order.
 * Both the C helper and the AS façade derive their masks the same way, so a
 * new record op moves all three views rather than one hand-typed literal. */
const laneShort = (name) => name.startsWith('state_')
  ? name.slice('state_'.length)
  : name.endsWith('_state')
    ? name.slice(0, -'_state'.length)
    : name;
export const STATE_LANE_MASKS = Object.freeze(Object.fromEntries(
  Object.keys(RECORDS).map((name, i) => [laneShort(name).toUpperCase(), 1 << i])));
assert.deepEqual(Object.keys(STATE_LANE_MASKS).sort(), ['CORE', 'HOST', 'MOTION'],
  'the pin has no core/host/motion lane order for the copy door');
export const STATE_LANE_CORE = STATE_LANE_MASKS.CORE;
export const STATE_LANE_HOST = STATE_LANE_MASKS.HOST;
export const STATE_LANE_MOTION = STATE_LANE_MASKS.MOTION;
const stateOp = (name) => {
  const op = OPS.find((row) => row.name === name);
  assert.ok(op && op.opcode !== undefined, `the pinned table has no ${name} opcode`);
  return op.opcode;
};
export const STATE_CORE_OP = stateOp('state_core');
export const STATE_HOST_OP = stateOp('state_host');
export const MOTION_STATE_OP = stateOp('motion_state');
/* The shipped src/entry.ts closes over exactly these thirty-one verbs. The
 * generated façade declares the full mapping, but asc tree-shakes every
 * uncalled wrapper, so the module's import set — not the façade's source —
 * is the contract.
 *
 * The SET MOVED with the state channel, and each move has a reason:
 *   + lk_wasm_state_read_lane the guest's lane copy door: the core's record
 *                         is in the core's memory, and a sketch asks for only
 *                         the lanes it will read.
 *   + lk_wasm_world_authored the ONE guest→host fact door: the AS store's
 *                         encoded TLV+CRC bytes are published verbatim to
 *                         the host; no field door and no second store.
 *   + lk_wasm_toggle_play Device.togglePlay() stopped synthesising an
 *                         addressless tap, which the core routes BY SCREEN
 *                         and refuses off PLAYING.
 *   + lk_wasm_image_scaled BROWSE and PLAYING blit the cover the SHELL bound,
 *                         and the handle is state_host.cover (id 69): the
 *                         sketch names a binding, it never picks a resource.
 *   - lk_wasm_event       nothing taps any more: the toggle is a verb.
 *   - lk_wasm_sketch_frame the SEGMENT door: a blit closes its segment, so a
 *                         covered frame is several and this one answered the
 *                         LAST of them. The mirror is the WHOLE frame now.
 *   + lk_wasm_screen_req    the one new shipped door: AS resolves page targets
 *                         from the core's nav record and requests them here.
 *   + lk_wasm_sketch_stream the recorder door: every CLOSED segment, framed
 *                         [u16 length][wire] in the order the core closed
 *                         them — the same stream lk_wasm_replay_ops executes,
 *                         so what a mirror consumer reads is what was run.
 *   ~ lk_wasm_text -> lk_wasm_text_p5 at wire v7: the p5 façade now crosses
 *                     the consolidated 12-scalar door (true Q8 em, angle,
 *                     spacing and flags); the retired text door stays exported
 *                     for its own seam but is no longer called by a page.
 *   + lk_wasm_transform / lk_wasm_transform_reset at wire v8: ring labels are
 *                     positioned and rotated by the canvas matrix, composed
 *                     in AS and crossed as one 36-byte blob + one reset.
 *   + lk_wasm_text_align  the one horizontal-align door: CENTRE must be
 *                     emitted so a rotated run is centred in its own frame.
 *   + lk_wasm_motion_to   PLAYING's sampled position is a core-owned LINEAR
 *                     tween, not a per-draw seconds-to-degrees snap.
 *   + lk_wasm_motion_cancel the named refusal on pause/UNKNOWN ends that tween.
 * The transport READS left earlier, for the same reason as this change: they
 * come from the record, which the core rebuilds in every tick, so a sketch has
 * ONE answer to each fact. The six Albatross doors are the exception:
 * they name the host's projection / WEBSITE bridge directly, in their own
 * import module.
 */
export const EXPECTED_SHIPPED_IMPORTS = Object.freeze([
  'lk_wasm_arc_p5', 'lk_wasm_circle', 'lk_wasm_clear', 'lk_wasm_rect',
  'lk_wasm_image', 'lk_wasm_liked_toggle', 'lk_wasm_line',
  'lk_wasm_motion_cancel', 'lk_wasm_motion_ease', 'lk_wasm_motion_to',
  'lk_wasm_nav_event', 'lk_wasm_pop', 'lk_wasm_push',
  'lk_wasm_queue_next', 'lk_wasm_queue_prev',
  'lk_wasm_record_current', 'lk_wasm_ring',
  'lk_wasm_screen_req', 'lk_wasm_seek', 'lk_wasm_seek_set',
  'lk_wasm_setting_get', 'lk_wasm_setting_set',
  'lk_wasm_sketch_begin', 'lk_wasm_sketch_color', 'lk_wasm_sketch_flush',
  'lk_wasm_sketch_stream', 'lk_wasm_state_read_lane', 'lk_wasm_style',
  'lk_wasm_world_authored',
  'lk_wasm_text_align', 'lk_wasm_text_p5', 'lk_wasm_toggle_play',
  'lk_wasm_transform', 'lk_wasm_transform_reset',
  'albatross.alb_as_media_duration', 'albatross.alb_as_media_position',
  'albatross.alb_as_toggle', 'albatross.alb_as_pingpong_start',
  'albatross.alb_as_pingpong_status', 'albatross.alb_as_pingpong_stop'
].map((name) => name.startsWith('albatross.') ? name : `${API.module}.${name}`).sort());
export const ALBATROSS_SHIPPED_IMPORTS = Object.freeze(
  EXPECTED_SHIPPED_IMPORTS.filter((name) => name.startsWith('albatross.')).sort());
/* An unbound host still answers all six doors honestly: UNKNOWN duration,
 * a zero position the page refuses as a pair, and the named control refusal
 * (-1) instead of inventing a flip. Ping-pong has no authority or local
 * exports either: status is inactive (-1) and both controls refuse (-1).
 * A host that bound the authority / bridge supplies its own overrides. */
export const UNBOUND_ALBATROSS = Object.freeze({
  alb_as_media_duration: () => -1,
  alb_as_media_position: () => 0,
  alb_as_toggle: () => -1,
  alb_as_pingpong_status: () => -1,
  alb_as_pingpong_start: () => -1,
  alb_as_pingpong_stop: () => -1
});
export const EXPECTED_IMPORTS = EXPECTED_SHIPPED_IMPORTS;
export const CORE_WASM = join(root, 'dist', 'leafos-core.wasm');

/* A host map must name EXACTLY the doors the guest imports: a partial map
 * used to inherit UNBOUND_ALBATROSS answers, so a proof of a bound authority
 * could pass on an honest -1. The optional `claimed` list names the doors a
 * test says it bound; none of those may still be the unbound default.
 * A test that does not care about a door still says so with an explicit
 * wrapper around the unbound answer. */
export function assertExactAlbatrossMap(module, supplied, claimed = []) {
  const imported = WebAssembly.Module.imports(module)
    .filter((i) => i.module === 'albatross')
    .map((i) => i.name).sort();
  const named = Object.keys(supplied).sort();
  assert.deepEqual(named, imported,
    `the Albatross map must name exactly the imported doors (${imported.join(', ')})`);
  for (const name of imported) {
    assert.equal(typeof supplied[name], 'function', `${name}: no host binding`);
  }
  for (const name of claimed) {
    assert.notEqual(supplied[name], UNBOUND_ALBATROSS[name],
      `${name}: a bound-authority claim cannot rest on the UNBOUND default`);
  }
}

/* THE ONE asc DEFINITION for the shipped guest. `scripts/build-creative-guest.mjs`
 * (the artefact build) and `compileSketch` below (the test builds) MUST compile
 * with the same compiler and the same base flags: a second copy of this argv is
 * how the guest a test proves and the guest that ships drift apart, and the
 * artefact script's difference from these is exactly the two memory flags it
 * appends (fixed linear memory — see that file).
 *
 * `--runtime stub` emits no runtime library and `--use abort=`/`--use trace=`
 * leave those two runtime hooks unbound, so the module imports the 31 sketch
 * doors and NOTHING from `env` — the difference between a guest a WAMR host can
 * bind and one that needs a JS shim. */
export const ASC = join(root, 'node_modules', '.bin', 'asc');
export const ASC_BASE_ARGS = Object.freeze([
  '--runtime', 'stub', '--use', 'abort=', '--use', 'trace='
]);

/* THE CORE THE GUEST PROOFS RUN AGAINST IS THE PUBLISHED ARTEFACT.
 *
 * This used to compile product C sources from THIS tree into a scratch wasm,
 * because the local core had doors the pin had not published. The local C core
 * is going away: the proof surface is the pinned wasm for the stable doors,
 * and the AS store / generated views for the facts a C producer used to emit.
 * A guest fact a gate needs that the pin cannot emit is now WRITTEN into the
 * state lane by `withStateLanes` below from the generated record, never by a
 * scratch C build. `outDir` is accepted so callers need no second shape; it
 * is not used, because there is nothing to build. */
export function buildCore(_outDir = undefined) {
  return CORE_WASM;
}

/* Build one LANE — [record op, u8 payload length, TLVs] — from the pin's own
 * record rows. Ids and widths come from RECORDS/encodeRecord; only the lane
 * opcode comes from the generated ops table through stateOp above. This is the
 * host half of the state channel: a gate states its facts and the bytes are
 * encoded exactly as the pin defines them. */
export function stateLane(name, fields = {}) {
  const op = name === 'state_core' ? STATE_CORE_OP
    : name === 'state_host' ? STATE_HOST_OP
      : name === 'motion_state' ? MOTION_STATE_OP
        : assert.fail(`no generated record lane named ${name}`);
  const payload = encodeRecord(name, fields);
  if (payload.length > 255) assert.fail(`${name} lane is too long for its u8 length`);
  return Uint8Array.from([op, payload.length, ...payload]);
}

/* A core-like host whose state lanes are AUTHORED FROM THE GENERATED VIEW.
 * All drawing doors stay on the published wasm; only the three state readback
 * functions are replaced, and only for this host object. `absent` is the named
 * no-record answer: a zero length and a zero pointer, never a screen-0 record.
 * The lane bytes live in the host scratch above __heap_base, so no test writes
 * into the core's own arena. */
export function withStateLanes(core, { coreFields = {}, hostFields, motionFields, absent = false } = {}) {
  if (absent) {
    return { ...core, exports: {
      ...core.exports,
      lk_wasm_state_ptr: () => 0,
      lk_wasm_state_len: () => 0,
      lk_wasm_state_core_len: () => 0,
    } };
  }
  const coreLane = stateLane('state_core', coreFields);
  const hostLane = hostFields === undefined ? null : stateLane('state_host', hostFields);
  const motionLane = motionFields === undefined ? null : stateLane('motion_state', motionFields);
  const total = coreLane.length + (hostLane?.length ?? 0) + (motionLane?.length ?? 0);
  const at = core.exports.lk_wasm_heap_base() >>> 0;
  const need = at + total;
  if (need > core.exports.memory.buffer.byteLength) {
    core.exports.memory.grow(Math.ceil((need - core.exports.memory.buffer.byteLength) / 65536));
  }
  const bytes = new Uint8Array(core.exports.memory.buffer);
  bytes.set(coreLane, at);
  let p = at + coreLane.length;
  if (hostLane) { bytes.set(hostLane, p); p += hostLane.length; }
  if (motionLane) bytes.set(motionLane, p);
  return { ...core, exports: {
    ...core.exports,
    lk_wasm_state_ptr: () => at,
    lk_wasm_state_len: () => total,
    lk_wasm_state_core_len: () => coreLane.length,
  } };
}

export function compileSketch(source, label = 'sketch') {
  assert.ok(readFileSync, 'node fs is available');
  const dir = mkdtempSync(join(tmpdir(), `leafos-${label}-`));
  const out = join(dir, `${label}.wasm`);
  const result = spawnSync(ASC, [source, '--outFile', out, ...ASC_BASE_ARGS],
                           { cwd: root, encoding: 'utf8', maxBuffer: 32 * 1024 * 1024 });
  assert.equal(result.status, 0, `asc failed for ${source}:\n${result.stdout}\n${result.stderr}`);
  return out;
}

export function assertCoreFreestanding(module) {
  assert.deepEqual(WebAssembly.Module.imports(module), [],
    'the core must stay freestanding: the WAMR host supplies nothing');
}

export async function createCore(wasmPath = CORE_WASM) {
  const module = new WebAssembly.Module(readFileSync(wasmPath));
  assertCoreFreestanding(module);
  const exports = (await WebAssembly.instantiate(module, {})).exports;
  assert.equal(exports.lk_wasm_init(), 1, 'lk_wasm_init must carve the core arena');
  const scratchPtr = exports.lk_wasm_sketch_scratch_ptr() >>> 0;
  const scratchCap = exports.lk_wasm_sketch_scratch_cap() | 0;
  assert.ok(scratchPtr > 0 && scratchCap >= 4096, 'the core scratch is unusable');
  return { module, exports, scratchPtr, scratchCap };
}

export function importNames(module) {
  return WebAssembly.Module.imports(module)
    .map((i) => `${i.module}.${i.name}`).sort();
}

/* Named assertion, shared by the page, World, replay and byte-proof gates:
 * the module either imports the shipped thirty-four + six or the test fails
 * by name with the actual and expected sets in the diff. */
export function assertShippedImportSet(module) {
  assert.deepEqual(importNames(module), [...EXPECTED_SHIPPED_IMPORTS],
    'the shipped AS module must import exactly the 34 sketch doors and the 6 Albatross doors');
}

/* Arm the capture recorder at a segment boundary, pointing at the core's OWN
 * recorder buffer. Both frame-start doors (begin, the probe's capture_open)
 * come through here so there is ONE install order: close the segment the core
 * left open — empty at init, and a closed empty segment paints and records
 * nothing — then install, which is the only public frame_seq rewind. */
function openCaptureStream(core, door) {
  assert.equal(core.exports.lk_wasm_sketch_flush(), 0,
    `${door}: could not close the segment`);
  const rc = core.exports.lk_wasm_sketch_capture_set(
    core.exports.lk_wasm_sketch_capture_ptr() >>> 0,
    core.exports.lk_wasm_sketch_capture_cap() | 0);
  assert.equal(rc, 0, `${door}: the door refused to install`);
  return 0;
}

/* Instantiate a compiled AS module against one core. The module's own imports
 * drive the binding: each is mapped by tools/sketch-api.json, checked against
 * the core's exports (or the two host helpers), and nothing else is installed.
 * `expected` defaults to the shipped thirty-four; pass a different list for a
 * deliberately narrower probe. `extraImports.albatross` binds the host's
 * authority for a caller test and MUST name every imported door (no default
 * merge); without it the doors answer UNKNOWN and the control door returns
 * the named refusal. `crossings`
 * counts every host call, so the bench reports the real crossing count instead
 * of guessing from source text. `hostHooks` wraps a host FUNCTION BEFORE the
 * instance is made (a later assignment to sketch.host is too late: wasm holds
 * the function it was instantiated with), so a gate can observe call arguments
 * or replace one door's answer without touching the other bindings. */
export async function instantiateSketch(moduleOrPath, core,
                                        expected = EXPECTED_SHIPPED_IMPORTS,
                                        extraImports = {},
                                        hostHooks = {}) {
  const module = typeof moduleOrPath === 'string'
    ? new WebAssembly.Module(readFileSync(moduleOrPath))
    : moduleOrPath;
  const discovered = WebAssembly.Module.imports(module);
  const imports = discovered.map((i) => `${i.module}.${i.name}`).sort();
  if (expected !== null) {
    assert.deepEqual(imports, [...expected],
      'the guest import set differs from the expected one');
  }
  assert.ok(discovered.every((i) => i.kind === 'function'),
    'a non-function import crossed the guest boundary');

  let guest = null;
  const crossings = { total: 0, byName: {} };
  const host = {};
  const count = (name) => {
    crossings.total++;
    crossings.byName[name] = (crossings.byName[name] ?? 0) + 1;
  };
  const mapped = new Map([...API.imports, ...API.hostImports]
    .map((entry) => [entry.export, entry]));

  for (const i of discovered) {
    if (i.module !== API.module) continue;
    assert.equal(Object.hasOwn(host, i.name), false, `duplicate import ${i.name}`);
    const entry = mapped.get(i.name);
    assert.ok(entry, `no sketch-api.json mapping for ${i.module}.${i.name}`);
    if (entry.kind === 'blob') {
      assert.deepEqual(entry.externParams.slice(0, 2).map(([name]) => name),
                       ['ptr', 'len'], `${i.name}: a blob must lead with (ptr, len)`);
      const fn = core.exports[i.name];
      assert.equal(typeof fn, 'function', `${i.name} is not exported by the core`);
      host[i.name] = (ptr, len, ...rest) => {
        const n = len | 0;
        assert.ok(n >= 0 && n <= core.scratchCap,
          `${i.name}: guest blob of ${n} B exceeds the core scratch`);
        new Uint8Array(core.exports.memory.buffer, core.scratchPtr, n)
          .set(new Uint8Array(guest.memory.buffer, ptr >>> 0, n));
        count(i.name);
        return fn(core.scratchPtr, n, ...rest);
      };
    } else if (i.name === 'lk_wasm_sketch_begin') {
      /* THE FRAME'S OP STREAM STARTS HERE. Install the WHOLE-FRAME recorder in
       * the core's OWN capture buffer — never the blob scratch, which text and
       * resourceChunk staging overwrite mid-frame and would cut a recorded
       * segment's length field. The flush first is what makes the install
       * legal: lk_sketch_capture_set refuses mid-segment, and the segment
       * lk_init leaves open is EMPTY, so closing it paints and records
       * nothing. An installed door also rewinds frame_seq to 0, which is the
       * one public seq rewind the page frames are numbered by. */
      host[i.name] = () => {
        count(i.name);
        return openCaptureStream(core, 'lk_wasm_sketch_begin');
      };
    } else if (i.name === 'lk_wasm_sketch_capture_open') {
      /* The probe door: the same install, named separately so a recorder test
       * can say which door it drove. */
      host[i.name] = () => {
        count(i.name);
        return openCaptureStream(core, 'lk_wasm_sketch_capture_open');
      };
    } else if (i.name === 'lk_wasm_sketch_stream') {
      /* THE WHOLE FRAME. Every CLOSED segment is a [u16 length][wire frame]
       * record in the recorder begin() installed. Sprite and image verbs close
       * mid-frame, so ONE segment is not a frame: a copy of the segment door's
       * kind hands back the ops after the cover and none of the cover. A
       * sticky overflow refuses the copy instead of handing back a prefix. */
      host[i.name] = (ptr, cap) => {
        count(i.name);
        const len = core.exports.lk_wasm_sketch_capture_len() | 0;
        assert.equal(core.exports.lk_wasm_sketch_capture_overflow(), 0,
          'the core capture stream overflowed its recorder');
        if (len <= 0) return 0;
        const coreCap = core.exports.lk_wasm_sketch_capture_cap() | 0;
        assert.ok(coreCap > 0 && len <= coreCap,
          `lk_wasm_sketch_stream: ${len} B of capture exceeds the ${coreCap} B recorder`);
        if (len > (cap | 0)) return -(len + 1);
        const src = core.exports.lk_wasm_sketch_capture_ptr() >>> 0;
        assert.ok(src + len <= core.exports.memory.buffer.byteLength,
          'lk_wasm_sketch_stream: capture overruns core memory');
        assert.ok((ptr >>> 0) + len <= guest.memory.buffer.byteLength,
          'lk_wasm_sketch_stream: capture overruns guest memory');
        new Uint8Array(guest.memory.buffer, ptr >>> 0, len)
          .set(new Uint8Array(core.exports.memory.buffer, src, len));
        return len;
      };
    } else if (i.name === 'lk_wasm_state_read') {
      /* The whole-channel door, kept for older guests: copy what the core
       * emitted this tick. A buffer too small refuses with a negative length
       * rather than a prefix no reader could bound. */
      host[i.name] = (ptr, cap) => {
        count(i.name);
        const src = core.exports.lk_wasm_state_ptr() >>> 0;
        const len = core.exports.lk_wasm_state_len() | 0;
        if (src === 0 || len <= 0) return 0;
        if (len > (cap | 0)) return -(len + 1);
        new Uint8Array(guest.memory.buffer, ptr >>> 0, len)
          .set(new Uint8Array(core.exports.memory.buffer, src, len));
        return len;
      };
    } else if (i.name === 'lk_wasm_state_read_lane') {
      /* The lane copy door: walk the SAME lane headers the core wrote and copy
       * whole lanes, in table order, into the guest's bytes. Only CORE|HOST
       * and MOTION are accepted — the two shapes the generated reader can walk.
       * Zero, unknown bits and a skipped host lane are REFUSED (-1) rather than
       * handed back as a buffer no reader can parse. */
      host[i.name] = (ptr, cap, mask) => {
        count(i.name);
        const pair = STATE_LANE_CORE | STATE_LANE_HOST;
        const bits = mask | 0;
        if (bits !== pair && bits !== STATE_LANE_MOTION) return -1;
        const src = core.exports.lk_wasm_state_ptr() >>> 0;
        const total = core.exports.lk_wasm_state_len() | 0;
        if (src === 0 || total <= 0) return 0;
        const srcBytes = new Uint8Array(core.exports.memory.buffer, src, total);
        const laneLen = (at, op) => {
          if (at < 0 || at + 2 > total || srcBytes[at] !== op) return 0;
          const n = srcBytes[at + 1];
          return at + 2 + n <= total ? 2 + n : 0;
        };
        const coreLen = core.exports.lk_wasm_state_core_len() | 0;
        const hostLen = laneLen(coreLen, STATE_HOST_OP);
        if (coreLen === 0 || coreLen + hostLen > total) return 0;
        let at = 0;
        let need = coreLen + hostLen;
        if (bits === STATE_LANE_MOTION) {
          at = coreLen + hostLen;
          need = laneLen(at, MOTION_STATE_OP);
        }
        if (need === 0 || at + need > total) return 0;
        if ((cap | 0) < 0 || (cap | 0) < need) return -(need + 1);
        new Uint8Array(guest.memory.buffer, ptr >>> 0, need)
          .set(srcBytes.subarray(at, at + need));
        return need;
      };
    } else if (i.name === 'lk_wasm_world_authored') {
      /* The one guest→host authored fact door: copy the guest's OWN encoded
       * record out verbatim and keep it as the host's published world. The
       * native helper does the same copy into one bridge record; a refusal
       * names why and leaves the last published bytes alone. */
      host[i.name] = (ptr, len, present) => {
        count(i.name);
        const n = len | 0;
        if (present !== 0 && present !== 1) return AUTHORED_REFUSED_PRESENT;
        if (n < 0 || n > AUTHORED_BYTES) return AUTHORED_REFUSED_LEN;
        if (((ptr >>> 0) + n) > guest.memory.buffer.byteLength)
          return AUTHORED_REFUSED_PTR;
        host[i.name].published = {
          len: n,
          present,
          bytes: new Uint8Array(guest.memory.buffer, ptr >>> 0, n).slice(),
        };
        return n;
      };
    } else if (i.name === 'lk_wasm_sketch_frame') {
      /* THE SEGMENT DOOR, still bound: a consumer that asks for it still gets
       * the last CLOSED segment — the shipped entry no longer imports it, and
       * a mirror built from it is truncated by every mid-frame blit.
       *
       * The C mirror is a bare segment (six-byte wire header + ops). The
       * retired AS writer exposed it WITH the little-endian u16 segment size
       * that lk_sketch_replay expects. This door restores that framing so the
       * guest's ops buffer is byte-identical to the pre-migration one and the
       * one replay executor accepts it unchanged. */
      host[i.name] = (ptr, cap) => {
        count(i.name);
        const src = core.exports.lk_wasm_sketch();
        const len = core.exports.lk_wasm_sketch_len() | 0;
        if (len <= 0) return 0;
        assert.ok(len <= 0xffff, 'the C segment cannot fit the u16 wire size');
        const wireLen = len + 2;
        if (wireLen > (cap | 0)) return -(wireLen + 1);
        const dst = new Uint8Array(guest.memory.buffer, ptr >>> 0, wireLen);
        dst[0] = len & 0xff;
        dst[1] = (len >>> 8) & 0xff;
        dst.set(new Uint8Array(core.exports.memory.buffer, src >>> 0, len), 2);
        return wireLen;
      };
    } else {
      const fn = core.exports[i.name];
      assert.equal(typeof fn, 'function', `${i.name} is not exported by the core`);
      host[i.name] = (...args) => {
        count(i.name);
        return fn(...args);
      };
    }
  }

  for (const [name, wrap] of Object.entries(hostHooks)) {
    assert.ok(Object.hasOwn(host, name),
      `host hook ${name}: the guest did not import that door`);
    assert.equal(typeof wrap, 'function', `host hook ${name}: not a function`);
    host[name] = wrap(host[name]);
  }

  /* The second namespace is only for the deliberate Albatross doors. Its
   * names come from the module's own imports, never from the mapping table, so
   * a guest that imports an unlisted door fails here instead of binding a stub. */
  const albatross = {};
  /* Exact maps only: no silent merge with UNBOUND_ALBATROSS, so a missing
   * binding is a binding failure rather than an -1 that a claim can hide in. */
  if (extraImports.albatross)
    assertExactAlbatrossMap(module, extraImports.albatross, extraImports.claim ?? []);
  const supplied = extraImports.albatross ?? UNBOUND_ALBATROSS;
  for (const i of discovered) {
    if (i.module !== 'albatross') continue;
    const name = `albatross.${i.name}`;
    assert.ok(ALBATROSS_SHIPPED_IMPORTS.includes(name),
      `no shipped Albatross door named ${name}`);
    const fn = supplied[i.name];
    assert.equal(typeof fn, 'function', `${name}: no host binding`);
    albatross[i.name] = (...args) => {
      count(i.name);
      return fn(...args);
    };
  }

  const instance = await WebAssembly.instantiate(module,
    { [API.module]: host, albatross });
  guest = instance.exports;
  assert.equal(typeof guest.memory, 'object', 'the guest has no linear memory');
  return { module, exports: guest, imports, crossings, host };
}

export function frameBytes(sketch, len) {
  return Uint8Array.from(new Uint8Array(sketch.exports.memory.buffer,
                                        sketch.exports.ops_ptr() >>> 0, len | 0));
}

/* THE SHELL'S HALF of the state channel, the way a real shell does it: encode a
 * state_host record with the PIN's own encoder (ids and widths never typed
 * here) and hand it to the core's append door, which validates the walk before
 * a byte lands. `fg`/`bg`/`accent` are packed RGBA words (r | g<<8 | b<<16 |
 * a<<24), `layers` packs one byte per layer gate, `label` is drawn as UTF-8,
 * and `cover` is the resource handle the shell bound. The core's own lane is
 * untouched by construction, and the next tick clears this one. */
/* The host words pack r in the LOW byte (g << 8, b << 16, a << 24), which is
 * the one packing the wire and the AS reader share. */
export function rgba(r, g, b, a = 255) {
  return ((r & 0xff) | ((g & 0xff) << 8) | ((b & 0xff) << 16) | ((a & 0xff) << 24)) >>> 0;
}

export function appendStateHost(core, values = {}) {
  const rec = encodeRecord('state_host', {
    fg: values.fg ?? rgba(250, 250, 250),
    bg: values.bg ?? rgba(0, 0, 0),
    accent: values.accent ?? rgba(80, 140, 255),
    layers: values.layers ?? 0x01010101,
    label: values.label ?? 'KIN',
    /* Undefined is OMITTED, not zero: a record with no cover field is "the
     * shell bound no resource", which is the path a page must not blit. */
    cover: values.cover,
    /* Extended media/queue model fields (state_host ids 70..84). The shell
     * mirrors the leafOS-authored fields verbatim and supplies the host-fact
     * fields from the audible player; these defaults are the documented
     * absent-lane defaults (idle, no cursor, unknown duration, no asset). */
    media_status: values.mediaStatus ?? 0,
    media_release_id: values.mediaReleaseId ?? 0,
    media_track_no: values.mediaTrackNo ?? 0,
    media_pos_ms: values.mediaPosMs ?? HOST_FACT_DEFAULTS.media_pos_ms,
    media_dur_ms: values.mediaDurMs ?? HOST_FACT_DEFAULTS.media_dur_ms,
    queue_index: values.queueIndex ?? 0xffff,
    queue_count: values.queueCount ?? 0,
    queue_repeat: values.queueRepeat ?? 0,
    queue_context: values.queueContext ?? 0,
    media_refusal: values.mediaRefusal ?? 0,
    media_audio_asset: values.mediaAudioAsset ?? HOST_FACT_DEFAULTS.media_audio_asset,
    media_codec: values.mediaCodec ?? HOST_FACT_DEFAULTS.media_codec,
    media_bits: values.mediaBits ?? HOST_FACT_DEFAULTS.media_bits,
    media_channels: values.mediaChannels ?? HOST_FACT_DEFAULTS.media_channels,
    media_rate: values.mediaRate ?? HOST_FACT_DEFAULTS.media_rate
  });
  const at = core.exports.lk_wasm_heap_base() >>> 0;
  const mem = new Uint8Array(core.exports.memory.buffer);
  if (at + rec.length > mem.byteLength) core.exports.memory.grow(1);
  new Uint8Array(core.exports.memory.buffer).set(rec, at);
  const rc = core.exports.lk_wasm_state_host(at, rec.length);
  assert.ok(rc >= 0, `lk_wasm_state_host refused the shell's record: ${rc}`);
  return rc;
}

/* The core's own lane, decoded with the pin's reader: what a consumer asserts
 * against, by field NAME. */
export function decodeStateCore(core) {
  const at = core.exports.lk_wasm_state_ptr() >>> 0;
  const len = core.exports.lk_wasm_state_core_len() | 0;
  if (at === 0 || len < 2) return null;
  const lane = new Uint8Array(core.exports.memory.buffer, at, len);
  return decodeRecord('state_core', lane.subarray(2)).fields;
}
