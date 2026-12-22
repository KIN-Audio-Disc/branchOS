// leafos doc-refs gate: a doc that names a thing must name a thing that exists.
//
// THE RULE THIS ROW ENFORCES is the other half of AGENTS.md §8. That section
// moves `file:line` provenance OUT of source comments and INTO the doc that
// owns the subject — `docs/SCREEN.md` for the screens, `docs/RADIAL_OS.md` for
// the ring, `docs/API.md` for the verbs — because a doc is where history and
// citation cost a reader nothing. It also says, in as many words, that "a path
// and a line number are stale the moment either moves". Moving the provenance
// into docs/ therefore moves the whole risk of naming a thing that no longer
// exists there too, and until this row nothing re-read a doc. docs/ is 7,362
// lines across 15 files; a refactor deletes a TU or renames a verb and every
// doc that described it goes on describing it, in the present tense, to the
// next reader.
//
// WHAT IS DURABLE, and therefore what this row checks:
//
//   1. PATHS. Every repo-relative file path a doc mentions still exists —
//      `src/pack.c`, `tools/kin-emu-core/main.c`, `include/leafos/leafos_core.h`.
//      A token counts as a repo path when it has a `/`, its last segment is
//      `name.ext`, and its FIRST segment is an entry at this repo's root (or it
//      starts `./`/`../`, resolved against the doc's own directory). Anything
//      else is not this repo's path and is not judged: another project's tree
//      (`gyrfalcon/src/color.c`, `lib/os/store.svelte`), a glob (`tests/*.test.mjs`),
//      a URL, or a placeholder. That anchoring rule is the difference between a
//      checker and a noise generator, and it is the only heuristic in this file.
//   2. IDENTIFIERS. Every name in this repo's own namespace — `lk_*`, `LK_*`,
//      `KESTREL_*`, `WEAVER_*` — still occurs somewhere under `include/`,
//      `src/`, or an `include/` directory of the pinned submodule
//      (`third_party/kin-engines/*/include/`). "Occurs" rather than "is
//      declared exactly once as a prototype": the question this row asks is
//      *does the name still exist in the tree*, because that is the half a doc
//      can be wrong about. A name ending in `_` is a family (`lk_wasm_text_`),
//      not a name, and is skipped.
//
// WHAT IS DELIBERATELY NOT CHECKED, so that nobody "fixes" it later: LINE
// NUMBERS. `src/pack.c:412`, `tests/test_frame_golden.c:746-757`, `§5` — the
// doc is ALLOWED and ENCOURAGED to quote them (§8 moved them here on purpose),
// and every one of them rots on the next edit above it. Checking them would
// redden a gate on an unrelated insertion, which is how a gate gets switched
// off. The durable half of `foo.c:123` is `foo.c`, and that half is checked.
// A future lane that wants line checking wants a different design (generated
// anchors), not a stricter line in this file.
//
// THE FINDING IS THE DELIVERABLE, NOT THE FIX. This row lands RED on the tree
// it was written on: docs/CATALOG.md specifies an entire catalogue API that no
// translation unit declares, docs/SCREEN.md still hangs its provenance on the
// retired C page layer's `src/screens/*/page.c`, and `scripts/gate.sh`'s own
// header names a `tests/test_frame_golden.c` that is not in `tests/`. That debt
// predates this file and docs/ is not this row's to rewrite, so it is STATED
// rather than fixed — one allowlist entry per broken reference, each with a
// REASON. Rewriting the docs is a separate, owner-level decision; a gate that
// landed red and stayed red would simply be turned off, and then new rot would
// arrive unwatched.
//
// THE MECHANISM, copied from tests/leafos-comment-budget.test.mjs and
// tests/style-allowlist.json, because two allowlist shapes in one tree is
// enough:
//
//   1. MEASURES every `docs/**/*.md` AND the root `README.md`, and PRINTS each
//      doc's ref count, always. Root prose is where consumer-facing pin shapes
//      and build commands live; a scan of docs/ alone leaves that drift invisible.
//   2. FAILS, by doc + kind + name, on a reference that is not in the allowlist.
//      The key includes the DOC on purpose: a name retired on purpose in
//      docs/SCREEN.md is still a break if a different doc starts claiming it.
//   3. REPORTS an allowlist entry that no longer matches a break as STALE —
//      the doc dropped the name, or the tree grew it back — and does NOT fail.
//      Paying this debt is the success case; a gate that punishes improvement
//      gets switched off. A stale entry is deleted, not defended.
//   4. PROVES ITSELF: a synthetic doc naming a missing path and a missing
//      identifier must be reported as two breaks, and the same doc with one
//      entry must report one. A checker nobody has seen fail is documentation.
//
// The allowlist is `tests/doc-refs-allowlist.json`, and it can be pointed
// elsewhere with LEAFOS_DOC_REFS_ALLOWLIST — which is how the stale and the
// new-break paths are demonstrated against the real tree without editing it:
//
//   node --test tests/leafos-doc-refs.test.mjs
//   LEAFOS_DOC_REFS_ALLOWLIST=/tmp/synthetic.json node --test tests/leafos-doc-refs.test.mjs
//
// Toolchain-free: node stdlib only (node:test, assert, fs, path, url), so this
// row runs wherever `npm test` runs. It needs the pinned submodule checked out
// (`git submodule update --init --recursive`); a missing submodule is a FAILURE
// that names the command, never a quiet pass, for the same reason
// tests/leafos-op-surface.test.mjs takes that line — `KESTREL_*` and `WEAVER_*`
// are declared there and nowhere else.
import assert from 'node:assert/strict';
import test from 'node:test';
import { existsSync, readdirSync, readFileSync, statSync } from 'node:fs';
import { join } from 'node:path';
import { root } from './harness.mjs';


