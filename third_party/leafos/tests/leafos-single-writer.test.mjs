// leafos single-writer gate — AGENTS.md §3 ("single writer"), made mechanical.
//
// WHAT THIS ROW IS FOR. "One writer per fact" was a rule upheld by hand and
// lost: `playing` accumulated four writers in a handful of commits. The old
// checker read tests/single-writer-map.json and grepped `src/**/*.c` for
// `c->field = …`. The C fact store is going away; the fact it protected is not.
// This row now derives the field list from the ONE typed store in
// src/world_author.ts and greps every AS module for writes to a store field.
// A field declared by the class but written from anywhere except the store's
// own ONE fill point is a red, with file, line, shape and owner named.
//
// WHAT IS ALLOWED, exactly. `world_author.ts` owns the store: the writes in
// reset(), adoptLanes(), recordGift() and authoredSet() are its declared
// fill points. Every other AS module may READ a field through the World
// getters; a direct write (`authoredWorld().playing = 1`, `w.playing++`, or
// `this.playing = 1` in a second class) is the fourth-writer case this gate
// exists to catch. Writes to a field through a local alias are followed.
//
// Comments and literals are blanked before scanning, with newlines and columns
// preserved, so prose that SPELLS the shape cannot redden the row and a
// reported line is the line the reader opens. `==`, `>=`, `<=` and `!=` are
// reads, never writes.
//
// Toolchain-free: node stdlib only, so it runs wherever `npm test` runs.
import assert from 'node:assert/strict';
import test from 'node:test';
import { readdirSync, readFileSync } from 'node:fs';
import { join } from 'node:path';
import { root } from './harness.mjs';

const SOURCE_DIR = 'src';
const STORE = 'src/world_author.ts';
const OWNER_METHODS = new Set(['reset', 'adoptLanes', 'recordGift', 'authoredSet']);

// ── comment and literal stripping ─────────────────────────────────────────
export function stripComments(text) {
  let out = '';
  let mode = 'code';
  for (let i = 0; i < text.length; ) {
    const ch = text[i];
    const next = i + 1 < text.length ? text[i + 1] : '';
    if (mode === 'code') {
      if (ch === '/' && next === '*') { mode = 'block'; out += '  '; i += 2; }
      else if (ch === '/' && next === '/') { mode = 'line'; out += '  '; i += 2; }
      else if (ch === '"' || ch === "'" || ch === '`') { mode = 'literal'; out += ch; i += 1; }
      else { out += ch; i += 1; }
      continue;
    }
    if (mode === 'line') {
      if (ch === '\n') mode = 'code';
      out += ch === '\n' ? '\n' : ' ';
      i += 1;
      continue;
    }
    if (mode === 'block') {
      if (ch === '*' && next === '/') { mode = 'code'; out += '  '; i += 2; continue; }
      out += ch === '\n' ? '\n' : ' ';
      i += 1;
      continue;
    }
    if (ch === '\\') { out += '  '; i += 2; continue; }
    if (ch === '"' || ch === "'" || ch === '`') { mode = 'code'; out += ch; i += 1; continue; }
    out += ch === '\n' ? '\n' : ' ';
    i += 1;
  }
  return out;
}

// `=` and `op=` but never `==`; `<<=`/`>>=`; and both increment forms.
const TAIL = '(?:\\+\\+|--|<<=|>>=|[-+*/%&|^]?=(?!=))';
/* The single store has one accessor and may be aliased locally:
 * `const w = authoredWorld(); w.playing = 1;` is still a write to THE store. */
const ALIAS = /\b(?:const|let)\s+([A-Za-z_]\w*)\s*=\s*authoredWorld\(\)\s*;/g;

export function receiversOf(text) {
  const names = new Set(['authoredWorld()', 'this', 'AUTHORED']);
  for (const match of stripComments(text).matchAll(ALIAS)) names.add(match[1]);
  return [...names];
}

/* Find writes to one field. A receiver must not be the tail of a longer
 * identifier (`xauthoredWorld().playing`) or of a member chain. */
export function findWrites(text, field, receivers) {
  const stripped = stripComments(text);
  const lines = stripped.split('\n');
  const hits = [];
  for (const recv of receivers) {
    const literal = recv.replace(/[.*+?^${}()|[\]\\]/g, '\\$&');
    const head = recv === 'this' || recv === 'AUTHORED' ? `${literal}\\.${field}`
      : `(?<![A-Za-z0-9_.>])${literal}\\.${field}`;
    const post = new RegExp(`${head}\\s*${TAIL}`, 'g');
    const pre = new RegExp(`(?:\\+\\+|--)${head}(?![A-Za-z0-9_])`, 'g');
    lines.forEach((line, index) => {
      for (const pattern of [post, pre]) {
        for (const match of line.matchAll(pattern)) {
          hits.push({ line: index + 1, shape: match[0].trim(), recv });
        }
      }
    });
  }
  return hits.sort((a, b) => a.line - b.line);
}

