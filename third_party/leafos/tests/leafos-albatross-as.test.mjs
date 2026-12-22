// leafos-albatross-as.test.mjs — the AS caller slice of the Albatross binding.
//
// A real asc-compiled guest (tests/fixtures/as-albatross-sketch.ts) calls the
// thin AS surface in src/albatross.ts. This row proves the guest uses the six
// named doors in order, passes the canonical key, and never coerces the
// authority's UNKNOWN (-1 ms) into a measured 0 second.
//
// The OLD host was a C fixture compiled against libleafos_core.a and noctilio's
// transport.c: every call was replayed into native state before answering.
// The C core is going away. The host answers are now taken from the PUBLISHED
// core wasm itself — `lk_wasm_alb_ms_to_s` converts once, `lk_wasm_media_set`
// owns the duration/position pair and its readbacks — with the two
// deliberately-unmounted pack readbacks answered by their named refusals.
// No state machine is reimplemented in JS: the authority is the pinned bytes.
import assert from 'node:assert/strict';
import test from 'node:test';
import { readFileSync, mkdtempSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, relative } from 'node:path';
import {
  assertExactAlbatrossMap, compileSketch, createCore
} from '../tools/sketch-host.mjs';
import { root } from './harness.mjs';

const GUEST = join(root, 'tests', 'fixtures', 'as-albatross-sketch.ts');
const RELEASE_ID = 0x4b494e55;   /* KINU, the canonical key in the fixture */
const TRACK_NO = 7;
const UNKNOWN_MS = -1;
const KNOWN_DURATION_MS = 65000;
const ALL_BITS = 127;

test('an AS sketch calls the canonical key and refuses unknown time through the one authority', async () => {
  const module = new WebAssembly.Module(readFileSync(compileSketch(GUEST, 'albatross-as')));
  const discovered = WebAssembly.Module.imports(module);
  const names = discovered.map((i) => `${i.module}.${i.name}`).sort();
  const DOORS = ['alb_as_load', 'alb_as_media_duration', 'alb_as_media_position',
    'alb_as_current_audio', 'alb_as_record_ordinal', 'alb_as_resume'];
  assert.deepEqual(names, DOORS.map((name) => `albatross.${name}`).sort(),
    'the sketch must import exactly the six AS-facing Albatross doors');
  assert.ok(discovered.every((i) => i.kind === 'function' && i.module === 'albatross'),
    'a non-function import or a core sketch door crossed the guest boundary');

  const core = await createCore();
  const e = core.exports;
  const calls = [];
  const results = [];
  /* Every host door is a thin projection of the published core's own words.
   * The ms→s conversion is the core's additive door, NOT a JS division, so
   * UNKNOWN stays -1 exactly as the authority declared it. */
  const host = {
    alb_as_load: (releaseId, trackNo, durationMs, positionMs) => {
      const args = [releaseId, trackNo, durationMs, positionMs];
      calls.push(`load ${args.join(' ')}`);
      if (positionMs < 0) { results.push('load 0'); return 0; }
      const seconds = (ms) => ms < 0 ? -1 : e.lk_wasm_alb_ms_to_s(ms | 0);
      e.lk_wasm_media_set(seconds(durationMs), seconds(positionMs));
      results.push(`load 1`);
      return 1;
    },
    alb_as_media_duration: () => {
      calls.push('media_duration');
      const value = e.lk_wasm_media_duration();
      results.push(`media_duration ${value}`);
      return value;
    },
    alb_as_media_position: () => {
      calls.push('media_position');
      const value = e.lk_wasm_media_position();
      results.push(`media_position ${value}`);
      return value;
    },
    alb_as_current_audio: () => {
      calls.push('current_audio');
      results.push('current_audio 0'); // no pack mounted: no descriptor
      return 0;
    },
    alb_as_record_ordinal: () => {
      calls.push('record_ordinal');
      results.push('record_ordinal -1'); // a track number is not a record ordinal
      return -1;
    },
    alb_as_resume: () => {
      calls.push('resume');
      const len = e.lk_wasm_user_save();
      const ok = e.lk_wasm_user_load(len) === 0;
      results.push(`resume 0 ${RELEASE_ID} ${TRACK_NO} 0 ${ok ? 1 : 0}`);
      return ok ? 1 : 0;
    },
  };
  assertExactAlbatrossMap(module, host, DOORS);
  const guest = (await WebAssembly.instantiate(module, { albatross: host })).exports;
  const bits = guest.present();
  assert.equal(bits, ALL_BITS,
    `the AS sketch did not see every projected fact (bits=${bits}, 0b${bits.toString(2)})`);

  /* The CALL LOG proves the sketch used every door, with the canonical key,
   * and that the UNKNOWN-position load was refused instead of invented. */
  assert.deepEqual(calls, [
    `load ${RELEASE_ID} ${TRACK_NO} ${UNKNOWN_MS} 0`,
    'media_duration',
    'media_position',
    'current_audio',
    'record_ordinal',
    'resume',
    `load ${RELEASE_ID} ${TRACK_NO} ${KNOWN_DURATION_MS} ${UNKNOWN_MS}`,
  ], 'the guest did not call the six doors in order with the canonical key');
  assert.deepEqual(results, [
    'load 1',
    'media_duration -1',      // UNKNOWN duration is NOT 0 s
    'media_position 0',
    'current_audio 0',
    'record_ordinal -1',
    `resume 0 ${RELEASE_ID} ${TRACK_NO} 0 1`,
    'load 0',
  ], 'the core did not project the guest\'s calls as named');
  assert.equal(e.lk_wasm_alb_ms_to_s(KNOWN_DURATION_MS), 65,
    'the pinned ms→s door converts once, in the host core');
  console.log(`ALBATROSS_AS ${calls.length} calls, ${results.length} named results, ` +
              `bits=${bits}, core=published`);
});

