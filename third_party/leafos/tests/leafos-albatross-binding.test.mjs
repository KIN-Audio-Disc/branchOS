// leafos-albatross-binding.test.mjs — the host binding proof for Albatross.
//
// One authority, one projection. This row builds a tiny C harness against the
// LEAFOS SOURCES (the same CMake target the other native gates link) and
// compiles noctilio's src/core/transport.c into that same binary. No transport
// transitions are reimplemented in the harness: every status, key and time
// it reads is asked of the authority, and only the four host doors are checked
// on the leafOS side (media, audio, record ordinal, user image save/load).
//
// The noctilio checkout is the sibling working tree named in the dispatch;
// this is a LOCAL INTEGRATION path, not a pin move (AGENTS.md §3). The C half
// lives in tests/test_albatross_binding.c with its fixture-only adapter in
// tests/fixtures/albatross_binding.c. No pack is mounted and no CMake target
// is registered: lk_pack_mount stays out of scope while the template catalog
// is streamed through littlefs and its bytes are not contiguous.
import assert from 'node:assert/strict';
import test from 'node:test';
import { spawnSync } from 'node:child_process';
import { existsSync, mkdtempSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { missingTool, root } from './harness.mjs';

const NOCTILIO = join(process.env.LEAFOS_KIN_ENGINES_DIR ??
  join(root, 'third_party', 'kin-engines'), 'noctilio');
const TRANSPORT_C = join(NOCTILIO, 'src', 'core', 'transport.c');
const HARNESS = join(root, 'tests', 'test_albatross_binding.c');
const ADAPTER = join(root, 'tests', 'fixtures', 'albatross_binding.c');
const CC = process.env.CC ?? 'clang';
const ci = /^(1|true|yes|on)$/i.test(process.env.CI ?? '');

const kinEngines =
  process.env.LEAFOS_KIN_ENGINES_DIR ?? join(root, 'third_party', 'kin-engines');

function run(command, args, options = {}) {
  const r = spawnSync(command, args, {
    cwd: root,
    encoding: 'utf8',
    maxBuffer: 32 * 1024 * 1024,
    ...options
  });
  if (r.error) throw r.error;
  assert.equal(
    r.status,
    0,
    `${command} ${args.join(' ')} failed:\n${r.stdout ?? ''}\n${r.stderr ?? ''}`
  );
  return r.stdout;
}

const toolchainMissing = missingTool('cmake') || missingTool(CC);

test('a loaded Albatross key and time reach leafOS through the one transport authority', (t) => {
  const scratch = mkdtempSync(join(tmpdir(), 'leafos-albatross-binding-'));
  t.after(() => rmSync(scratch, { recursive: true, force: true }));

  if (toolchainMissing) {
    const reason = `cmake + ${CC} are required to compile the C binding harness`;
    if (ci) assert.fail(`${reason} — under CI=true this gate must fail, never skip`);
    t.skip(`${reason}; skipped locally`);
    return;
  }
  // A missing authority is a broken subject, not a missing optional tool.
  assert.ok(
    existsSync(TRANSPORT_C),
    `the one authority is missing: ${TRANSPORT_C}`
  );
  assert.ok(existsSync(HARNESS) && existsSync(ADAPTER),
    'the C harness and its fixture adapter must both be present');

  const buildDir = join(scratch, 'build');
  const configure = ['-S', root, '-B', buildDir, '-DCMAKE_BUILD_TYPE=Release'];
  if (process.env.LEAFOS_KIN_ENGINES_DIR) {
    configure.push(`-DLEAFOS_KIN_ENGINES_DIR=${process.env.LEAFOS_KIN_ENGINES_DIR}`);
  }
  run('cmake', configure);
  // leafos_core is the repo's own source list; this row adds no second copy of
  // it and no CMake registration of its own.
  run('cmake', ['--build', buildDir, '--target', 'leafos_core', '-j']);

  const include = [
    join(root, 'include'),
    join(root, 'include', 'leafos'),
    join(root, 'src'),
    join(root, 'src', 'screens'),
    join(root, 'tests'),
    join(root, 'tests', 'fixtures'),
    join(kinEngines, 'gyrfalcon', 'include'),
    join(kinEngines, 'gyrfalcon', 'ops', 'generated'),
    join(kinEngines, 'sepia', 'include'),
    join(kinEngines, 'nautilus', 'include'),
    join(kinEngines, 'morpho', 'include'),
    join(kinEngines, 'pica', 'include'),
    join(kinEngines, 'weaver', 'include'),
    // THE authority's include path, named rather than guessed from the pin.
    join(NOCTILIO, 'include')
  ].flatMap((dir) => ['-I', dir]);

  // The link order is the one CMake uses for a native leafOS test (the archives
  // are built above; -lm sits after nautilus there too).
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
  const binary = join(scratch, 'albatross-binding');
  run(CC, [
    '-std=gnu11', '-Wall', '-Wextra', '-Werror',
    '-ffreestanding', '-fno-builtin', '-Werror=float-conversion',
    '-DLEAFOS_HOST_RESOURCE_STORE=1',
    ...include,
    HARNESS, ADAPTER, TRANSPORT_C,
    ...archives,
    '-o', binary
  ]);

  const out = run(binary, []);
  /* The additive i32 door is exercised against the SAME libleafos_core.a the
   * harness just linked — no second copy of playback.c. The i32 parameter
   * cannot express the core's 64-bit overflow input, so the refusal vector
   * calls the forwarded function directly and the last vector proves the door
   * agrees with it at the i32 edge. */
  const probeC = join(scratch, 'alb_ms_to_s_probe.c');
  writeFileSync(probeC, `#include <limits.h>
#include <stdint.h>
#include <stdio.h>

#include "leafos_wasm.h"
#include "playback.h"

static int expect(const char *name, int32_t got, int64_t want) {
  if ((int64_t)got != want) {
    fprintf(stderr, "CHECK FAILED %s: got %d, want %lld\\n", name, got, (long long)want);
    return 1;
  }
  printf("CASE %s\\n", name);
  return 0;
}

int main(void) {
  int rc = 0;
  rc |= expect("alb door 65000 -> 65", lk_wasm_alb_ms_to_s(65000), 65);
  rc |= expect("alb door -1 -> -1", lk_wasm_alb_ms_to_s(-1), -1);
  rc |= expect("alb core overflow -> -1",
               lk_alb_ms_to_s((int64_t)INT_MAX * 1000 + 1000), -1);
  rc |= expect("alb door at INT32_MAX forwards",
               lk_wasm_alb_ms_to_s(INT32_MAX), lk_alb_ms_to_s(INT32_MAX));
  return rc;
}
`);
  const probeBinary = join(scratch, 'alb-ms-to-s-probe');
  run(CC, [
    '-std=gnu11', '-Wall', '-Wextra', '-Werror',
    '-ffreestanding', '-fno-builtin',
    '-DLEAFOS_HOST_RESOURCE_STORE=1',
    ...include, '-x', 'c', probeC, '-x', 'none',
    ...archives,
    '-o', probeBinary
  ]);
  const probeOut = run(probeBinary, []);
  const probeCases = probeOut.split('\n').filter((line) => line.startsWith('CASE alb '));
  assert.equal(probeCases.length, 4,
    `the ms→s vectors did not all run:\n${probeOut}`);
  assert.ok(!probeOut.includes('CHECK FAILED'), 'no ms→s vector may have failed');

  const cases = out.split('\n').filter((line) => line.startsWith('CASE '));
  const oks = out.split('\n').filter((line) => line.startsWith('ok: '));
  assert.match(out, /^ALBATROSS_BINDING all gates green$/m,
    `the harness did not report a green run:\n${out}`);
  assert.ok(cases.length >= 5 && oks.length >= 20,
    `a vacuous run passed: ${cases.length} cases, ${oks.length} named checks`);
  assert.ok(!out.includes('CHECK FAILED'), 'no named CHECK may have failed');
  console.log(`ALBATROSS_BINDING ${cases.length} cases, ${oks.length} checks, ` +
    `transport=${TRANSPORT_C}`);
  console.log(`ALB_MS_TO_S ${probeCases.length} vectors: ${probeCases.join('; ')}`);
});