/* The store's DECLARED fields, from the class itself, not a hand-kept copy.
 * Only the field declarations before the first method are facts; methods and
 * local variables inside them are not. */
export function storeFields(text) {
  const cls = /export class AuthoredWorld \{([\s\S]*?)\n  \/\*\* Restore/.exec(text);
  assert.ok(cls, 'src/world_author.ts has no AuthoredWorld class declaration');
  const fields = [];
  for (const line of cls[1].split('\n')) {
    const m = /^  ([A-Za-z_]\w*):\s*(?:u8|u16|i16|u32|i32|bool|Colour)\s*=/.exec(line);
    if (m) fields.push(m[1]);
  }
  return fields;
}

/* Which method of the owner file a line sits in. A write outside the four
 * declared fill points is a new writer even if it lives in the owner file. */
export function methodAt(text, line) {
  const lines = stripComments(text).split('\n');
  let current = '(module)';
  for (let i = 0; i < line && i < lines.length; i++) {
    const m = /^(?:  |export function )([A-Za-z_]\w*)\([^)]*\)/.exec(lines[i]);
    if (m) current = m[1];
  }
  return current;
}

export function analyse({ sources, fields, owner = STORE }) {
  const writers = new Map();
  const counts = new Map();
  const violations = [];
  for (const field of fields) {
    const found = new Map();
    let total = 0;
    for (const { file, text } of sources) {
      /* `this`/`AUTHORED` name the store only in the store's own file. In
       * another module they are that module's object, not a second writer to
       * the store (World.present is its own named answer, for one). */
      const receivers = receiversOf(text).filter((r) =>
        file === owner || (r !== 'this' && r !== 'AUTHORED'));
      const hits = findWrites(text, field, receivers);
      if (hits.length === 0) continue;
      found.set(file, hits);
      total += hits.length;
      if (file !== owner) {
        violations.push({ field, file, hits });
        continue;
      }
      for (const hit of hits) {
        const method = methodAt(text, hit.line);
        if (!OWNER_METHODS.has(method)) {
          violations.push({ field, file: `${file} (${method})`, hits: [hit] });
        }
      }
    }
    writers.set(field, found);
    counts.set(field, total);
  }
  return { violations, writers, counts };
}

// Every TS file under src/, posix-separated and sorted, so a run's output is
// comparable to the last one's.
function sourceFiles(dir = SOURCE_DIR, out = []) {
  for (const entry of readdirSync(join(root, dir), { withFileTypes: true })) {
    const path = `${dir}/${entry.name}`;
    if (entry.isDirectory()) sourceFiles(path, out);
    else if (entry.name.endsWith('.ts')) out.push(path);
  }
  return dir === SOURCE_DIR ? out.sort() : out;
}

test('single writer: a pinned authored-world field is written only by its fill point', () => {
  const files = sourceFiles();
  assert.ok(files.length > 10, `no .ts files found under ${SOURCE_DIR}/ — the walk is broken, not the tree clean`);
  const storeText = readFileSync(join(root, STORE), 'utf8');
  const fields = storeFields(storeText);
  assert.ok(fields.length >= 30, 'the store class has no declared fact fields — the scan would prove nothing');
  const sources = files.map((file) => ({ file, text: readFileSync(join(root, file), 'utf8') }));
  const result = analyse({ sources, fields });
  const unowned = new Set(result.violations.map(({ field }) => field));

  // PRINT, ALWAYS: this is the evidence the row is looking at the tree.
  for (const field of fields) {
    const found = result.writers.get(field);
    const where = [...found.entries()]
      .map(([file, hits]) => `${file}:${hits.map((hit) => hit.line).join(',')}`)
      .join(' ');
    console.log(
      `${field.padEnd(20)} ${String(result.counts.get(field)).padStart(3)} write(s) ` +
      `${unowned.has(field) ? 'UNOWNED WRITER' : 'ok'.padEnd(14)} ${where}`,
    );
  }
  const total = [...result.counts.values()].reduce((sum, n) => sum + n, 0);
  console.log(`MAP    ${fields.length} authored field(s), ${total} write(s) over ` +
              `${files.length} ${SOURCE_DIR}/**.ts file(s) scanned`);

  if (result.violations.length > 0) {
    assert.fail(
      `an authored field is written outside the ONE store fill point:\n` +
        result.violations
          .map(({ field, file, hits }) =>
            `  ${field} — ${file}:${hits.map((hit) => hit.line).join(',')} ` +
            `(${hits.map((hit) => hit.shape).join(', ')})`)
          .join('\n') +
        `\n\nEither remove the write (pages read through World getters), or put it in ` +
        `${STORE}'s reset/adoptLanes/recordGift/authoredSet with a reason. ` +
        `A second writer is the defect this row exists to catch.`,
    );
  }
});

