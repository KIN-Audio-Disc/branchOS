#!/usr/bin/env node
// sync-page-rings.mjs — carry each AS page's ring declaration into Kestrel.
//
// Usage: node tools/sync-page-rings.mjs [--check]
//        LEAFOS_KIN_ENGINES_DIR=/path/to/kin-engines node tools/sync-page-rings.mjs
//
// The page files are the source of truth for their own clock angles and link
// targets. This tool only COPIES that declaration into kin-engines as a
// checked-in generated input; it is not a leafos build step and kin-engines
// never reads leafos. Commit the result in kin-engines first, then move the
// leafos submodule pin to that commit.
import assert from 'node:assert/strict';
import { readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { parsePageRing } from './parse-page-ring.mjs';

const root = fileURLToPath(new URL('..', import.meta.url));
const kin = process.env.LEAFOS_KIN_ENGINES_DIR ||
            join(root, 'third_party', 'kin-engines');
const pagesSource = join(kin, 'kestrel', 'views', 'generated', 'pages.generated.ts');
const tableSource = join(kin, 'kestrel', 'views', 'views.json');
const out = join(kin, 'kestrel', 'views', 'page-rings.generated.json');
const check = process.argv.includes('--check');

const generated = readFileSync(pagesSource, 'utf8');
const MAX_SECTORS = 12;
const pages = [...generated.matchAll(
  /\{\s*id:\s*(\d+),\s*screen:\s*"([^"]+)",\s*module:\s*"([^"]+)"\s*\}/g)]
  .map((m) => ({ id: Number(m[1]), screen: m[2], module: m[3] }));
assert.ok(pages.length > 0, 'sync: no pages in the Kestrel table');
pages.forEach((p, i) => assert.equal(p.id, i, `sync: page ${p.module} has non-dense id ${p.id}`));
const screenNames = pages.map((p) => p.screen);
const fileFor = (module) => module === 'play' ? 'playing' : module;

const screens = pages.map((p, id) => {
  const file = join(root, 'as', 'pages', `${fileFor(p.module)}.ts`);
  const ring = parsePageRing(readFileSync(file, 'utf8'), file);
  const { angles, targets, ids, gestures, bindings } = ring;
  assert.ok(ids.length >= 1 && ids.length <= MAX_SECTORS,
    `sync: ${file} needs 1..${MAX_SECTORS} sectors`);
  assert.equal(new Set(ids).size, ids.length,
    `sync: ${file} repeats a sector id`);
  /* An empty target is a self-link: the hit is still recorded, but the core
   * does not navigate. Kestrel only understands page ids and pop. */
  const links = targets.map((target) => target === '' ? p.screen : target);
  links.forEach((target, i) => assert.ok(
    target === 'pop' || target.startsWith('@') || screenNames.includes(target),
    `sync: ${file} sector ${ids[i]} targets undefined screen ${target}`));
  assert.equal(links.filter((target) => target === 'pop').length, 1,
    `sync: ${file} must declare exactly one pop sector`);
  return {
    name: p.screen,
    sectors: ids.map((id, i) => ({
      id, angle: angles[i], target: links[i], gestures: gestures[i],
      /* Fixed-order action names (tap, hold, motion); '' means unbound. */
      on: bindings[i]
    }))
  };
});

const content = JSON.stringify({
  meta: {
    generated_by: 'leafos/tools/sync-page-rings.mjs',
    source: 'leafos/as/pages/<module>.ts RING declarations',
    note: 'GENERATED from page-owned ring declarations — do not edit by hand. The page files own angles, targets and per-gesture @action bindings; genviews.py owns the C/AS artefacts derived from this input.'
  },
  screens
}, null, 2) + '\n';

if (check) {
  const current = readFileSync(out, 'utf8');
  if (current !== content) {
    process.stderr.write(`sync-page-rings --check: ${out} is stale; regenerate it\n`);
    process.exit(1);
  }
} else {
  writeFileSync(out, content);
}
process.stdout.write(
  `sync-page-rings: ${screens.length} page(s) from as/pages -> ${out}${check ? ' (match)' : ' (written)'}\n`);