const DOCS_DIR = 'docs';
const ROOT_DOC = 'README.md';
const SOURCE_DIRS = ['include', 'src'];
const SUBMODULE = 'third_party/kin-engines';

// A path-shaped token: `word/…/word.ext`. `*`, `$`, `<`, `>` and `{` are not in
// the character class, so a glob or a placeholder cannot match by construction.
const PATH_RE = /[A-Za-z0-9_.-]+\/[A-Za-z0-9_.\-\/]*\.[A-Za-z0-9]+/g;

// This repo's namespace. The trailing class is `+`, so a bare prefix (`lk_`)
// matches nothing; a family (`lk_wasm_text_`) matches and is skipped below.
const IDENT_RE = /\b(?:lk_|LK_|KESTREL_|WEAVER_)[A-Za-z0-9_]+/g;

// Floors, so a broken walk cannot read as a clean tree: the day this landed the
// tree had 15 docs, 774 references (223 paths, 551 names) and 1,107 declared
// names, of which 148 references were already broken and are allowlisted.
const MIN_DOCS = 10;
const MIN_DECLARED = 500;
const MIN_PATH_REFS = 20;
const MIN_IDENT_REFS = 50;

const allowlistPath =
	process.env.LEAFOS_DOC_REFS_ALLOWLIST ?? join(root, 'tests', 'doc-refs-allowlist.json');

const posix = (dir, name) => (dir === '.' ? name : `${dir}/${name}`);

// Every file under `dir`, as repo-relative posix paths, sorted so a run's output
// is comparable to the last one's.
function walk(dir, out = []) {
	for (const entry of readdirSync(join(root, dir), { withFileTypes: true })) {
		const path = posix(dir, entry.name);
		if (entry.isDirectory()) {
			if (entry.name === '.git' || entry.name === 'node_modules' || entry.name === 'build') continue;
			walk(path, out);
		} else {
			out.push(path);
		}
	}
	return dir === DOCS_DIR ? out.sort() : out;
}

// Every directory named `include` inside the pinned engines: `weaver/include`,
// the flat `gyrfalcon/include`, and so on. The engines now live in five family
// submodules; `third_party/kin-engines/<engine>` is a tracked symlink into one
// of them, so follow the link (Dirent.isDirectory() is false for a symlink) to
// keep the declaration set complete.
function submoduleIncludeDirs(dir = SUBMODULE, out = []) {
	for (const entry of readdirSync(join(root, dir), { withFileTypes: true })) {
		if (entry.name === '.git' || entry.name === 'node_modules' || entry.name === 'build') continue;
		const path = posix(dir, entry.name);
		let isDir = entry.isDirectory();
		if (entry.isSymbolicLink()) {
			try { isDir = statSync(join(root, path)).isDirectory(); } catch { isDir = false; }
		}
		if (!isDir) continue;
		if (entry.name === 'include') out.push(path);
		else submoduleIncludeDirs(path, out);
	}
	return out.sort();
}

function docFiles() {
	return [...walk(DOCS_DIR).filter((file) => file.endsWith('.md')), ROOT_DOC].sort();
}

