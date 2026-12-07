#!/usr/bin/env node
/**
 * update_guest_pin.mjs — derive the leafOS creative guest pin from the exact
 * guest source commit and publish the derived bytes to this template and WEBSITE.
 *
 * No SHA, size, tag or import list is hand-edited. The guest bytes come from
 * leafOS's own build script; the manifest comes from that tree's
 * gen-guest-pin.mjs derive(); and the build runs in a temporary detached
 * worktree, so the current source checkout is never dirtied and the pin's tag
 * names the commit that actually produced the guest, not a later docs commit
 * that only changed the vendored tree.
 *
 * Usage:
 *   node tools/update_guest_pin.mjs \
 *     --leafos-source /path/to/leafos \
 *     --guest-commit 2513e9e68142f214e31b5812b0a05712792f5462 \
 *     --website /path/to/WEBSITE
 *
 * `--template-only` omits `--website` and writes only this template's adopted
 * guest. Use it when the website is published separately (its pin already
 * names the same artefact) or is not writable in this session; the guest bytes
 * and their derivation are identical, and no website path is touched.
 *
 * The tool then runs `check_generated.py --write`, so the C byte array and the
 * generated door tables are derived from the published pin in the same call.
 */
import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { spawnSync } from 'node:child_process';
import { cpSync, existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, symlinkSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';

const ROOT = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');

function arg(name) {
  const at = process.argv.indexOf(name);
  if (at < 0 || !process.argv[at + 1] || process.argv[at + 1].startsWith('--')) {
    throw new Error(`missing ${name}`);
  }
  return process.argv[at + 1];
}

function run(command, args, cwd) {
  const r = spawnSync(command, args, { cwd, encoding: 'utf8', stdio: 'pipe' });
  if (r.error || r.status !== 0) {
    throw new Error(`${command} ${args.join(' ')} failed:\n${r.stdout ?? ''}${r.stderr ?? ''}`);
  }
  return r.stdout;
}

const source = path.resolve(arg('--leafos-source'));
const guestCommit = arg('--guest-commit');
const templateOnly = process.argv.includes('--template-only');
const website = templateOnly ? null : path.resolve(arg('--website'));

assert.match(guestCommit, /^[0-9a-f]{40}$/, '--guest-commit must be a full lowercase sha');
const worktree = mkdtempSync(path.join(tmpdir(), 'kin-guest-pin-'));
try {
  run('git', ['worktree', 'add', '--detach', worktree, guestCommit], source);
  /* Gitlinks are not materialised by worktree add. Point the temporary build at
   * the source checkout's pinned engines so the generator reads the same bytes
   * the normal build does; nothing in the source tree is modified. */
  for (const rel of ['third_party/kin-engines', 'external/references/p5js']) {
    const target = path.join(source, rel);
    const link = path.join(worktree, rel);
    if (existsSync(target)) {
      mkdirSync(path.dirname(link), { recursive: true });
      /* worktree add creates an empty directory for a gitlink. Copy the
       * pinned bytes in as a real directory: git refuses a symlink at a
       * submodule path, and the build checks `git status` before writing. */
      if (existsSync(link)) rmSync(link, { recursive: true, force: true });
      cpSync(target, link, { recursive: true });
      /* The copied reference carries a .git file pointing at the source
       * checkout; the temporary build must see plain pinned bytes. */
      rmSync(path.join(link, '.git'), { force: true });
    }
  }
  /* node_modules is ignored by git; a link keeps the temporary worktree's
   * status clean while giving asc the same dependency tree as the source. */
  const modules = path.join(source, 'node_modules');
  if (existsSync(modules)) symlinkSync(modules, path.join(worktree, 'node_modules'), 'dir');
  /* Scratch build: releaseBuild=false in leafOS's builder, so the temporary
   * worktree's injected dependencies are not mistaken for release drift. The
   * bytes are still built from the exact guest commit by the repo's own script. */
  const outDir = path.join(worktree, 'build-guest');
  run('node', ['scripts/build-creative-guest.mjs', '--out', outDir], worktree);
  const wasmPath = path.join(outDir, 'leafos-creative.wasm');
  const pinModule = await import(pathToFileURL(path.join(worktree, 'scripts/gen-guest-pin.mjs')).href);
  const pin = pinModule.derive(worktree, guestCommit.slice(0, 7), { wasmPath });
  const wasm = readFileSync(wasmPath);

  assert.equal(pin.wasmBytes, wasm.length);
  assert.equal(pin.wasmSha256, createHash('sha256').update(wasm).digest('hex'));
  /* v0.36.0 adds the two transform doors to the 24-door v0.35.2 surface: 26
   * leafos doors plus the three host-projection doors = 29 imports. The
   * transform is not a new KDP opcode; it now moves text too. */
  assert.equal(pin.imports.length, 29,
    `the shipped guest must import exactly 29 doors (${pin.imports.join(', ')})`);
  assert.deepEqual(pin.imports.filter((name) => name.startsWith('albatross.')), [
    'albatross.alb_as_media_duration',
    'albatross.alb_as_media_position',
    'albatross.alb_as_toggle'
  ], 'the guest must name exactly the three Albatross doors');
  assert.equal(pin.imports.filter((name) => name.startsWith('leafos.')).length, 26,
    'the leafos surface must stay at 26 doors');
  for (const door of ['leafos.lk_wasm_transform', 'leafos.lk_wasm_transform_reset']) {
    assert.ok(pin.imports.includes(door), `the guest must import ${door}`);
  }

  const targets = [
    { dir: path.join(ROOT, 'assets', 'creative'), indent: 2, name: 'leafos-adopt', value: pin }
  ];
  if (!templateOnly) {
    /* /kin uses the older split pin shape: leafos names, Albatross names and
     * host-only names as separate lists plus provenance. Derive that projection
     * from the same guest bytes and the website's pinned core exports; do not
     * hand-write a second artefact identity. */
    const leafImports = pin.imports
      .filter((name) => name.startsWith('leafos.'))
      .map((name) => name.slice('leafos.'.length))
      .sort();
    const albatrossImports = pin.imports
      .filter((name) => name.startsWith('albatross.'))
      .map((name) => name.slice('albatross.'.length))
      .sort();
    const coreBytes = readFileSync(path.join(website, 'apps', 'store', 'static', 'leafos-core.wasm'));
    const coreExports = new Set(WebAssembly.Module.exports(new WebAssembly.Module(coreBytes)).map((entry) => entry.name));
    const sourceSubject = run('git', ['log', '-1', '--format=%s', guestCommit], source).trim();
    const sourcePkg = JSON.parse(readFileSync(path.join(worktree, 'package.json'), 'utf8'));
    const assemblyscript = sourcePkg.dependencies?.assemblyscript ?? sourcePkg.devDependencies?.assemblyscript;
    const websitePin = {
      note: 'The creative-template module is the AS glue ring, not a second rasteriser. Its only output is an ops stream for the one gyrfalcon host; the /kin panelHost is its only WebAssembly owner. Built from leafos as/entry.ts with the stub runtime and pinned by source commit, bytes, imports and exports.',
      repo: pin.repo,
      sourceCommit: guestCommit,
      sourceSubject,
      build: 'node_modules/.bin/asc as/entry.ts --outFile leafos-creative.wasm --runtime stub --use abort= --use trace=',
      toolchain: { assemblyscript },
      wasmBytes: pin.wasmBytes,
      wasmSha256: pin.wasmSha256,
      imports: leafImports,
      hostImports: leafImports.filter((name) => !coreExports.has(name)).sort(),
      albatrossImports,
      exports: pin.exports
    };
    targets.push({ dir: path.join(website, 'apps', 'store', 'static'), indent: '\t', name: 'leafos-creative', value: websitePin });
  }
  for (const target of targets) {
    writeFileSync(path.join(target.dir, `${target.name}.wasm`), wasm);
    writeFileSync(path.join(target.dir, `${target.name}.pin.json`),
      `${JSON.stringify(target.value, null, target.indent)}\n`);
    console.log(`update_guest_pin: wrote ${target.name} ${pin.wasmBytes} B sha256=${pin.wasmSha256}`);
  }

  /* The website's generated pin is still checked by its own Prettier debt
   * gate; format it here so the publish step never leaves that red. A
   * template-only run never touches a website path, so it has nothing to
   * format. */
  if (!templateOnly) {
    run('pnpm', ['exec', 'prettier', '--write', 'apps/store/static/leafos-creative.pin.json'], website);
  }
  run('python3', ['tools/check_generated.py', '--write'], ROOT);
  console.log(`update_guest_pin: DONE — ${guestCommit.slice(0, 7)} from a clean detached worktree`);
} finally {
  run('git', ['worktree', 'remove', '--force', worktree], source);
  rmSync(worktree, { recursive: true, force: true });
}
