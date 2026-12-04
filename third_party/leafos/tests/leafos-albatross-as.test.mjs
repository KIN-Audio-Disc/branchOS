// leafos-albatross-as.test.mjs — the AS caller slice of the Albatross binding.
//
// The C binding proof (tests/leafos-albatross-binding.test.mjs) shows that the
// four doors exist. This row shows a SKETCH using them: a real asc-compiled
// guest (tests/fixtures/as-albatross-sketch.ts) calls the thin AS surface in
// as/albatross.ts, and every host call is recorded before being replayed, in
// the guest's own order, into a native fixture. That fixture compiles
// noctilio's one transport authority and the same tests/fixtures/adapter, so
// no state machine, key map or time conversion is reimplemented in JS or AS.
//
// The guest's recorded call log IS the fixture's input: a wrong key or a
// duration silently coerced from -1 to 0 cannot be replaced by a "correct"
// answer on the host side. The result of each call is fed back to the guest,
// so its own bitmask is a claim about what the doors returned, not a stub.
import assert from 'node:assert/strict';
import test from 'node:test';
import { spawnSync } from 'node:child_process';
import { existsSync, mkdtempSync, readFileSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { compileSketch } from '../tools/sketch-host.mjs';

const root = fileURLToPath(new URL('..', import.meta.url));
const NOCTILIO = '/Volumes/KIN/FIRMWARE/kin-engines/noctilio';
const TRANSPORT_C = join(NOCTILIO, 'src', 'core', 'transport.c');
const ADAPTER = join(root, 'tests', 'fixtures', 'albatross_binding.c');
const HOST_C = join(root, 'tests', 'fixtures', 'albatross_as_host.c');
const GUEST = join(root, 'tests', 'fixtures', 'as-albatross-sketch.ts');
const CC = process.env.CC ?? 'clang';
const ci = /^(1|true|yes|on)$/i.test(process.env.CI ?? '');
const kinEngines = process.env.LEAFOS_KIN_ENGINES_DIR ??
  join(root, 'third_party', 'kin-engines');

/* The named host doors, one per AS entry point. The result of a door is the
 * LAST word of its fixture line, except for load (the first word) and resume
 * (the byte-identical flag), both explicit below. */
const DOORS = Object.freeze({
  alb_as_load: (args) => ({ line: `load ${args.join(' ')}`, read: (parts) => Number(parts[1]) }),
  alb_as_media_duration: () => ({ line: 'media_duration', read: (parts) => Number(parts[1]) }),
  alb_as_media_position: () => ({ line: 'media_position', read: (parts) => Number(parts[1]) }),
  alb_as_current_audio: () => ({ line: 'current_audio', read: (parts) => Number(parts[1]) }),
  alb_as_record_ordinal: () => ({ line: 'record_ordinal', read: (parts) => Number(parts[1]) }),
  alb_as_resume: () => ({ line: 'resume', read: (parts) => Number(parts[parts.length - 1]) })
});

const RELEASE_ID = 0x4b494e55;   /* KINU, the same canonical key as the C proof */
const TRACK_NO = 7;
const UNKNOWN_MS = -1;           /* the authority's own sentinel */
const KNOWN_DURATION_MS = 65000;
const ALL_BITS = 127;

function run(command, args, options = {}) {
  const r = spawnSync(command, args, {
    cwd: root,
    encoding: 'utf8',
    maxBuffer: 32 * 1024 * 1024,
    ...options
  });
  if (r.error) throw r.error;
  return r;
}

function ok(command, args, options = {}) {
  const r = run(command, args, options);
  assert.equal(
    r.status, 0,
    `${command} ${args.join(' ')} failed:\n${r.stdout ?? ''}\n${r.stderr ?? ''}`
  );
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
  // libleafos_core.a is the repo's own source list; no second copy of the
  // core and no CMake registration for this fixture.
  ok('cmake', ['--build', buildDir, '--target', 'leafos_core', '-j']);
  const include = [
    join(root, 'include'), join(root, 'include', 'leafos'), join(root, 'src'),
    join(root, 'src', 'screens'), join(root, 'tests'), join(root, 'tests', 'fixtures'),
    join(kinEngines, 'gyrfalcon', 'include'),
    join(kinEngines, 'gyrfalcon', 'ops', 'generated'),
    join(kinEngines, 'nautilus', 'include'),
    join(kinEngines, 'morpho', 'include'),
    join(kinEngines, 'kestrel', 'include'),
    join(kinEngines, 'kestrel', 'views', 'generated'),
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
    join(buildDir, 'kestrel-build', 'libkestrel.a'),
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

test('an AS sketch calls the canonical key and refuses unknown time through the one authority', async (t) => {
  const scratch = mkdtempSync(join(tmpdir(), 'leafos-albatross-as-'));
  t.after(() => rmSync(scratch, { recursive: true, force: true }));

  if (toolchainMissing) {
    const reason = `cmake + ${CC} are required to compile the AS host fixture`;
    if (ci) assert.fail(`${reason} — under CI=true this gate must fail, never skip`);
    t.skip(`${reason}; skipped locally`);
    return;
  }
  for (const file of [TRANSPORT_C, ADAPTER, HOST_C, GUEST]) {
    assert.ok(existsSync(file), `the caller slice is missing a source: ${file}`);
  }

  const binary = join(scratch, 'albatross-as-host');
  buildHost(binary, scratch);

  const wasm = compileSketch(GUEST, 'albatross-as');
  const module = new WebAssembly.Module(readFileSync(wasm));
  const discovered = WebAssembly.Module.imports(module);
  const names = discovered.map((i) => `${i.module}.${i.name}`).sort();
  assert.deepEqual(
    names,
    Object.keys(DOORS).map((name) => `albatross.${name}`).sort(),
    'the sketch must import exactly the six AS-facing Albatross doors'
  );
  assert.ok(discovered.every((i) => i.kind === 'function' && i.module === 'albatross'),
    'a non-function import or a core sketch door crossed the guest boundary');

  /* Every host call is recorded, then replayed into the fixture. Replaying the
   * whole log means the native core's state is the guest's state, not a JS
   * guess; answering only the last line keeps each WebAssembly import scalar. */
  const calls = [];
  function replay(withAll = false) {
    const input = `${calls.map((line) => `${line}\n`).join('')}`;
    const r = run(binary, withAll ? ['--all'] : [], { input });
    assert.equal(r.status, 0,
      `the AS host fixture refused the guest's call log:\n${input}\n${r.stderr ?? ''}`);
    assert.equal(r.stderr, '', `the AS host fixture wrote to stderr: ${r.stderr}`);
    return r.stdout.trim().split('\n');
  }
  const host = {};
  for (const i of discovered) {
    const door = DOORS[i.name];
    assert.ok(door, `no fixture door for ${i.name}`);
    host[i.name] = (...args) => {
      const { line, read } = door(args.map((v) => v | 0));
      calls.push(line);
      const output = replay();
      assert.equal(output.length, 1, `${i.name}: the fixture did not answer one scalar`);
      const value = read(output[0].split(' '));
      assert.ok(Number.isInteger(value), `${i.name}: the fixture answered ${output[0]}`);
      return value;
    };
  }

  const guest = (await WebAssembly.instantiate(module, { albatross: host })).exports;
  const bits = guest.present();
  assert.equal(bits, ALL_BITS,
    `the AS sketch did not see every projected fact (bits=${bits}, 0b${bits.toString(2)})`);

  /* The CALL LOG is the proof that the sketch actually used the doors, and
   * that it used the canonical key rather than a locally invented one. */
  assert.deepEqual(calls, [
    `load ${RELEASE_ID} ${TRACK_NO} ${UNKNOWN_MS} 0`,
    'media_duration',
    'media_position',
    'current_audio',
    'record_ordinal',
    'resume',
    `load ${RELEASE_ID} ${TRACK_NO} ${KNOWN_DURATION_MS} ${UNKNOWN_MS}`
  ], 'the guest did not call the six doors in order with the canonical key');

  const lines = replay(true);
  assert.deepEqual(lines, [
    `load 1 ${RELEASE_ID} ${TRACK_NO} -1 0`,
    'media_duration -1',       /* UNKNOWN duration is NOT 0 s */
    'media_position 0',
    'current_audio 0',         /* no catalog: no descriptor */
    'record_ordinal -1',       /* a track number is not a record ordinal */
    `resume 0 ${RELEASE_ID} ${TRACK_NO} 0 1`,
    `load 0 ${RELEASE_ID} ${TRACK_NO} ${KNOWN_DURATION_MS} -1`
  ], 'the authority did not project the guest\'s calls as named');
  console.log(`ALBATROSS_AS ${calls.length} calls, ${lines.length} named results, ` +
              `bits=${bits}, transport=${TRANSPORT_C}`);
});
