// leafos-albatross-player.test.mjs — the SHIPPED guest as an Albatross caller.
//
// The fixture AS sketch proves as/albatross.ts in isolation; this row proves the
// player that actually ships. It compiles as/entry.ts, binds the two doors the
// PLAYING page imports to the native host fixture (noctilio's one authority +
// the leafOS projection), and replays the guest's OWN call log one line at a
// time into that fixture. The leafOS core is a second, independent instance:
// its media pair is deliberately DIFFERENT from the projected one, so a frame
// that moves only when the guest calls the doors cannot pass by drawing the
// core's old facts.
//
// The canonical key belongs to the host, never to a page: the fixture's load
// line is the first line of the replay log and is asserted with the guest's
// calls. UNKNOWN time is a named answer (-1), and the page must fall back to
// the core record instead of printing a measured-looking zero.
import assert from 'node:assert/strict';
import test from 'node:test';
import { spawnSync } from 'node:child_process';
import { existsSync, mkdtempSync, readFileSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';
import {
  compileSketch, buildCore, createCore, instantiateSketch, assertShippedImportSet,
  appendStateHost, frameBytes, rgba, UNBOUND_ALBATROSS
} from '../tools/sketch-host.mjs';
import { parsePageRing } from '../tools/parse-page-ring.mjs';

const root = fileURLToPath(new URL('..', import.meta.url));
const NOCTILIO = join(process.env.LEAFOS_KIN_ENGINES_DIR ??
  join(root, 'third_party', 'kin-engines'), 'noctilio');
const TRANSPORT_C = join(NOCTILIO, 'src', 'core', 'transport.c');
const ADAPTER = join(root, 'tests', 'fixtures', 'albatross_binding.c');
const HOST_C = join(root, 'tests', 'fixtures', 'albatross_as_host.c');
const ENTRY = join(root, 'as', 'entry.ts');
const CC = process.env.CC ?? 'clang';
const ci = /^(1|true|yes|on)$/i.test(process.env.CI ?? '');
const kinEngines = process.env.LEAFOS_KIN_ENGINES_DIR ??
  join(root, 'third_party', 'kin-engines');

const RELEASE_ID = 0x4b494e55;          /* KINU: the fixture's canonical key */
const TRACK_NO = 7;
const PROJECTED_DURATION_MS = 65000;    /* 65 whole seconds at the door */
const PROJECTED_POSITION_MS = 26000;    /* 26 whole seconds at the door */
const CORE_DURATION_S = 30;             /* the core's DIFFERENT answer */
const CORE_POSITION_S = 5;
const SCREEN_PLAYING = 2;
const EV_TAP = 2;                       /* LK_EV_TAP */
const LK_NAV_HIT_SECTOR = 1;
const RING_RADIUS = 130;                /* outside the wedge band, in the ring */

function run(command, args, options = {}) {
  const r = spawnSync(command, args, {
    cwd: root, encoding: 'utf8', maxBuffer: 32 * 1024 * 1024, ...options
  });
  if (r.error) throw r.error;
  return r;
}

function ok(command, args, options = {}) {
  const r = run(command, args, options);
  assert.equal(r.status, 0,
    `${command} ${args.join(' ')} failed:\n${r.stdout ?? ''}\n${r.stderr ?? ''}`);
  assert.equal(r.stderr, '', `${command} wrote to stderr: ${r.stderr}`);
  return r.stdout;
}

function missingTool(name) {
  const r = spawnSync(name, ['--version'], { stdio: 'ignore' });
  return Boolean(r.error) || r.status !== 0;
}

const toolchainMissing = missingTool('cmake') || missingTool(CC);

function buildHost(binary, scratch) {
  const buildDir = join(scratch, 'build');
  ok('cmake', ['-S', root, '-B', buildDir, '-DCMAKE_BUILD_TYPE=Release']);
  ok('cmake', ['--build', buildDir, '--target', 'leafos_core', '-j']);
  const include = [
    join(root, 'include'), join(root, 'include', 'leafos'), join(root, 'src'),
    join(root, 'src', 'screens'), join(root, 'tests'), join(root, 'tests', 'fixtures'),
    join(kinEngines, 'gyrfalcon', 'include'),
    join(kinEngines, 'gyrfalcon', 'ops', 'generated'),
    join(kinEngines, 'sepia', 'include'),
    join(kinEngines, 'nautilus', 'include'),
    join(kinEngines, 'morpho', 'include'),
    join(kinEngines, 'pica', 'include'),
    join(kinEngines, 'weaver', 'include'),
    join(NOCTILIO, 'include')
  ].flatMap((dir) => ['-I', dir]);
  const archives = [
    join(buildDir, 'libleafos_core.a'),
    join(buildDir, 'nautilus-build', 'libnautilus.a'),
    '-lm',
    join(buildDir, 'morpho-build', 'libmorpho.a'),
    join(buildDir, 'gfx-build', 'libgyrfalcon.a'),
    join(buildDir, 'pica-build', 'libpica.a'),
    join(buildDir, 'weaver-build', 'libweaver.a'),
    join(buildDir, 'weaver-build', 'libweaver-pica.a')
  ];
  ok(CC, [
    '-std=gnu11', '-Wall', '-Wextra', '-Werror',
    '-ffreestanding', '-fno-builtin', '-Werror=float-conversion',
    '-DLEAFOS_HOST_RESOURCE_STORE=1',
    ...include, HOST_C, ADAPTER, TRANSPORT_C, ...archives, '-o', binary
  ]);
}

/* The progress knob is the only rx==ry ellipse on y=196. Read the opcode from
 * the pinned generated ops header (circle retired into ellipse in v6); its
 * body is [i16 cx][i16 cy][u16 rx][u16 ry], so cx is the position the page
 * actually presented. An UNKNOWN pair draws NO knob — no second clock. */
const opsWire = readFileSync(
  join(kinEngines, 'kdp', 'ops', 'generated', 'ops_wire.h'), 'utf8');
const ellipseMatch = /#define\s+GFX_OP_ELLIPSE\s+0x([0-9A-Fa-f]+)U/.exec(opsWire);
assert.ok(ellipseMatch, 'the pinned ops header names the ellipse opcode');
const ellipseOp = Number.parseInt(ellipseMatch[1], 16);

function progressXs(bytes) {
  const xs = [];
  for (let at = 0; at + 9 <= bytes.length; at++) {
    if (bytes[at] === ellipseOp) {
      const cx = bytes[at + 1] | (bytes[at + 2] << 8);
      const cy = bytes[at + 3] | (bytes[at + 4] << 8);
      if (cy === 196) xs.push(cx);
    }
  }
  return xs;
}

test('the shipped PLAYING page reads only the projection and refuses UNKNOWN', async (t) => {
  const scratch = mkdtempSync(join(tmpdir(), 'leafos-albatross-player-'));
  t.after(() => rmSync(scratch, { recursive: true, force: true }));

  if (toolchainMissing) {
    const reason = `cmake + ${CC} are required to replay the shipped guest's doors`;
    if (ci) assert.fail(`${reason} — under CI=true this gate must fail, never skip`);
    t.skip(`${reason}; skipped locally`);
    return;
  }
  for (const file of [TRANSPORT_C, ADAPTER, HOST_C, ENTRY]) {
    assert.ok(existsSync(file), `the shipped-player proof is missing a source: ${file}`);
  }

  const binary = join(scratch, 'albatross-player-host');
  buildHost(binary, scratch);

  const wasm = compileSketch(ENTRY, 'albatross-player');
  const module = new WebAssembly.Module(readFileSync(wasm));
  assertShippedImportSet(module);
  const albatrossImports = WebAssembly.Module.imports(module)
    .filter((i) => i.module === 'albatross').map((i) => i.name).sort();
  assert.deepEqual(albatrossImports,
    ['alb_as_media_duration', 'alb_as_media_position', 'alb_as_toggle'],
    'the shipped page must import exactly the two time doors and the one control door');

  const core = await createCore(buildCore(join(scratch, 'core')));
  assert.equal(core.exports.lk_wasm_screen_req(SCREEN_PLAYING), 0, 'PLAYING requested');
  assert.equal(core.exports.lk_wasm_playing(), 1, 'the core starts in PLAYING');
  core.exports.lk_wasm_media_set(CORE_DURATION_S, CORE_POSITION_S);
  core.exports.lk_wasm_tick();
  appendStateHost(core, { bg: rgba(0, 0, 0), accent: rgba(80, 140, 255), label: 'KIN' });
  assert.equal(core.exports.lk_wasm_media_duration(), CORE_DURATION_S,
    'the core kept its own different duration');

  const loadLine = `load ${RELEASE_ID} ${TRACK_NO} ${PROJECTED_DURATION_MS} ${PROJECTED_POSITION_MS}`;
  const guestCalls = [];
  const fixtureLog = [];
  const answers = {};

  function replay() {
    const input = `${fixtureLog.map((line) => `${line}\n`).join('')}`;
    const r = run(binary, [], { input });
    assert.equal(r.status, 0,
      `the native host refused the shipped guest's call log:\n${input}\n${r.stderr ?? ''}`);
    assert.equal(r.stderr, '', `the native host wrote to stderr: ${r.stderr}`);
    const lines = r.stdout.trim().split('\n');
    assert.equal(lines.length, 1, 'the host must answer one scalar per door call');
    const parts = lines[0].split(' ');
    const value = Number(parts[1]);
    assert.ok(Number.isInteger(value), `the host answered ${lines[0]}`);
    return value;
  }

  function bind(name, line) {
    return () => {
      guestCalls.push(line);
      fixtureLog.push(line);
      const value = replay();
      answers[line] = value;
      return value;
    };
  }

  /* The key is installed by the host fixture BEFORE any guest call. Replaying
   * the load first means a page that invented a different key, or read the
   * core's media instead of the doors, cannot produce the expected frame. */
  fixtureLog.push(loadLine);
  const sketch = await instantiateSketch(module, core, undefined, {
    albatross: {
      alb_as_media_duration: bind('media_duration', 'media_duration'),
      alb_as_media_position: bind('media_position', 'media_position'),
      alb_as_toggle: () => assert.fail('a draw-only frame must not flip transport')
    }
  });
  const x = sketch.exports;
  const len = x.present(2);
  assert.ok(len > 0, 'the shipped guest emitted no ops');
  assert.equal(x.overflow(), 0, 'the shipped guest overflowed its op arena');
  assert.equal(x.active_sketch(), 2, 'PLAYING was the active sketch');

  assert.deepEqual(guestCalls, ['media_duration', 'media_position'],
    'the shipped page did not call BOTH projection time doors, in order');
  assert.deepEqual(fixtureLog,
    [loadLine, 'media_duration', 'media_position'],
    'the canonical key and the guest calls must replay exactly, in that order');
  assert.deepEqual(answers, { media_duration: 65, media_position: 26 },
    'the one authority did not project 65 s / 26 s into the two doors');
  assert.deepEqual(progressXs(frameBytes(sketch, len)),
    [40 + Math.trunc((160 * 26) / 65)],
    'PLAYING drew the projected position and no core fallback');
  const pageSource = readFileSync(join(root, 'as', 'pages', 'playing.ts'), 'utf8');
  assert.ok(!pageSource.includes('world.mediaDur') && !pageSource.includes('world.mediaPos'),
    'the page must not mix a second media clock into the projection');

  /* A host that did not bind the authority answers UNKNOWN, and the shipped
   * page must draw no measured position at all. */
  const unboundLog = [];
  const unboundCalls = [];
  const unboundAnswer = {};
  const unbound = await instantiateSketch(module, core, undefined, {
    albatross: {
      alb_as_media_duration: () => {
        unboundCalls.push('media_duration');
        unboundLog.push('media_duration');
        const r = run(binary, [], { input: `${unboundLog.join('\n')}\n` });
        assert.equal(r.status, 0, `the unbound replay failed:\n${r.stderr ?? ''}`);
        const value = Number(r.stdout.trim().split(' ')[1]);
        unboundAnswer.duration = value;
        return value;
      },
      alb_as_media_position: () => {
        unboundCalls.push('media_position');
        assert.fail('an UNKNOWN duration must not be followed by a position read');
      },
      alb_as_toggle: () => assert.fail('a draw-only frame must not flip transport')
    }
  });
  const unboundLen = unbound.exports.present(2);
  assert.ok(unboundLen > 0, 'the unbound guest emitted no ops');
  assert.equal(unboundAnswer.duration, -1, 'an unbound host answers UNKNOWN, not 0');
  assert.deepEqual(unboundCalls, ['media_duration'],
    'the page must refuse the UNKNOWN pair without asking for a position');
  assert.deepEqual(unboundLog, ['media_duration'],
    'no canonical load and no time projection happened on the unbound path');
  assert.deepEqual(progressXs(frameBytes(unbound, unboundLen)), [],
    'UNKNOWN time is a named refusal, never a core-media fallback');
  assert.equal(core.exports.lk_wasm_media_duration(), CORE_DURATION_S,
    'the core kept its own time; the page simply did not read it');

  console.log(`ALBATROSS_PLAYER guest=${guestCalls.length} calls, ` +
              `fixture=${fixtureLog.length} lines, unbound=${unboundCalls.length} call, ` +
              `keys=${RELEASE_ID}/${TRACK_NO}, source=${ENTRY}`);
});

/* The control path: one PLAYING ring tap is ONE authority call, the resulting
 * bit is projected through lk_wasm_toggle_play only when the core differs, and
 * a host with no authority names its refusal instead of inventing a flip. The
 * fixture log begins with the canonical load, so a page that named another key
 * cannot pass; the core's own toggle door is spied, so a second flip shows up.
 */
test('a PLAYING ring tap toggles Albatross once and an unbound host refuses', async (t) => {
  const scratch = mkdtempSync(join(tmpdir(), 'leafos-albatross-ring-'));
  t.after(() => rmSync(scratch, { recursive: true, force: true }));

  if (toolchainMissing) {
    const reason = `cmake + ${CC} are required to replay the ring tap`;
    if (ci) assert.fail(`${reason} — under CI=true this gate must fail, never skip`);
    t.skip(`${reason}; skipped locally`);
    return;
  }
  for (const file of [TRANSPORT_C, ADAPTER, HOST_C, ENTRY]) {
    assert.ok(existsSync(file), `the ring-tap proof is missing a source: ${file}`);
  }
  const binary = join(scratch, 'albatross-ring-host');
  buildHost(binary, scratch);

  /* The angle and the binding come from the page's own declaration, not a
   * second copy of the ring in this test. */
  const playingFile = join(root, 'as', 'pages', 'playing.ts');
  const declared = parsePageRing(readFileSync(playingFile, 'utf8'), playingFile);
  const play = declared.ids.indexOf('play');
  assert.equal(play, 2, 'the play sector is the ring index PLAYING dispatches');
  assert.equal(declared.bindings[play].tap, 'togglePlay',
    'the page binds the play tap to @togglePlay');
  const playAngle = declared.angles[play];

  const wasm = compileSketch(ENTRY, 'albatross-ring');
  const module = new WebAssembly.Module(readFileSync(wasm));
  assertShippedImportSet(module);
  assert.deepEqual(WebAssembly.Module.imports(module)
    .filter((i) => i.module === 'albatross').map((i) => i.name).sort(),
  ['alb_as_media_duration', 'alb_as_media_position', 'alb_as_toggle'],
  'the shipped page must import the control door beside the two reads');

  const core = await createCore(buildCore(join(scratch, 'core')));
  assert.equal(core.exports.lk_wasm_screen_req(SCREEN_PLAYING), 0, 'PLAYING requested');
  core.exports.lk_wasm_tick();
  assert.equal(core.exports.lk_wasm_screen(), SCREEN_PLAYING, 'the core is on PLAYING');
  assert.equal(core.exports.lk_wasm_nav_event(0), 0, 'no hit was recorded before the tap');
  assert.equal(core.exports.lk_wasm_playing(), 1, 'the core starts playing');
  /* The authority's load leaves it PAUSED. Pausing this independent core makes
   * the two states differ, so the host's one projection is required. */
  assert.equal(core.exports.lk_wasm_toggle_play(), 0, 'core set to paused before the tap');
  let guestCoreToggles = 0;
  const spiedCore = {
    ...core,
    exports: {
      ...core.exports,
      lk_wasm_toggle_play: (...args) => {
        guestCoreToggles++;
        return core.exports.lk_wasm_toggle_play(...args);
      }
    }
  };

  const loadLine = `load ${RELEASE_ID} ${TRACK_NO} ${PROJECTED_DURATION_MS} ${PROJECTED_POSITION_MS}`;
  const guestCalls = [];
  const fixtureLog = [loadLine];
  const answers = {};
  const answerLines = [];
  function replay(log) {
    const r = run(binary, [], { input: `${log.join('\n')}\n` });
    assert.equal(r.status, 0,
      `the native host refused the guest's call log:\n${log.join('\n')}\n${r.stderr ?? ''}`);
    assert.equal(r.stderr, '', `the native host wrote to stderr: ${r.stderr}`);
    const lines = r.stdout.trim().split('\n');
    assert.equal(lines.length, 1, 'the host must answer one scalar per door call');
    const value = Number(lines[0].split(' ')[1]);
    assert.ok(Number.isInteger(value), `the host answered ${lines[0]}`);
    answerLines.push(lines[0]);
    return value;
  }
  function bind(name, line) {
    return () => {
      guestCalls.push(line);
      fixtureLog.push(line);
      const value = replay(fixtureLog);
      answers[line] = value;
      return value;
    };
  }

  /* Setup only: the core starts playing and the authority's load is PAUSED,
   * so pause the native core before the tap to require one projection. */
  fixtureLog.push('corepause');
  replay(fixtureLog);

  const sketch = await instantiateSketch(module, spiedCore, undefined, {
    albatross: {
      alb_as_media_duration: bind('media_duration', 'media_duration'),
      alb_as_media_position: bind('media_position', 'media_position'),
      alb_as_toggle: bind('toggle', 'toggle')
    }
  });

  core.exports.lk_wasm_event(EV_TAP, playAngle, RING_RADIUS, 0);
  core.exports.lk_wasm_tick();
  assert.equal(core.exports.lk_wasm_nav_event(0), 1, 'the tap got a new seq');
  assert.equal(core.exports.lk_wasm_nav_event(1), LK_NAV_HIT_SECTOR,
    'the core recorded a ring sector hit');
  assert.equal(core.exports.lk_wasm_nav_event(2), play,
    'the hit names the play sector of the page declaration');
  appendStateHost(core, { bg: rgba(0, 0, 0), accent: rgba(80, 140, 255), label: 'KIN' });
  const len = sketch.exports.present(0);
  assert.ok(len > 0, 'the ring-tap guest emitted no ops');
  assert.equal(sketch.exports.overflow(), 0, 'the guest overflowed its op arena');
  assert.equal(sketch.exports.active_sketch(), SCREEN_PLAYING, 'PLAYING was active');
  /* The host's projection lands in the NATIVE fixture core, which counts its
   * own lk_wasm_toggle_play calls; the guest's core is a separate instance,
   * spied here to prove the guest called no core toggle of its own. */
  fixtureLog.push('projections');
  const projections = replay(fixtureLog);
  assert.deepEqual(guestCalls, ['toggle'],
    'one tap must call exactly one Albatross toggle, and nothing else');
  assert.deepEqual(fixtureLog, [loadLine, 'corepause', 'toggle', 'projections'],
    'the canonical key, the setup difference and the tap replay in that order');
  assert.deepEqual(answerLines, ['corepause 0', 'toggle 1 2', 'projections 1'],
    'the authority paused -> played and projected the bit exactly once');
  assert.deepEqual(answers, { toggle: 1 },
    'the one authority answered playing from PAUSED');
  assert.equal(sketch.crossings.byName.alb_as_toggle, 1, 'one control crossing');
  assert.equal(projections, 1, 'the core toggle door was called once, not twice');
  assert.equal(guestCoreToggles, 0, 'the guest never toggled its own core directly');
  assert.equal(core.exports.lk_wasm_screen(), SCREEN_PLAYING,
    'a guest-owned action hit did not navigate');

  /* Now the honest refusal. The helper's -1 is the named answer, not zero:
   * the guest still dispatches the tap, but nothing reaches the core. */
  const unboundCalls = [];
  const unboundLog = [loadLine, 'corepause'];
  const unboundAnswers = [];
  function replayUnbound(log) {
    const r = run(binary, [], { input: `${log.join('\n')}\n` });
    assert.equal(r.status, 0, `the unbound replay failed:\n${r.stderr ?? ''}`);
    assert.equal(r.stderr, '', `the unbound host wrote to stderr: ${r.stderr}`);
    const lines = r.stdout.trim().split('\n');
    assert.equal(lines.length, 1, 'the unbound host must answer one scalar');
    unboundAnswers.push(lines[0]);
    return Number(lines[0].split(' ')[1]);
  }
  function bindUnbound(line) {
    return () => {
      unboundCalls.push(line);
      unboundLog.push(line);
      return replayUnbound(unboundLog);
    };
  }
  replayUnbound(unboundLog);
  const unbound = await instantiateSketch(module, spiedCore, undefined, {
    albatross: {
      alb_as_media_duration: bindUnbound('media_duration'),
      alb_as_media_position: bindUnbound('media_position'),
      alb_as_toggle: () => {
        unboundCalls.push('toggle');
        const refused = UNBOUND_ALBATROSS.alb_as_toggle();
        assert.equal(refused, -1, 'an unbound host names NO_AUTHORITY, not paused');
        return refused;
      }
    }
  });
  core.exports.lk_wasm_event(EV_TAP, playAngle, RING_RADIUS, 0);
  core.exports.lk_wasm_tick();
  appendStateHost(core, { bg: rgba(0, 0, 0), accent: rgba(80, 140, 255), label: 'KIN' });
  const unboundLen = unbound.exports.present(0);
  assert.ok(unboundLen > 0, 'the unbound ring-tap guest emitted no ops');
  assert.deepEqual(unboundCalls, ['toggle'],
    'the tap reached the control door once; a refused flip leaves the page paused');
  unboundLog.push('projections');
  const refusedProjections = replayUnbound(unboundLog);
  assert.deepEqual(unboundLog, [loadLine, 'corepause', 'projections'],
    'the refused flip was never replayed into the authority');
  assert.deepEqual(unboundAnswers, ['corepause 0', 'projections 0']);
  assert.equal(refusedProjections, 0,
    'a NO_AUTHORITY answer never calls the core toggle door');
  assert.equal(guestCoreToggles, 0, 'a refusal still never toggles the guest core');
  assert.equal(core.exports.lk_wasm_playing(), 0, 'a refusal leaves the core paused');

  /* The native door itself refuses both no-authority states and flips both
   * legal directions through the same authority. */
  const idle = run(binary, [], { input: 'toggle\n' });
  assert.equal(idle.status, 0, `the IDLE refusal failed:\n${idle.stderr ?? ''}`);
  assert.equal(idle.stderr, '', `the IDLE refusal wrote to stderr: ${idle.stderr}`);
  assert.equal(idle.stdout.trim(), 'toggle -1 0', 'IDLE is a named NO_AUTHORITY refusal');
  const unavailable = run(binary, ['--all'], { input: 'unavailable\ntoggle\n' });
  assert.equal(unavailable.status, 0,
    `the UNAVAILABLE refusal failed:\n${unavailable.stderr ?? ''}`);
  assert.equal(unavailable.stderr, '',
    `the UNAVAILABLE refusal wrote to stderr: ${unavailable.stderr}`);
  assert.deepEqual(unavailable.stdout.trim().split('\n'),
    ['unavailable 5', 'toggle -1 5'],
    'UNAVAILABLE is refused without a flip');
  const bothWays = run(binary, ['--all'],
    { input: `${loadLine}\ntoggle\ntoggle\n` });
  assert.equal(bothWays.status, 0, `the two flips failed:\n${bothWays.stderr ?? ''}`);
  assert.equal(bothWays.stderr, '', `the two flips wrote to stderr: ${bothWays.stderr}`);
  assert.deepEqual(bothWays.stdout.trim().split('\n'), [
    `load 1 ${RELEASE_ID} ${TRACK_NO} ${PROJECTED_DURATION_MS} ${PROJECTED_POSITION_MS}`,
    'toggle 1 2', 'toggle 0 3'
  ], 'the one authority flips PAUSED -> PLAYING -> PAUSED in order');

  console.log(`ALBATROSS_RING key=${RELEASE_ID}/${TRACK_NO} guest=${guestCalls.length} call, ` +
              `core_toggles=${projections}, unbound=${unboundCalls.length} call`);
});