function read(path) {
	return readFileSync(join(root, path), 'utf8');
}

// The names the tree actually carries. Throws — never returns an empty set —
// when the pinned submodule is not checked out, because an empty declaration set
// would report every `KESTREL_*` in docs/ as a break and read like rot.
export function declaredNames() {
	let includeDirs;
	try {
		includeDirs = submoduleIncludeDirs();
	} catch {
		assert.fail(
			`the pinned submodule is not checked out (${SUBMODULE} is missing or empty):\n` +
				`  git submodule update --init --recursive\n` +
				`Without it every KESTREL_*/WEAVER_* a doc names reads as a break, which would be a\n` +
				`lie about the docs. This row has no skip path: the submodule is not optional.`,
		);
	}
	assert.ok(
		includeDirs.length > 0,
		`no include/ directory found under ${SUBMODULE} — the walk is broken, not the pin empty`,
	);

	const files = [...SOURCE_DIRS.flatMap((dir) => walk(dir)), ...includeDirs.flatMap((dir) => walk(dir))];
	const names = new Set();
	for (const file of files) {
		for (const match of read(file).matchAll(IDENT_RE)) names.add(match[0]);
	}
	assert.ok(
		names.size >= MIN_DECLARED,
		`collected only ${names.size} names from ${files.length} files (floor ${MIN_DECLARED}) — ` +
			`the declaration scan is broken, so every identifier verdict below would be noise`,
	);
	return names;
}

// The path-shaped tokens a line claims, before any disk question is asked. Pure.
function pathTokensIn(line) {
	const tokens = [];
	for (const match of line.matchAll(PATH_RE)) {
		// A URL's tail, a `~/` home path and a fragment cut out of a longer path
		// are not repo paths. `*`, `<`, `>` and `{` cannot reach here (PATH_RE).
		const before = line.slice(Math.max(0, match.index - 10), match.index);
		if (before.includes('://') || before.endsWith('~') || before.endsWith('/')) continue;
		if (match.index > 0 && /[A-Za-z0-9_.-]/.test(line[match.index - 1])) continue;
		// Trailing prose punctuation belongs to the sentence, not the path.
		const token = match[0].replace(/[.,;:)\]]+$/, '');
		if (!token.includes('/')) continue;
		tokens.push(token);
	}
	return tokens;
}

function identTokensIn(line) {
	const names = [];
	for (const match of line.matchAll(IDENT_RE)) {
		// A trailing underscore is an elided family (`lk_wasm_text_`, `LK_RADIAL_BAND_`),
		// which is prose about a prefix, not a claim about a name.
		if (match[0].endsWith('_')) continue;
		names.push(match[0]);
	}
	return names;
}

// Is this token a repo path at all? Only when it is anchored at the root of THIS
// tree, which is what makes the check precise instead of a wall of other
// projects' filenames.
function isRepoPath(token, top) {
	const first = token.split('/')[0];
	return top.has(first) || first === '.' || first === '..';
}

// Pure: docs in, findings out. No fs, no console — so the assertions below (and
// the synthetic case that proves the mechanism) ask questions of a function
// rather than of a run.
//
// `exists(name, fromDoc)` answers whether the tree holds a repo path, resolved
// from the root or relative to the doc that named it (`./KIN_SPEC.md`);
// `top` is the set of entries at the repo root; `declared` is the name set.
export function analyse({ docs, exists, declared, top, entries }) {
	const refs = [];
	const seen = new Set();
	for (const { file, text } of docs) {
		for (const line of text.split('\n')) {
			const found = [
				...pathTokensIn(line)
					.filter((token) => isRepoPath(token, top))
					.map((name) => ({ kind: 'path', name })),
				...identTokensIn(line).map((name) => ({ kind: 'identifier', name })),
			];
			for (const { kind, name } of found) {
				const key = `${file}|${kind}|${name}`;
				if (seen.has(key)) continue;
				seen.add(key);
				refs.push({ file, kind, name });
			}
		}
	}

	const listed = new Set(entries.map((entry) => `${entry.file}|${entry.kind}|${entry.name}`));
	const broken = [];
	const allowlisted = [];
	for (const ref of refs) {
		const key = `${ref.file}|${ref.kind}|${ref.name}`;
		const survives =
			ref.kind === 'path' ? exists(ref.name, ref.file) : declared.has(ref.name);
		if (survives) continue;
		(listed.has(key) ? allowlisted : broken).push(ref);
	}

	const current = new Set(broken.concat(allowlisted).map((ref) => `${ref.file}|${ref.kind}|${ref.name}`));
	const stale = entries.filter((entry) => !current.has(`${entry.file}|${entry.kind}|${entry.name}`));

	const counts = {
		docs: docs.length,
		refs: refs.length,
		paths: refs.filter((ref) => ref.kind === 'path').length,
		identifiers: refs.filter((ref) => ref.kind === 'identifier').length,
		broken: broken.length,
		allowlisted: allowlisted.length,
		stale: stale.length,
	};
	return { refs, broken, allowlisted, stale, counts };
}

