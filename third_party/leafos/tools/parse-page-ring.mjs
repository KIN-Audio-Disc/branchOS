// parse-page-ring.mjs — read a typed RING declaration without an AS compiler.
// Pages speak degrees; Kestrel speaks BAM16 clock units. This reader is shared
// by the sync tool, the registry generator and the gates so they cannot
// disagree about what a page declared.
import assert from 'node:assert/strict';

const GESTURES = ['tap', 'hold', 'motion'];
const ROW = /\{\s*id:\s*"([^"]+)",\s*degrees:\s*(\d+)(?:,\s*target:\s*"([^"]*)")?(?:,\s*gestures:\s*\[([^\]]*)\])?(?:,\s*on:\s*\{([^}]*)\})?\s*\}/g;
const LIST_ROW = /\{\s*id:\s*"([^"]+)",\s*cy:\s*(\d+),\s*r:\s*(\d+)\s*\}/g;
const BINDING = /([A-Za-z_][A-Za-z0-9_]*)\s*:\s*"([^"]*)"/g;

/* A page's optional `on` map binds a gesture to an @action. The parser reads
 * it without an AS compiler and rejects anything that could not be generated
 * into the fixed three-slot table. */
function parseBindings(text, label, id) {
  const bindings = { tap: '', hold: '', motion: '' };
  if (text === undefined) return bindings;
  let matched = '';
  for (const m of text.matchAll(BINDING)) {
    matched += m[0];
    const gesture = m[1];
    const action = m[2];
    assert.ok(GESTURES.includes(gesture),
      `${label}: sector ${id} binds unknown gesture ${gesture}`);
    /* An empty action is the explicit unbound spelling. It is what lets a
     * flat RING row satisfy TypeScript's required class fields without a
     * suppression comment; the default binding is still three empty slots. */
    assert.ok(action === '' ||
      (action.startsWith('@') && /^@[A-Za-z][A-Za-z0-9_]*$/.test(action)),
      `${label}: sector ${id} binds ${gesture} to malformed action ${action} (want @name or empty)`);
    assert.equal(bindings[gesture], '',
      `${label}: sector ${id} repeats the ${gesture} binding`);
    bindings[gesture] = action === '' ? '' : action.slice(1);
  }
  assert.equal(text.replace(BINDING, '').replace(/[\s,]/g, ''), '',
    `${label}: sector ${id} has a malformed on binding (${matched || text})`);
  return bindings;
}

