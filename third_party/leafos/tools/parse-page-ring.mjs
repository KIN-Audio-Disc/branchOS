// parse-page-ring.mjs — read a typed RING declaration without an AS compiler.
// Pages speak degrees; Kestrel speaks BAM16 clock units. This reader is shared
// by the sync tool, the registry generator and the gates so they cannot
// disagree about what a page declared.
import assert from 'node:assert/strict';

const GESTURES = ['tap', 'hold', 'motion'];
const ROW = /\{\s*id:\s*"([^"]+)",\s*degrees:\s*(\d+)(?:,\s*target:\s*"([^"]*)")?(?:,\s*gestures:\s*\[([^\]]*)\])?(?:,\s*on:\s*\{([^}]*)\})?\s*\}/g;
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
    assert.ok(action.startsWith('@') && /^@[A-Za-z][A-Za-z0-9_]*$/.test(action),
      `${label}: sector ${id} binds ${gesture} to malformed action ${action} (want @name)`);
    assert.equal(bindings[gesture], '',
      `${label}: sector ${id} repeats the ${gesture} binding`);
    bindings[gesture] = action.slice(1);
  }
  assert.equal(text.replace(BINDING, '').replace(/[\s,]/g, ''), '',
    `${label}: sector ${id} has a malformed on binding (${matched || text})`);
  return bindings;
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