function readAllowlist(path) {
	let parsed;
	try {
		parsed = JSON.parse(readFileSync(path, 'utf8'));
	} catch (error) {
		assert.fail(`${path.replace(root, '')} is not JSON: ${error.message}`);
	}
	assert.ok(Array.isArray(parsed.entries), `${path.replace(root, '')} must carry an entries array`);
	return parsed;
}

const here = (file, name) => (name.startsWith('./') || name.startsWith('../') ? join(file, '..', name) : name);

test('doc refs: every path and every lk_/LK_/KESTREL_/WEAVER_ name a doc claims still exists', () => {
	const files = docFiles();
	assert.ok(
		files.length >= MIN_DOCS,
		`found ${files.length} doc(s) under ${DOCS_DIR}/ plus ${ROOT_DOC} (floor ${MIN_DOCS}) — the walk is broken, not the tree clean`,
	);

	const allowlist = readAllowlist(allowlistPath);

	// The mechanism is only a mechanism if its entries stay legible: a duplicate
	// or a reason-less entry is a place where a break can hide.
	const seen = new Set();
	for (const entry of allowlist.entries) {
		const key = `${entry.file}|${entry.kind}|${entry.name}`;
		assert.ok(typeof entry.file === 'string' && entry.file.endsWith('.md'), `allowlist entry without a doc: ${JSON.stringify(entry)}`);
		assert.ok(typeof entry.name === 'string' && entry.name.length > 0, `allowlist entry without a name: ${JSON.stringify(entry)}`);
		assert.ok(
			entry.kind === 'path' || entry.kind === 'identifier',
			`allowlist entry ${key} has kind ${JSON.stringify(entry.kind)}; this check judges 'path' and 'identifier' only`,
		);
		assert.ok(!seen.has(key), `duplicate allowlist entry: ${key}`);
		seen.add(key);
		assert.ok(
			typeof entry.reason === 'string' && entry.reason.trim().length >= 20,
			`allowlist entry ${key} needs a reason a reviewer can weigh, not a placeholder`,
		);
	}

	const top = new Set(readdirSync(root));
	const result = analyse({
		docs: files.map((file) => ({ file, text: read(file) })),
		exists: (path, from) => existsSync(join(root, path)) || (from !== undefined && existsSync(join(root, here(from, path)))),
		declared: declaredNames(),
		top,
		entries: allowlist.entries,
	});
	assert.ok(
		result.counts.paths >= MIN_PATH_REFS,
		`found only ${result.counts.paths} path reference(s) (floor ${MIN_PATH_REFS}) — the path scan is broken`,
	);
	assert.ok(
		result.counts.identifiers >= MIN_IDENT_REFS,
		`found only ${result.counts.identifiers} identifier reference(s) (floor ${MIN_IDENT_REFS}) — the identifier scan is broken`,
	);

	// 1. PRINT, ALWAYS. One line per doc, then the tree: a number that is only
	// visible when it turns red is a surprise, not a measurement.
	const listed = new Set(allowlist.entries.map((entry) => `${entry.file}|${entry.kind}|${entry.name}`));
	for (const file of files) {
		const own = result.refs.filter((ref) => ref.file === file);
		const newBreaks = result.broken.filter((ref) => ref.file === file).length;
		const allowed = own.filter((ref) => listed.has(`${ref.file}|${ref.kind}|${ref.name}`)).length;
		console.log(
			`${String(own.length).padStart(4)} refs  ${String(allowed).padStart(3)} allowlisted  ` +
				`${String(newBreaks).padStart(3)} new  ${file}`,
		);
	}
	console.log(
		`TREE  ${result.counts.docs} docs, ${result.counts.paths} path ref(s) + ${result.counts.identifiers} ` +
			`identifier ref(s) = ${result.counts.refs}, ${result.counts.allowlisted} allowlisted, ` +
			`${result.counts.broken} NEW, ${result.counts.stale} stale entr(ies)`,
	);

	// 3. STALE IS A NOTE. The doc dropped the name, or the tree grew it back:
	// either way the debt is paid and the entry should be deleted, and a gate
	// that went red on improvement would be a gate that punishes its own purpose.
	for (const entry of result.stale) {
		console.log(
			`STALE  ${entry.file} ${entry.kind} ${entry.name} — no longer a break (the doc stopped ` +
				`naming it, or the tree declares it again); delete the entry`,
		);
	}

	// 2. THE FAILURE: a reference that is broken and unlisted. This is the only
	// red, and it names the doc, the kind and the name.
	if (result.broken.length > 0) {
		assert.fail(
			`${result.broken.length} doc reference(s) point at something that is not in the tree ` +
				`and are not in tests/doc-refs-allowlist.json:\n` +
				result.broken
					.map((ref) =>
						ref.kind === 'path'
							? `  ${ref.file} — path ${ref.name} does not exist`
							: `  ${ref.file} — identifier ${ref.name} is not declared under include/, src/ or the pin`,
					)
					.join('\n') +
				`\n\nEither the doc is describing something that moved or was deleted (fix the doc — that is\n` +
				`the durable half of AGENTS.md §8), or the refactor removed a thing the docs still\n` +
				`promise (fix the tree, or say in the doc that it is retired). If the doc is right and\n` +
				`the name is deliberately historical, add an entry with a REASON. Both are legitimate\n` +
				`ways to be green; an unlisted broken reference is not. Line numbers are NOT part of\n` +
				`this check and must not be added to it: they rot by design (see this file's header).`,
		);
	}

	// 4. THE MECHANISM, proven inside this row rather than only by a second run
	// with a hand-edited allowlist: a synthetic doc exercises both kinds (a path
	// and a name, each missing), the allowlisted case, and the stale case.
	const synthetic = analyse({
		docs: [
			{
				file: 'docs/TOY.md',
				text: 'see `src/toy.c`, `lk_toy_missing()`, and the line `src/pack.c:412`\n',
			},
		],
		exists: (path) => path === 'src/pack.c',
		declared: new Set(['lk_pack_mount']),
		top: new Set(['docs', 'src', 'include']),
		entries: [],
	});
	assert.deepEqual(
		synthetic.broken.map((ref) => `${ref.kind} ${ref.name}`).sort(),
		['identifier lk_toy_missing', 'path src/toy.c'],
		'a missing path and a missing identifier are both breaks, and a line number is neither',
	);
	assert.equal(
		synthetic.counts.paths,
		2,
		'`src/pack.c:412` is judged as the durable half, `src/pack.c` — which exists — so the line number neither breaks it nor is reported',
	);

	const syntheticAllowed = analyse({
		docs: [{ file: 'docs/TOY.md', text: 'see `src/toy.c` and `lk_toy_missing()`\n' }],
		exists: () => false,
		declared: new Set(),
		top: new Set(['docs', 'src']),
		entries: [
			{ file: 'docs/TOY.md', kind: 'path', name: 'src/toy.c', reason: 'synthetic: an allowlisted break is never a red' },
		],
	});
	assert.deepEqual(
		syntheticAllowed.broken.map((ref) => ref.name),
		['lk_toy_missing'],
		'an allowlisted break is a note, not a failure — and it does not shield its neighbours',
	);
	assert.equal(syntheticAllowed.allowlisted.length, 1, 'the allowlisted break is counted as allowlisted');

	const syntheticStale = analyse({
		docs: [{ file: 'docs/TOY.md', text: 'see `src/pack.c`\n' }],
		exists: (path) => path === 'src/pack.c',
		declared: new Set(),
		top: new Set(['docs', 'src']),
		entries: [
			{ file: 'docs/TOY.md', kind: 'path', name: 'src/pack.c', reason: 'synthetic: the file came back, so the entry is stale' },
			{ file: 'docs/OTHER.md', kind: 'identifier', name: 'lk_gone', reason: 'synthetic: the doc dropped the name, so the entry is stale' },
		],
	});
	assert.equal(syntheticStale.broken.length, 0, 'a path that exists is not a break');
	assert.equal(syntheticStale.stale.length, 2, 'an entry whose break is gone is reported stale');
});
