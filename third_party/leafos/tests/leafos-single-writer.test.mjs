// leafos single-writer gate — AGENTS.md §3 ("single writer"), made mechanical.
//
// WHAT THIS ROW IS FOR. "One writer per fact" was a rule upheld by hand, and
// the fact lost: `c->playing` accumulated FOUR writers in a handful of commits
// and a refactor had to dedupe them one at a time. A rule that only a reviewer
// remembers is a rule with no gate. This row reads a MAP of `lk_core` fields to
// the file(s) allowed to write them (`tests/single-writer-map.json`), greps
// `src/**/*.c` for writes to every mapped field, and FAILS naming the field,
// the file, the line and the owner(s) when a write appears anywhere else.
//
// WHY A JSON MAP AND NOT AN INLINE TABLE. The map is the deliverable's EDITABLE
// half: adding a field is meant to be a deliberate act with a diff, so it lives
// beside the test exactly as `tests/comment-budget-allowlist.json` does — data a
// reviewer reads without reading the checker.
//
// EVERY MEMBER IS ACCOUNTED FOR. A member of `lk_core` is either MAPPED (its
// writers are declared, as above), IGNORED (`tests/single-writer-ignore.json`:
// an aggregate whose interior is the state, so a field-level scan cannot see a
// write to it in the first place, WITH a one-line reason), or UNCHECKED. An
// unchecked member is quiet only while nothing writes it: a detected write to a
// field that is neither mapped nor ignored FAILS this row, which is the case
// the map's silence used to hide (52 of 59 members were unchecked, and green
// read as "single writer enforced"). So the first write to a new field forces a
// decision, and the ignore list is a claim a reviewer can weigh rather than a
// place to put a field nobody has looked at. A multi-writer field that IS
// mapped lists every writer and a one-line reason; an entry with a placeholder
// reason is a field hiding.
//
// SHAPES DETECTED, exactly and only these, through the name `c` (and through a
// local alias bound as `lk_core *k = c;` in the same file):
//
//   c->field =        c->field +=   c->field -=   c->field *=   c->field /=
//   c->field %=       c->field &=   c->field |=   c->field ^=   c->field <<=
//   c->field >>=      c->field++    c->field--    ++c->field    --c->field
//
// Comments are stripped and string/char literal bodies blanked before scanning,
// so prose that SPELLS the shape ("a write is `c->playing = 1`") is not a write
// and cannot redden this row. Line numbers survive both blanks.
//
// WHAT IT DOES NOT CATCH — stated because a check that overclaims is worse than
// a narrow one (§5), and because the next reader will otherwise assume it:
//
//   * writes through any receiver other than `c` or a same-file
//     `lk_core *alias = c;` — a `lk_core *x` PARAMETER (the header's own
//     prototypes can name it anything), a pointer reached through a struct, or
//     `const`-stripped pointer arithmetic;
//   * `(*c).field`, `c[0].field`, and any other dereference spelling;
//   * nested members: this is a `lk_core` FIELD map, so `c->browse.cursor = 3`
//     is invisible (`->browse` is mapped or not; its interior is not);
//   * `memcpy`, `memset`, whole-struct assignment, and a write through a
//     pointer taken as `&c->field` and then stored to;
//   * fields of a SECOND core object (`lk_core a, b;` — writes still say `c`);
//   * anything behind the preprocessor: `#if 0` text is scanned as code, and a
//     macro that expands to `c->field = …` is invisible at the call site.
//
// It is a grep, and it is worth having as one: every write it MISSES is a write
// that already needed the reviewer this row is trying to replace, while every
// write it CATCHES is a fourth writer found in CI instead of in a refactor.
//
// The map path can be pointed elsewhere with LEAFOS_SINGLE_WRITER_MAP (and the
// ignore list with LEAFOS_SINGLE_WRITER_IGNORE), which is how the failing path
// is demonstrated without editing the tree:
//
//   node --test tests/leafos-single-writer.test.mjs
//   LEAFOS_SINGLE_WRITER_MAP=/tmp/one-owner.json node --test tests/leafos-single-writer.test.mjs
//
// Toolchain-free: node stdlib only (node:test, assert, fs, path, url), so it
// runs wherever `npm test` runs.
import assert from 'node:assert/strict';
import test from 'node:test';
import { existsSync, readdirSync, readFileSync } from 'node:fs';
import { join } from 'node:path';
import { root } from './harness.mjs';