test('single writer: the store has one instance and one lane fill method', () => {
  const files = sourceFiles();
  const sources = files.map((file) => ({ file, text: readFileSync(join(root, file), 'utf8') }));
  const stores = [];
  const fillDefs = [];
  const fillCalls = [];
  for (const { file, text } of sources) {
    const stripped = stripComments(text);
    for (const m of stripped.matchAll(/\bnew\s+AuthoredWorld\s*\(/g)) {
      const line = stripped.slice(0, m.index).split('\n').length;
      stores.push(`${file}:${line}`);
    }
    for (const m of stripped.matchAll(/^  adoptLanes\([^)]*\)\s*:\s*(?:bool|void)\s*\{/gm)) {
      fillDefs.push(`${file}:${stripped.slice(0, m.index).split('\n').length}`);
    }
    for (const m of stripped.matchAll(/\.adoptLanes\s*\(/g)) {
      fillCalls.push(`${file}:${stripped.slice(0, m.index).split('\n').length}`);
    }
  }
  assert.equal(stores.length, 1, `there must be exactly ONE store instance, found at ${stores.join(', ')}`);
  assert.match(stores[0], new RegExp(`^${STORE.replace('.', '\\.')}:`),
    'the ONE store instance must live in world_author.ts');
  assert.equal(fillDefs.length, 1, `adoptLanes must be defined once, found at ${fillDefs.join(', ')}`);
  assert.match(fillDefs[0], new RegExp(`^${STORE.replace('.', '\\.')}:`),
    'the ONE fill method must live in world_author.ts');
  for (const call of fillCalls) {
    assert.match(call, new RegExp(`^${STORE.replace('.', '\\.')}:|^src/world\\.ts:`),
      `${call} calls the fill method from outside the store or the World view`);
  }
  console.log(`STORE  ${stores.length} instance(s), ${fillDefs.length} fill method(s), ` +
              `${fillCalls.length} fill call(s) over ${files.length} AS file(s)`);
});

test('single writer: every detected write shape is caught, and only a write is', () => {
  const fields = ['playing'];
  const sources = [
    {
      file: STORE,
      text: [
        'export class AuthoredWorld {',
        '  playing: u8 = 0;',
        '  adoptLanes(): bool { this.playing = 1; this.playing++; ++this.playing; this.playing += 2; this.playing -= 1; return true; }',
        '  findOther(): void { this.playing = 9; }',
        '}',
        '',
      ].join('\n'),
    },
    {
      file: 'src/pages/home.ts',
      text: [
        'const read = (w) => w.playing; /* a read, not a write */',
        'const eq = (w) => w.playing == 1 || w.playing >= 0 || w.playing <= 1 || w.playing != 0;',
        '// prose that spells the shape: w.playing = 1 is the door',
        'export function f() { const w = authoredWorld(); w.playing = 0; }',
        '',
      ].join('\n'),
    },
    {
      file: 'src/pages/play.ts',
      text: [
        'export function g() {',
        '  const s = authoredWorld();',
        '  s.playing = 1;',
        '}',
        '',
      ].join('\n'),
    },
  ];
  const result = analyse({ sources, fields });
  const found = new Set(result.violations.map(({ file, hits }) =>
    `${file}:${hits[0].line}`));

  // Five shapes in the owner's fill point, one in its second method, one
  // stranger write and one through an alias — eight writes in total.
  assert.equal(result.counts.get('playing'), 8, 'every write is counted, not silently dropped');
  assert.equal(found.has(`${STORE}:3`), false, 'the declared fill point is not a violation');
  assert.equal(result.violations.some(({ file, hits }) =>
    file.includes('findOther') && hits[0].line === 4), true,
  'a second method in the owner file is a new writer');
  assert.equal(result.violations.filter(({ file }) => file === 'src/pages/home.ts').length, 1,
    'a read, comparisons and a comment are not writes; the store on line 4 is one');
  assert.match(result.violations.find(({ file }) => file === 'src/pages/home.ts').hits[0].shape,
    /w\.playing =/, 'the reported shape is the text the reader has to look at');
  assert.equal(found.has('src/pages/play.ts:3'), true,
    'a local alias of authoredWorld() is followed, so it cannot hide a writer');

  // A declared field nobody writes is still counted, not a failure.
  const renamed = analyse({
    sources: [{ file: STORE, text: 'export class A { other: u8 = 0; }\n' }], fields,
  });
  assert.deepEqual(renamed.violations, [], 'no write to the mapped field is not a violation');
  assert.equal(renamed.counts.get('playing'), 0, 'the field has zero writes');
});