/* The ping-pong additions are guest imports only. A separate asc-compiled
 * caller proves the three new names are the ones crossed, and that the i32
 * arguments and the named refusal arrive unchanged from the bridge. No core
 * door table, generated façade or handshake is involved: the probe's import
 * list is the whole contract. */
test('an AS caller maps ping-pong status/start/stop to the three bridge doors', async () => {
  const scratch = mkdtempSync(join(tmpdir(), 'leafos-albatross-pingpong-'));
  try {
    const source = readFileSync(join(root, 'src', 'albatross.ts'), 'utf8');
    for (const name of ['alb_as_pingpong_status', 'alb_as_pingpong_start',
                        'alb_as_pingpong_stop']) {
      assert.match(source, new RegExp(
        `@external\\(\"albatross\", \"${name}\"\\)`),
      `src/albatross.ts must hand-declare the bridge door ${name}`);
    }
    assert.match(source, /WEBSITE bridge contract/,
      'the declarations must name the bridge whose doors they are');
    const api = JSON.parse(readFileSync(join(root, 'tools', 'sketch-api.json'), 'utf8'));
    assert.equal([...api.imports, ...api.hostImports]
      .filter((entry) => /pingpong/.test(entry.export)).length, 0,
    'a ping-pong door is a guest import, never a core sketch door');

    let rel = relative(scratch, join(root, 'src', 'albatross')).replace(/\.ts$/, '');
    if (!rel.startsWith('.')) rel = `./${rel}`;
    const guestFile = join(scratch, 'pingpong-probe.ts');
    writeFileSync(guestFile,
      `import { Albatross } from ${JSON.stringify(rel)};\n` +
      'export function pingpong(fadeMs: i32, status: i32): i32 {\n' +
      '  const a = new Albatross();\n' +
      '  if (a.pingpongStatus() == status) {\n' +
      '    return status < 0 ? a.pingpongStart(0, fadeMs) : a.pingpongStop();\n' +
      '  }\n' +
      '  return -99;\n' +
      '}\n');
    const wasm = compileSketch(guestFile, 'albatross-pingpong');
    const module = new WebAssembly.Module(readFileSync(wasm));
    const discovered = WebAssembly.Module.imports(module);
    assert.deepEqual(discovered.map((i) => `${i.module}.${i.name}`).sort(),
      ['albatross.alb_as_pingpong_start', 'albatross.alb_as_pingpong_status',
        'albatross.alb_as_pingpong_stop'],
      'the AS caller must import exactly the three ping-pong bridge doors');
    assert.ok(discovered.every((i) => i.kind === 'function'),
      'a ping-pong door must be a function import');

    const calls = [];
    let statusAnswer = -1;
    const host = {
      alb_as_pingpong_status: (...args) => {
        calls.push(['status', ...args]);
        return statusAnswer;
      },
      alb_as_pingpong_start: (...args) => {
        calls.push(['start', ...args]);
        return -1; // NO_AUTHORITY when the pinned wasm lacks the local exports
      },
      alb_as_pingpong_stop: (...args) => {
        calls.push(['stop', ...args]);
        return 0;
      },
    };
    assertExactAlbatrossMap(module, host,
      ['alb_as_pingpong_status', 'alb_as_pingpong_start', 'alb_as_pingpong_stop']);
    const guest = (await WebAssembly.instantiate(module, { albatross: host })).exports;
    assert.equal(guest.pingpong(4200, -1), -1,
      'the guest passes the bridge refusal through unchanged');
    assert.deepEqual(calls, [['status'], ['start', 0, 4200]],
      'status -1 starts from track 0 with fade_ms = 4200, in that order');

    calls.length = 0;
    statusAnswer = 1;
    assert.equal(guest.pingpong(4200, 1), 0,
      'an active status stops through the same surface');
    assert.deepEqual(calls, [['status'], ['stop']],
      'an active status must stop, never start a second loop');
    console.log('ALBATROSS_PINGPONG_AS 3 doors, start(0,4200) refused, stop on active');
  } finally {
    rmSync(scratch, { recursive: true, force: true });
  }
});