const SOURCE_DIR = 'src';
const SOURCE_EXT = '.c';
const CORE_HEADER = 'include/leafos/leafos_core.h';

const mapPath =
	process.env.LEAFOS_SINGLE_WRITER_MAP ?? join(root, 'tests', 'single-writer-map.json');
const ignorePath =
	process.env.LEAFOS_SINGLE_WRITER_IGNORE ?? join(root, 'tests', 'single-writer-ignore.json');
// Named in a failure exactly as it was read, so an override run reports the
// file it actually judged rather than the one it normally judges.
const mapLabel = mapPath.startsWith(root) ? mapPath.slice(root.length) : mapPath;
const ignoreLabel = ignorePath.startsWith(root) ? ignorePath.slice(root.length) : ignorePath;

// ── comment and literal stripping ─────────────────────────────────────────
// A write shape inside a comment or a format string is prose, not a store. The
// scanner keeps every newline and every column-0 character honest by replacing
// blanked text with SPACES rather than deleting it, so a reported line number is
// the line the reader will open.
export function stripComments(text) {
	let out = '';
	let mode = 'code';
	for (let i = 0; i < text.length; ) {
		const ch = text[i];
		const next = i + 1 < text.length ? text[i + 1] : '';
		if (mode === 'code') {
			if (ch === '/' && next === '*') {
				mode = 'block';
				out += '  ';
				i += 2;
			} else if (ch === '/' && next === '/') {
				mode = 'line';
				out += '  ';
				i += 2;
			} else if (ch === '"' || ch === "'") {
				mode = 'literal';
				out += ch;
				i += 1;
			} else {
				out += ch;
				i += 1;
			}
			continue;
		}
		if (mode === 'line') {
			if (ch === '\n') mode = 'code';
			out += ch === '\n' ? '\n' : ' ';
			i += 1;
			continue;
		}
		if (mode === 'block') {
			if (ch === '*' && next === '/') {
				mode = 'code';
				out += '  ';
				i += 2;
				continue;
			}
			out += ch === '\n' ? '\n' : ' ';
			i += 1;
			continue;
		}
		// literal: keep the delimiters, blank the body so a format string that
		// resembles a store cannot be read as one.
		if (ch === '\\') {
			out += '  ';
			i += 2;
			continue;
		}
		if (ch === '"' || ch === "'") {
			mode = 'code';
			out += ch;
			i += 1;
			continue;
		}
		out += ch === '\n' ? '\n' : ' ';
		i += 1;
	}
	return out;
}

// ── the detector ──────────────────────────────────────────────────────────
// A receiver is `c` or a local alias, and it must not be the tail of a longer
// identifier (`bc->playing`) or of a member chain (`x.c->playing`).
const ALIAS = /\blk_core\s*\*\s*(?:const\s+)?([A-Za-z_]\w*)(?:\s*const)?\s*=\s*c\s*;/g;

// `=` and `op=` but never `==`; `<<=`/`>>=`; and the two increment forms. `>=`,
// `<=` and `!=` are deliberately not in the class — they read, they do not write.
const TAIL = '(?:\\+\\+|--|<<=|>>=|[-+*/%&|^]?=(?!=))';

export function receiversOf(text) {
	const names = new Set(['c']);
	for (const match of text.matchAll(ALIAS)) names.add(match[1]);
	return [...names];
}