/* The page's identity, read without an AS compiler. */
export function parsePageMeta(source, label) {
  const page = /export const PAGE: PageDecl = \{([^}]*)\};/.exec(source);
  assert.ok(page, `${label}: no typed PageDecl declaration`);
  const field = (name, pattern) => {
    const match = new RegExp(`(?:^|\\s)${name}:\\s*(${pattern})`).exec(page[1]);
    assert.ok(match, `${label}: PAGE has no ${name}`);
    return match[1];
  };
  const id = Number(field('id', '\\d+'));
  const screen = field('screen', '"[^"]+"').replace(/"/g, '');
  const module = field('module', '"[^"]+"').replace(/"/g, '');
  const medallion = field('medallion', 'true|false') === 'true';
  assert.ok(Number.isInteger(id) && id >= 0, `${label}: bad page id`);
  assert.match(screen, /^[a-z][a-z0-9_]*$/, `${label}: bad screen name`);
  assert.match(module, /^[a-z][a-z0-9_]*$/, `${label}: bad module name`);
  return { id, screen, module, medallion };
}

/* A list page's typed ROWS. Pages without a list omit the declaration; the
 * generators record an empty row set for them. This reader shares the ring
 * parser's comment stripping so no second spelling of a row can drift. */
export function parsePageRows(source, label) {
  if (!/export const ROWS:\s*ListRow\[\]/.test(source)) return null;
  const match = /export const ROWS:\s*ListRow\[\]\s*=\s*\[([\s\S]*?)\n\];/.exec(source);
  assert.ok(match, `${label}: no typed ListRow[] declaration`);
  const body = match[1].replace(/\/\*[\s\S]*?\*\//g, '').replace(/\/\/[^\n]*/g, '');
  const rows = [...body.matchAll(LIST_ROW)].map((m) => ({
    id: m[1], cy: Number(m[2]), r: Number(m[3])
  }));
  assert.ok(rows.length > 0, `${label}: ROWS has no row`);
  const remainder = body.replace(LIST_ROW, '').replace(/[\s,]/g, '');
  assert.equal(remainder, '', `${label}: ROWS has a row the parser did not read`);
  const ids = rows.map((r) => r.id);
  assert.equal(new Set(ids).size, ids.length, `${label}: repeated row id`);
  for (const r of rows) {
    assert.ok(Number.isInteger(r.cy) && r.cy >= 0 && r.cy <= 240,
      `${label}: row ${r.id} centre ${r.cy} is outside the panel`);
    assert.ok(Number.isInteger(r.r) && r.r > 0 && r.r <= 120,
      `${label}: row ${r.id} radius ${r.r} is not a positive half-band`);
    assert.ok(r.cy - r.r >= 0 && r.cy + r.r <= 240,
      `${label}: row ${r.id} band leaves the panel`);
  }
  return { ids, centres: rows.map((r) => r.cy), radii: rows.map((r) => r.r) };
}

export function degreesToBam(degrees) {
  assert.ok(Number.isInteger(degrees) && degrees >= 0 && degrees < 360,
    `ring angle ${degrees} is not a degree in 0..359`);
  return Math.round(degrees * 65536 / 360) & 0xffff;
}

export function parsePageRing(source, label) {
  const match = /export const RING:\s*RingSector\[\]\s*=\s*\[([\s\S]*?)\n\];/.exec(source);
  assert.ok(match, `${label}: no typed RingSector[] declaration`);
  // Rows may carry explanatory comments; they are not part of the declaration.
  const body = match[1].replace(/\/\*[\s\S]*?\*\//g, '').replace(/\/\/[^\n]*/g, '');
  const rows = [...body.matchAll(ROW)]
    .map((m) => ({
      id: m[1],
      degrees: Number(m[2]),
      target: m[3] ?? '',
      gestures: m[4] === undefined ? ['tap']
        : m[4].split(',').map((g) => g.trim().replace(/^"|"$/g, '')).filter(Boolean),
      bindings: parseBindings(m[5], label, m[1])
    }));
  assert.ok(rows.length > 0, `${label}: RING has no sector rows`);
  const remainder = body.replace(ROW, '').replace(/[\s,]/g, '');
  assert.equal(remainder, '', `${label}: RING has a row the parser did not read`);
  const ids = rows.map((r) => r.id);
  assert.equal(new Set(ids).size, ids.length, `${label}: repeated sector id`);
  const angles = new Set();
  for (const r of rows) {
    assert.ok(Number.isInteger(r.degrees) && r.degrees >= 0 && r.degrees < 360,
      `${label}: sector ${r.id} angle ${r.degrees} is not a degree in 0..359`);
    assert.ok(!angles.has(r.degrees), `${label}: repeated sector angle ${r.degrees}`);
    angles.add(r.degrees);
    assert.ok(r.gestures.length > 0, `${label}: sector ${r.id} declares no gestures`);
    for (const gesture of r.gestures) {
      assert.ok(GESTURES.includes(gesture),
        `${label}: sector ${r.id} names unknown gesture ${gesture}`);
    }
    assert.equal(new Set(r.gestures).size, r.gestures.length,
      `${label}: sector ${r.id} repeats a gesture`);
  }
  return {
    ids: ids,
    degrees: rows.map((r) => r.degrees),
    angles: rows.map((r) => degreesToBam(r.degrees)),
    targets: rows.map((r) => r.target),
    gestures: rows.map((r) => r.gestures),
    bindings: rows.map((r) => r.bindings)
  };
}
