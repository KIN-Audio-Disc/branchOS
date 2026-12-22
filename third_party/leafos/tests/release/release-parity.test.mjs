// tests/release/release-parity.test.mjs — the workflow IS the release, and this
// row holds the mechanical spine scripts/release.mjs rehearses.
//
// WHY THIS EXISTS. There are two halves of one release: `.github/workflows/
// release.yml` publishes (CI's clang builds the bytes that ship, so a local build
// cannot stand in for it), and `scripts/release.mjs --dry-run` rehearses that
// spine on a laptop. Two halves of one thing is how this lane kept failing: the
// release pipeline once took six dispatches to publish a single release and five
// of those failed on the same fault — a definition that lives in two places where
// one copy had drifted (the core pin was regenerated, the host pin was not, and
// the tag was burned learning it). A rehearsal that has drifted from the workflow
// it rehearses is worse than no rehearsal: it reports green for a release that
// cannot run.
//
// WHAT IT ASSERT'S ON, AND WHY NOT STEP NAMES. Only the COMMANDS the workflow
// invokes: script paths, git argv, the release command. Step display names are
// documentation and are being renamed by another lane right now — a test that
// goes red when a heading improves is a test somebody deletes, and then the
// script path it was really guarding is unguarded. So the assertions below parse
// every `run:` block and match paths and argv inside them.
//
// It needs node and the workflow file, nothing else. It is not in the
// `tests/*.test.mjs` glob (a release row that reads the workflow has no business
// in the host suite); run it with the release lane:
//   node --test tests/release/release-parity.test.mjs
import assert from 'node:assert/strict';
import test from 'node:test';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';

const root = fileURLToPath(new URL('../..', import.meta.url));
const WORKFLOW_REL = '.github/workflows/release.yml';
const yml = readFileSync(join(root, WORKFLOW_REL), 'utf8');
const rehearsal = readFileSync(join(root, 'scripts', 'release.mjs'), 'utf8');

const ARTIFACT = 'dist/leafos-core.wasm';
const CORE_PIN = 'dist/leafos-core.pin.json';
const HOST_PIN = 'dist/leafos-host.pin.json';

/* The `run:` blocks, as commands.
 *
 * A deliberately small reader: a `run:` is either an inline command or a block
 * scalar (`|`, `|-`, `>`) whose body is the lines indented deeper than the key.
 * That is every shape this workflow uses, and anything it cannot read is a
 * FAILURE rather than a silently empty scan — a parser that finds nothing must
 * never read as a pass (the same rule the pin and golden rows follow). */
function runBlocks(source) {
	const lines = source.split('\n');
	const blocks = [];
	for (let i = 0; i < lines.length; i += 1) {
		const m = /^(\s*)(?:-\s+)?run:\s*(.*)$/.exec(lines[i]);
		if (!m) continue;
		const indent = m[1].length;
		const rest = m[2].trim();
		if (rest && !/^[|>][-+]?$/.test(rest)) {
			blocks.push({ line: i + 1, body: rest });
			continue;
		}
		const body = [];
		let j = i + 1;
		for (; j < lines.length; j += 1) {
			const line = lines[j];
			if (line.trim() === '') {
				body.push('');
				continue;
			}
			if (line.length - line.trimStart().length <= indent) break;
			body.push(line);
		}
		blocks.push({ line: i + 1, body: body.join('\n') });
		i = j - 1;
	}
	return blocks;
}