export function findWrites(text, field, receivers) {
	const stripped = stripComments(text);
	const lines = stripped.split('\n');
	const hits = [];
	for (const recv of receivers) {
		const head = `(?<![A-Za-z0-9_.>])${recv}->${field}`;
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

// ── the `lk_core` member list, so a map typo cannot create a dead check ────
export function coreMembers(headerText) {
	const start = headerText.indexOf('typedef struct lk_core {');
	const end = headerText.indexOf('} lk_core;');
	if (start < 0 || end < 0 || end < start) return null;
	const body = stripComments(headerText.slice(start + 'typedef struct lk_core {'.length, end));
	const members = new Set();
	for (const statement of body.split(';')) {
		for (const declarator of statement.split(',')) {
			const match = declarator.match(/([A-Za-z_]\w*)\s*(?:\[[^\]]*\])?\s*$/);
			if (match) members.add(match[1]);
		}
	}
	return members;
}

// ── the measurement, pure so the failure paths below are the same code ─────
export function analyse({ sources, fields, members, ignored = [] }) {
	const writers = new Map();
	const silent = [];
	const counts = new Map();
	const violations = [];
	for (const entry of fields) {
		const receivers = new Map(sources.map(({ file, text }) => [file, receiversOf(text)]));
		const found = new Map();
		let total = 0;
		for (const { file, text } of sources) {
			const hits = findWrites(text, entry.field, receivers.get(file));
			if (hits.length === 0) continue;
			found.set(file, hits);
			total += hits.length;
		}
		writers.set(entry.field, found);
		counts.set(entry.field, total);

		const declared = new Set(entry.owners.map((owner) => owner.file));
		for (const [file, hits] of found) {
			if (!declared.has(file)) violations.push({ field: entry.field, file, hits });
		}
		// A mapped owner with no write is a map entry that has gone dead (the
		// field was renamed, or the writer moved and the map was not read).
		// Reported, never a red: it costs nothing and it is the evidence the map
		// is looking at the tree rather than at itself.
		for (const file of declared) {
			if (!found.has(file)) silent.push({ field: entry.field, file });
		}
	}

	// A member that is neither mapped nor ignored is UNCHECKED, and unchecked is
	// quiet only while nothing writes it: the first write is a red, because a
	// field nobody has decided about is exactly how a fourth writer hides. An
	// IGNORED member's write is reported but does not fail — the ignore entry's
	// reason is the claim that no field-level owner exists to name.
	const mapped = new Set(fields.map((entry) => entry.field));
	const ignoredFields = new Set(ignored.map((entry) => entry.field));
	const unmapped = [];
	const ignoredWrites = [];
	for (const field of members) {
		if (mapped.has(field)) continue;
		const found = new Map();
		for (const { file, text } of sources) {
			const hits = findWrites(text, field, receiversOf(text));
			if (hits.length > 0) found.set(file, hits);
		}
		if (found.size === 0) continue;
		const target = ignoredFields.has(field) ? ignoredWrites : unmapped;
		for (const [file, hits] of found) target.push({ field, file, hits });
	}
	return { violations, silent, writers, counts, members, unmapped, ignoredWrites };
}

function readMap(path) {
	let parsed;
	try {
		parsed = JSON.parse(readFileSync(path, 'utf8'));
	} catch (error) {
		assert.fail(`${path} is not readable JSON: ${error.message}`);
	}
	assert.ok(Array.isArray(parsed.fields), `${path} must carry a fields array`);
	return parsed;
}

function readIgnore(path) {
	let parsed;
	try {
		parsed = JSON.parse(readFileSync(path, 'utf8'));
	} catch (error) {
		assert.fail(`${path} is not readable JSON: ${error.message}`);
	}
	assert.ok(Array.isArray(parsed.ignored), `${path} must carry an ignored array`);
	return parsed;
}

// Every source file under src/, posix-separated and sorted, so a run's output
// is comparable to the last one's.
function sourceFiles(dir = SOURCE_DIR, out = []) {
	for (const entry of readdirSync(join(root, dir), { withFileTypes: true })) {
		const path = `${dir}/${entry.name}`;
		if (entry.isDirectory()) sourceFiles(path, out);
		else if (entry.name.endsWith(SOURCE_EXT)) out.push(path);
	}
	return dir === SOURCE_DIR ? out.sort() : out;
}

test('single writer: a mapped lk_core field is written only by its declared owners', () => {
	const files = sourceFiles();
	assert.ok(files.length > 0, `no ${SOURCE_EXT} files found under ${SOURCE_DIR}/ — the walk is broken, not the tree clean`);

	const map = readMap(mapPath);
	assert.ok(map.fields.length > 0, 'the map names no field, so this row proves nothing');
	const ignore = readIgnore(ignorePath);

	const members = coreMembers(readFileSync(join(root, CORE_HEADER), 'utf8'));
	assert.ok(members instanceof Set && members.size > 0, `cannot read the member list of struct lk_core from ${CORE_HEADER}`);

	// The map is only a mechanism if its entries stay legible: a duplicate
	// field, a field that is not a member of lk_core, a missing owner file or a
	// placeholder reason all make it a place where a write can hide.
	const seen = new Set();
	for (const entry of map.fields) {
		assert.equal(typeof entry.field, 'string', `map entry without a field: ${JSON.stringify(entry)}`);
		assert.ok(!seen.has(entry.field), `duplicate map entry: ${entry.field}`);
		seen.add(entry.field);
		assert.ok(
			members.has(entry.field),
			`map entry ${entry.field} is not a member of struct lk_core — a typo here makes the entry a check on nothing`,
		);
		assert.ok(Array.isArray(entry.owners) && entry.owners.length > 0, `map entry ${entry.field} declares no owner`);
		const owners = new Set();
		for (const owner of entry.owners) {
			assert.equal(typeof owner.file, 'string', `owner without a file on ${entry.field}`);
			assert.ok(!owners.has(owner.file), `duplicate owner ${owner.file} on ${entry.field}`);
			owners.add(owner.file);
			assert.ok(
				owner.file.startsWith(`${SOURCE_DIR}/`) && owner.file.endsWith(SOURCE_EXT),
				`owner ${owner.file} on ${entry.field} is not a ${SOURCE_DIR}/**${SOURCE_EXT} file this row scans`,
			);
			assert.ok(
				existsSync(join(root, owner.file)),
				`owner ${owner.file} on ${entry.field} is not in the tree — a missing path silently narrows the check`,
			);
			assert.ok(
				typeof owner.why === 'string' && owner.why.trim().length >= 20,
				`owner ${owner.file} on ${entry.field} needs a reason a reviewer can weigh, not a placeholder`,
			);
		}
	}

	// An ignore entry is a CLAIM, so it is held to the same legibility as a map
	// entry: it must name a real member, must not also be mapped (that would be
	// two answers to one question), and must carry a reason. A member in NEITHER
	// file is unchecked, which is allowed only until something writes it.
	const ignoredSeen = new Set();
	for (const entry of ignore.ignored) {
		assert.equal(typeof entry.field, 'string', `ignore entry without a field: ${JSON.stringify(entry)}`);
		assert.ok(!ignoredSeen.has(entry.field), `duplicate ignore entry: ${entry.field}`);
		ignoredSeen.add(entry.field);
		assert.ok(
			members.has(entry.field),
			`ignore entry ${entry.field} is not a member of struct lk_core — a typo here hides nothing but proves nothing`,
		);
		assert.ok(
			!seen.has(entry.field),
			`${entry.field} is both mapped and ignored: one field cannot have two answers about its writers`,
		);
		assert.ok(
			typeof entry.why === 'string' && entry.why.trim().length >= 20,
			`ignore entry ${entry.field} needs a reason a reviewer can weigh, not a placeholder`,
		);
	}

	const sources = files.map((file) => ({ file, text: readFileSync(join(root, file), 'utf8') }));
	const result = analyse({ sources, fields: map.fields, members, ignored: ignore.ignored });
	const unowned = new Set(result.violations.map(({ field }) => field));

	// PRINT, ALWAYS. A count that is only visible when it turns red is a
	// surprise, not a gate: this is the evidence the row is looking at the tree.
	for (const entry of map.fields) {
		const found = result.writers.get(entry.field);
		const where = [...found.entries()]
			.map(([file, hits]) => `${file}:${hits.map((hit) => hit.line).join(',')}`)
			.join(' ');
		const owners = entry.owners.length === 1 ? '1 owner' : `${entry.owners.length} owners`;
		const verdict = unowned.has(entry.field) ? 'UNOWNED WRITER' : 'ok';
		console.log(
			`${entry.field.padEnd(20)} ${String(result.counts.get(entry.field)).padStart(3)} write(s)  ` +
				`${owners.padEnd(9)} ${verdict.padEnd(14)} ${where}`,
		);
	}
	// An ignored field that DOES show a write is printed: it passes by the ignore
	// entry's reason, never by silence, and the next reader sees the write shape
	// the scan could see after all.
	for (const { field, file, hits } of result.ignoredWrites) {
		console.log(
			`IGNORED ${field} ${hits.length} write(s) ${file}:${hits.map((hit) => hit.line).join(',')} ` +
				`(passes: ${ignoreLabel} says why it has no single writer)`,
		);
	}
	const totalWrites = [...result.counts.values()].reduce((sum, n) => sum + n, 0);
	const singleOwner = map.fields.filter((entry) => entry.owners.length === 1).length;
	const unchecked = members.size - map.fields.length - ignore.ignored.length;
	console.log(
		`MAP    ${map.fields.length} mapped + ${ignore.ignored.length} ignored + ${unchecked} unchecked ` +
			`of ${members.size} lk_core member(s), ${singleOwner} mapped with one owner and ` +
			`${map.fields.length - singleOwner} with several, ${totalWrites} write(s) over ` +
			`${files.length} ${SOURCE_DIR}/**${SOURCE_EXT} file(s) scanned`,
	);

	for (const { field, file } of result.silent) {
		console.log(
			`SILENT ${field} — ${file} is a declared owner and no write shape was found there; ` +
				`the entry is dead (renamed field, or the writer moved) and should be corrected`,
		);
	}

	// THE FIRST FAILURE: a write to a member nobody has decided about. This is
	// the case the map's silence used to hide, so the message asks for the
	// decision rather than assuming the write is wrong.
	if (result.unmapped.length > 0) {
		assert.fail(
			`a write to an lk_core member that is neither mapped nor ignored:\n` +
				result.unmapped
					.map(
						({ field, file, hits }) =>
							`  ${field} — ${file}:${hits.map((hit) => hit.line).join(',')} ` +
							`(${hits.map((hit) => hit.shape).join(', ')})`,
					)
					.join('\n') +
				`\n\nDecide what the field IS: add it to ${mapLabel} with its owner(s) and a one-line\n` +
				`reason, or to ${ignoreLabel} with the reason it has no single writer.\n` +
				`A write nobody has decided about is the fourth-writer case this row exists to catch.`,
		);
	}

	// THE SECOND FAILURE: a write outside the declared owners. This narrows a
	// field to a set of files and never claims the write ORDER is right — a
	// write that belongs to an owner file is still the reviewer's to weigh.
	if (result.violations.length > 0) {
		assert.fail(
			`a mapped lk_core field is written outside its declared owner(s) in ${mapLabel}:\n` +
				result.violations
					.map(
						({ field, file, hits }) =>
							`  ${field} — ${file}:${hits.map((hit) => hit.line).join(',')} ` +
							`(${hits.map((hit) => hit.shape).join(', ')})`,
					)
					.join('\n') +
				`\n\nEither the write belongs in an owner (move it there — that is the dedupe this row exists to\n` +
				`force), or the field genuinely has another door: add the file to that field's owners WITH a\n` +
				`one-line reason. Both are legitimate ways to be green; an unowned writer is not.`,
		);
	}
});

test('single writer: load/mount validation has no file-scope stage window', () => {
	const files = sourceFiles();
	const header = readFileSync(join(root, CORE_HEADER), 'utf8');
	for (const [name, value] of [
		['LK_STAGE_ARENA_BYTES', '480'],
		['LK_USER_STAGE_BYTES', '128'],
		['LK_PACK_STAGE_BYTES', '352'],
	]) {
		assert.match(
			header,
			new RegExp(`#define ${name} ${value}u\\b`),
			`${CORE_HEADER} must name this stage budget, not a per-TU constant`,
		);
	}
	assert.match(
		header,
		/static inline uint8_t \*lk_stage_mem\(lk_core \*c\)/,
		'the stage must be derived from a core pointer, not shared',
	);

	// A staging WINDOW is a static object whose type is a validation record:
	// the old `g_stage` names are refused by name, and a renamed copy of the
	// same shape is caught by type. `g_art` is deliberately outside this row:
	// it is a decoded TILE (a drawn artefact), not a load/mount candidate.
	const stageTypes = [
		'lk_user_state_t',
		'lk_user_stage_t',
		'lk_pack_state',
		'lk_pack_probe',
		'lk_pack_rows',
		'pica_cat_t',
		'lk_pack_io',
	];
	const declaration = new RegExp(
		`\\bstatic\\s+(?:const\\s+)?(?:[A-Za-z_]\\w*\\s+)*(${stageTypes.join('|')})\\s+(?:[A-Za-z_]\\w*\\s*(?:\[[^\\]]*\\])?\\s*,?\\s*)+;`,
		'g',
	);
	const hits = [];
	for (const file of files) {
		const stripped = stripComments(readFileSync(join(root, file), 'utf8'));
		const lines = stripped.split('\n');
		lines.forEach((line, index) => {
			if (/\bg_stage\b/.test(line))
				hits.push(`${file}:${index + 1} names g_stage`);
			for (const match of line.matchAll(declaration))
				hits.push(`${file}:${index + 1} static ${match[1]} stage window`);
		});
	}
	for (const file of ['src/user.c', 'src/pack.c']) {
		const text = readFileSync(join(root, file), 'utf8');
		assert.match(
			text,
			/lk_stage_mem\(c\)/,
			`${file} must take its validation window from the calling core`,
		);
	}
	console.log(
		`STAGE  ${files.length} ${SOURCE_DIR}/**${SOURCE_EXT} file(s) scanned, ` +
			`${stageTypes.length} staging type(s), ${hits.length} file-scope window(s)`,
	);
	assert.deepEqual(
		hits,
		[],
		`a load/mount stage must be per core:\n${hits.map((hit) => `  ${hit}`).join('\n')}`,
	);
});

test('single writer: every detected write shape is caught, and only a write is', () => {
	const members = new Set(['playing']);
	const fields = [{ field: 'playing', owners: [{ file: 'src/owner.c', why: 'synthetic single owner for this row' }] }];
	const sources = [
		{
			file: 'src/owner.c',
			text: [
				'void a(lk_core *c) { c->playing = 1; }',
				'void b(lk_core *c) { c->playing++; }',
				'void c2(lk_core *c) { ++c->playing; }',
				'void d(lk_core *c) { c->playing += 2; }',
				'void e(lk_core *c) { c->playing -= 1; }',
				'',
			].join('\n'),
		},
		{
			file: 'src/stranger.c',
			text: [
				'int read(const lk_core *c) { return c->playing; } /* a read, not a write */',
				'int eq(const lk_core *c) { return c->playing == 1 || c->playing >= 0 || c->playing <= 1 || c->playing != 0; }',
				'/* prose that spells the shape: c->playing = 1 is the door */',
				'void put(const char *s) { (void)s; }',
				'void f(lk_core *c) { c->playing = 0; }',
				'',
			].join('\n'),
		},
		{
			file: 'src/alias.c',
			text: [
				'void g(lk_core *c) {',
				'  lk_core *k = c;',
				'  k->playing = 1;',
				'}',
				'',
			].join('\n'),
		},
	];

	const result = analyse({ sources, fields, members });
	const found = new Set(result.violations.map(({ file, hits }) => `${file}:${hits[0].line}`));

	// Three files, seven writes: five shapes in the owner, one stranger, one alias.
	assert.equal(result.counts.get('playing'), 7, 'every write is counted, not silently dropped');
	assert.equal(found.has('src/owner.c:1'), false, 'a write in the declared owner is not a violation');
	assert.equal(found.has('src/owner.c:5'), false, 'a `-=` in the declared owner is not a violation either');
	// Stranger file: the READ, the `==`/`>=`/`<=`/`!=` comparisons and the comment
	// are not writes — only line 5 is.
	assert.equal(
		result.violations.filter(({ file }) => file === 'src/stranger.c').length,
		1,
		'a read, a comparison and a comment are not writes; the store on the last line is one',
	);
	assert.match(
		result.violations.find(({ file }) => file === 'src/stranger.c').hits[0].shape,
		/c->playing =/,
		'the reported shape is the text the reader has to look at',
	);
	// A same-file alias is followed, so `k->playing = 1` is not a hiding place.
	assert.equal(found.has('src/alias.c:3'), true, 'a write through `lk_core *k = c;` is caught');

	// An owner whose file never writes the field is reported SILENT, not failed:
	// the map entry is dead, which is a correction, not a regression.
	assert.deepEqual(result.silent, [], 'every declared owner writes this field in the synthetic tree');
	const renamed = analyse({
		sources: [{ file: 'src/owner.c', text: 'void a(lk_core *c) { c->other = 1; }\n' }],
		fields,
		members,
	});
	assert.equal(renamed.violations.length, 0, 'no write to the mapped field is not a violation');
	assert.deepEqual(renamed.silent, [
		{ field: 'playing', file: 'src/owner.c' },
	], 'a declared owner that never writes the field is reported as a dead entry');

	// A member NEITHER mapped nor ignored: its first write is a red, not silence.
	const wider = new Set(['playing', 'volume']);
	const stranger = [{ file: 'src/stranger.c', text: 'void f(lk_core *c) { c->volume = 1; }\n' }];
	const unmappedResult = analyse({ sources: stranger, fields, members: wider });
	assert.deepEqual(
		unmappedResult.unmapped.map(({ field }) => field),
		['volume'],
		'a write to a member neither mapped nor ignored is reported',
	);
	// The same write under an ignore entry passes the row, and is still REPORTED.
	const ignoredResult = analyse({
		sources: stranger,
		fields,
		members: wider,
		ignored: [{ field: 'volume', why: 'synthetic ignore entry for this row' }],
	});
	assert.deepEqual(ignoredResult.unmapped, [], 'an ignored field is not an unmapped write');
	assert.deepEqual(
		ignoredResult.ignoredWrites.map(({ field }) => field),
		['volume'],
		'but its write is still reported, never silent',
	);
});
