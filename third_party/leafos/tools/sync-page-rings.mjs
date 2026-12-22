#!/usr/bin/env node
// sync-page-rings.mjs — carry each AS page's ring declaration into a leafOS-owned view.
//
// Usage: node tools/sync-page-rings.mjs [--check]
//
// The page files are the source of truth for their own clock angles and link
// targets. Kestrel is retired: this tool now writes a generated VIEW inside
// leafOS so the declaration has a byte-checkable mirror without a cross-repo
// hop. src/generated/nav.generated.ts is generated from the same page files by
// gen-nav-registry.mjs; the C compatibility view was retired with the C core.
import assert from 'node:assert/strict';
import { readFileSync, writeFileSync, readdirSync } from 'node:fs';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { parsePageMeta, parsePageRing, parsePageRows } from './parse-page-ring.mjs';

const root = fileURLToPath(new URL('..', import.meta.url));
const out = join(root, 'src', 'generated', 'nav-rings.generated.json');
const check = process.argv.includes('--check');

const MAX_SECTORS = 12;
const pageDir = join(root, 'src', 'pages');
const pageFiles = readdirSync(pageDir)
  .filter((name) => name.endsWith('.ts') && name !== 'interface.ts' && name !== 'ring.ts');
const pages = pageFiles.map((file) => {
  const source = readFileSync(join(pageDir, file), 'utf8');
  return parsePageMeta(source, file);
}).sort((a, b) => a.id - b.id);
assert.ok(pages.length > 0, 'sync: no AS page declarations');
pages.forEach((p, i) => assert.equal(p.id, i, `sync: page ${p.module} has non-dense id ${p.id}`));
const screenNames = pages.map((p) => p.screen);

const screens = pages.map((p) => {
  const file = join(pageDir, pageFiles.find((name) => {
    const source = readFileSync(join(pageDir, name), 'utf8');
    return new RegExp(`screen: "${p.screen}"`).test(source);
  }));
  const pageSource = readFileSync(file, 'utf8');
  const ring = parsePageRing(pageSource, file);
  const declaredRows = parsePageRows(pageSource, file);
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
    rows: declaredRows === null ? [] : declaredRows.ids.map((id, i) => ({
      id, cy: declaredRows.centres[i], r: declaredRows.radii[i]
    })),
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
    source: 'leafos/src/pages/<module>.ts RING declarations',
    note: 'GENERATED from page-owned declarations — do not edit by hand. The page files own angles, targets, per-gesture @action bindings and list row centres/radii; gen-nav-registry.mjs derives the C and AS views from the same declarations.'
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
  `sync-page-rings: ${screens.length} page(s) from src/pages -> ${out}${check ? ' (match)' : ' (written)'}\n`);