const blocks = runBlocks(yml);
// Full-line comments are not commands: this workflow's prose names several of
// these scripts ("publish-pin does not READ this tree"), and matching a mention
// would let a deleted command pass on its own obituary.
const commands = blocks
	.map((block) => block.body)
	.join('\n')
	.split('\n')
	.filter((line) => !/^\s*#/.test(line))
	.join('\n');
// One `run:` per line, for assertions that must hold WITHIN one command line
// rather than anywhere in the workflow (an `add` that names a path is not the
// same claim as two lines that each mention one).
const commandLines = commands.split('\n').map((line) => line.trim()).filter(Boolean);

test('the workflow file was parsed into run blocks at all', () => {
	assert.ok(blocks.length >= 8,
		`only ${blocks.length} run: block(s) parsed from ${WORKFLOW_REL} — the reader is broken, not the workflow`);
	assert.ok(commandLines.length >= 10, `only ${commandLines.length} command line(s) parsed`);
});

// ── THE SPINE THE REHEARSAL MIRRORS ───────────────────────────────────────
// Each row below is one step of scripts/release.mjs. If the workflow stops doing
// one of them, the rehearsal rehearses a release nobody runs.

test('the workflow writes the pins with the one command that writes both', () => {
	// scripts/release.mjs runs exactly this, for the same reason: the host pin is
	// derived FROM the core pin and inherits its tag, so a second command is the
	// drift that shipped a host pin naming the previous release.
	const line = commandLines.find((one) => /node scripts\/publish-pin\.mjs\b/.test(one));
	assert.ok(line, `no run: line invokes scripts/publish-pin.mjs — the pins would be hand-written`);
	assert.match(line, /--tag\s+"?\$\{?RELEASE_TAG\}?"?/,
		`publish-pin must be handed the dispatched tag through the env var: ${line}`);
});

test('the workflow commits the artefact AND both pins in one commit', () => {
	const add = commandLines.filter((one) => /^git add\b/.test(one));
	assert.ok(add.length > 0, 'no run: line runs `git add` — nothing would be committed');
	const staged = add.join(' ');
	for (const path of [ARTIFACT, CORE_PIN, HOST_PIN]) {
		assert.ok(staged.includes(path),
			`git add does not stage ${path}; the commit must carry the artefact and BOTH pins ` +
			'(a stale host pin beside a fresh core pin is the drift that burned a tag)');
	}
	assert.ok(commandLines.some((one) => /^git commit\b/.test(one)),
		'no run: line runs `git commit` — the staged triple would never become the tagged tree');
});

test('the workflow creates the annotated tag once and pushes that exact ref', () => {
	const created = commandLines.find((one) => /^git tag -a\b/.test(one));
	assert.ok(created, 'no run: line creates an ANNOTATED tag; a lightweight tag has no message or date to audit');
	assert.match(created, /\$\{?RELEASE_TAG\}?/,
		`the tag it creates is not the dispatched release tag: ${created}`);
	const pushed = commandLines.find((one) => /^git push\b.*refs\/tags\//.test(one));
	assert.ok(pushed, 'the tag is created but no run: line pushes refs/tags/<tag> — it would never be published');
	assert.match(pushed, /\$\{?RELEASE_TAG\}?/, `the pushed ref is not the release tag: ${pushed}`);
	assert.ok(!/force|--tags|--follow-tags\s+-f/.test(pushed),
		`the tag push must never force: ${pushed}`);
});

test('the workflow proves the published tag with scripts/check-release-tag.mjs', () => {
	const line = commandLines.find((one) => /node scripts\/check-release-tag\.mjs\b/.test(one));
	assert.ok(line, 'no run: line runs scripts/check-release-tag.mjs — a published tag would go unproven');
	assert.match(line, /--tag\s+"?\$\{?RELEASE_TAG\}?"?/, `the proof is not asked about this release: ${line}`);
});

test('the workflow publishes the artefact as a release asset with gh release create', () => {
	const create = commandLines.findIndex((one) => /^gh release create\b/.test(one));
	assert.ok(create >= 0, 'no run: line runs `gh release create` — the asset is the distribution step');
	// The asset list is the same three files the rehearsal prints, and it is what
	// a consumer's (tag, sha256) pin resolves to.
	const listing = commandLines.slice(create, create + 4).join(' ');
	assert.ok(listing.includes(ARTIFACT), `gh release create does not publish ${ARTIFACT}: ${listing}`);
	assert.match(listing, /--repo\s+\S+\/\S+/, 'gh release create must name the repository explicitly');
});

test('the workflow runs the same release determinism row the rehearsal runs', () => {
	// The rehearsal executes this file by path before it prints its argv; if the
	// workflow dropped it, the rehearsal would be stricter than the release.
	const line = commandLines.find((one) => /node --test tests\/release\/leafos-wasm\.test\.mjs\b/.test(one));
	assert.ok(line, 'no run: line runs tests/release/leafos-wasm.test.mjs');
	assert.ok(rehearsal.includes('tests/release/leafos-wasm.test.mjs'),
		'scripts/release.mjs no longer runs the row this workflow runs — the rehearsal has drifted');
});

test('the retired C rebuild step is ABSENT from both the workflow and the rehearsal', () => {
	// The C product wasm sources are gone and CMakeLists.txt refuses
	// LEAFOS_CORE_WASM=ON. A rebuild command left in EITHER half would fail
	// against that refusal (or silently rebuild nothing), so neither half may
	// name it — including the now-unused wasm32/clang/emcc setup that only
	// existed to feed it. Prose naming the retired flag is not a command: strip
	// the rehearsal's comment lines exactly as the workflow's are stripped, so
	// a retired obituary cannot be mistaken for a live step (or vice versa).
	const rehearsalCommands = rehearsal.split('\n')
		.filter((line) => !/^\s*(\/\/|\*|\/\*)/.test(line))
		.join('\n');
	assert.doesNotMatch(commands,
		/build-leafos-wasm\.mjs|LEAFOS_CORE_WASM|LEAFOS_WASM_CLANG|wasm32-clang|emsdk/,
		'the release workflow still carries the retired C wasm rebuild step or its clang/emcc setup');
	// The clang/emcc TOOLCHAIN setup was dead weight once that step went: lock
	// the emsdk input OFF as well, so re-enabling it cannot drift in silently.
	assert.match(yml, /emsdk:\s*"false"/,
		'the release lane still installs emsdk for a C build nobody runs');
	assert.doesNotMatch(yml, /emsdk-version:/,
		'the release lane still pins an emsdk compiler for the retired C rebuild');
	assert.doesNotMatch(yml, /name:\s*Locate a wasm32-capable clang/,
		'the release lane still probes for a wasm32 clang');
	assert.doesNotMatch(rehearsalCommands,
		/build-leafos-wasm\.mjs|LEAFOS_CORE_WASM|LEAFOS_WASM_CLANG|wasm32-clang|emsdk/,
		'scripts/release.mjs still rehearses the retired C wasm rebuild step');

	// ABSENCE IS NOT A SHORTER RELEASE: the asc-built guest and the pin step
	// must remain in BOTH halves, or a green row would hide a dropped release.
	assert.ok(commandLines.some((one) => /^node scripts\/build-creative-guest\.mjs\b/.test(one)),
		'the workflow no longer builds the creative guest with asc');
	assert.match(rehearsal, /\['scripts\/build-creative-guest\.mjs'\]/,
		'the rehearsal no longer builds the creative guest with asc');
	assert.ok(commandLines.some((one) => /^node scripts\/publish-pin\.mjs\b/.test(one)),
		'the workflow no longer derives the pins');
	assert.match(rehearsal, /\['scripts\/publish-pin\.mjs'/,
		'the rehearsal no longer derives the pins');
});

// ── THE INJECTION RULE, ON THE COMMANDS THEMSELVES ────────────────────────
// inputs.tag is untrusted (workflow_dispatch). It crosses into a shell only via
// `env: RELEASE_TAG`; a `${{ inputs.tag }}` inside a run: block is executable
// text and is how a tag with a `;` becomes a command. Asserted on the run blocks
// rather than on the file, because the file legitimately uses the expression in
// `env:` and `with:`.
test('the untrusted tag never reaches a run: block as an expression', () => {
	assert.doesNotMatch(commands, /\$\{\{\s*inputs\.(tag|model)\s*\}\}/,
		'an expression in a run: block is shell text: pass the tag through env: and quote it');
});
