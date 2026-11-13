// leafos pin-integrity gate.
//
// The hole this closes: `dist/leafos-core.pin.json` is the whole cross-repo
// contract — the website keeps the artefact and the manifest and checks the
// two against each other, and never builds this repo. Nothing checked that
// they still agreed. The v0.2.0 manifest named sha256 a2d50568… / 30674 bytes
// while `dist/leafos-core.wasm` on disk was a different build; every test that
// loads the module passed (it loads whatever is committed), so the drift was
// invisible here and would have surfaced as a rejected pin on the consumer
// side. A manifest that describes bytes it does not ship is worse than a
// missing manifest: it looks verified.
//
// Needs only node — no C toolchain, no network. Runs in both CI lanes.
//
// ── WHY THE LAST ROW DEREFERENCES INSTEAD OF MATCHING A SHAPE ─────────────
// The rows above prove the manifest and the artefact AGREE. They cannot prove
// the manifest describes a commit, and that is the one claim the consumer acts
// on: it reads `sourceCommit` and re-derives the bytes from it. A pin whose
// sourceCommit is the PARENT of the dist commit (the natural result of running
// `publish-pin` one commit late, which is what the v0.12.22 release had to be
// hand-verified against) type-checks, matches the file on disk, and is still a
// lie — the only thing that exposes it is asking the repository for
// `<sourceCommit>:dist/leafos-core.wasm` and hashing the answer.
//
// That needs the commit's history, so the pin job checks out with
// `fetch-depth: 0` (.github/workflows/gates.yml). There is no skip path: a
// sourceCommit this clone cannot resolve is a FAILURE, because "could not
// check" and "checked" are different states and only one of them is green.
import assert from 'node:assert/strict';
import test from 'node:test';
import { execFileSync } from 'node:child_process';
import { copyFileSync, mkdirSync, mkdtempSync, readFileSync, writeFileSync } from 'node:fs';
import { createHash } from 'node:crypto';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';

const root = fileURLToPath(new URL('..', import.meta.url));
const wasmPath = join(root, 'dist', 'leafos-core.wasm');
const pinPath = join(root, 'dist', 'leafos-core.pin.json');
const WASM_REL = 'dist/leafos-core.wasm';

const bytes = readFileSync(wasmPath);
const pin = JSON.parse(readFileSync(pinPath, 'utf8'));
const sha256 = createHash('sha256').update(bytes).digest('hex');

// `git show <rev>:<path>` without the smudge/textconv step: the pin hashes the
// BYTES IN THE COMMIT, so the check reads that blob raw and nothing else.
function blobAt(spec) {
	return execFileSync('git', ['cat-file', 'blob', spec], {
		cwd: root,
		maxBuffer: 64 * 1024 * 1024,
		stdio: ['ignore', 'pipe', 'pipe']
	});
}

test('the shipped artefact is the artefact the manifest names', () => {
	assert.equal(pin.wasmBytes, bytes.length,
		`pin names ${pin.wasmBytes} bytes, dist/leafos-core.wasm is ${bytes.length}`);
	assert.equal(pin.wasmSha256, sha256,
		`pin names ${pin.wasmSha256}, dist/leafos-core.wasm hashes to ${sha256}`);
});

// The dereference. If this is red, the pin is describing a commit that does not
// hold the bytes it hashes — the consumer would reject it, here it only fails.
test('the pin\u2019s sourceCommit holds the bytes the pin names (git show <sourceCommit>:dist/leafos-core.wasm)', () => {
	let committed;
	try {
		committed = blobAt(`${pin.sourceCommit}:${WASM_REL}`);
	} catch (e) {
		// Not a skip. An unresolvable sourceCommit is exactly the failure this
		// row exists for; the most common cause is a shallow clone
		// (fetch-depth: 1), and the fix belongs in the checkout, not here.
		assert.fail(`git cat-file blob ${pin.sourceCommit}:${WASM_REL} failed, so the pin's ` +
			`sourceCommit cannot be dereferenced at all. If this clone is shallow, fetch the ` +
			`history (fetch-depth: 0 in .github/workflows/gates.yml). git said: ` +
			String(e.stderr ?? e.message).trim());
	}
	const committedSha = createHash('sha256').update(committed).digest('hex');
	assert.equal(committed.length, pin.wasmBytes,
		`${pin.sourceCommit}:${WASM_REL} is ${committed.length} bytes, the pin names ${pin.wasmBytes}`);
	assert.equal(committedSha, pin.wasmSha256,
		`${pin.sourceCommit}:${WASM_REL} hashes to ${committedSha}, the pin names ${pin.wasmSha256} — ` +
		`the pin names a commit that does not hold the bytes it describes`);
});

test('the manifest names a tag, a source commit and a toolchain', () => {
	assert.match(pin.tag, /^v\d+\.\d+\.\d+$/, `tag looks wrong: ${pin.tag}`);
	assert.match(pin.sourceCommit, /^[0-9a-f]{40}$/,
		`sourceCommit is not a full sha: ${pin.sourceCommit}`);
	// The pin's own commit is necessarily one behind the commit it names (a
	// pin cannot name itself), so this asserts a shape, not an equality.
	assert.match(pin.toolchain, /^emscripten \S+ wasm32-clang$/,
		`toolchain is not the pinned form: ${pin.toolchain}`);
});

test('every export the manifest promises exists on the shipped module', () => {
	const actual = WebAssembly.Module.exports(new WebAssembly.Module(bytes))
		.map((e) => e.name)
		.sort();

	assert.deepEqual(pin.exports, actual,
		'pin.exports and the module export list disagree');
	// A parser that found nothing must never read as a pass.
	assert.ok(actual.length >= 20, `only ${actual.length} exports found`);
});

test('the goldens block is a full set of real hashes', () => {
	const names = Object.keys(pin.goldens ?? {});
	assert.ok(names.length >= 5, `only ${names.length} golden scenes named`);
	for (const [name, hash] of Object.entries(pin.goldens)) {
		assert.match(hash, /^0x[0-9a-f]{16}$/, `golden ${name} is not a hash: ${hash}`);
	}
});

test('the host contract still describes the effect the module drives', () => {
	// This block is what the consumer reads instead of hand-copying a bit
	// layout: parameter formats, the preset ids the device answers to, and the
	// LOD table. Changing it deliberately means changing this assertion too.
	const host = pin.host;
	assert.ok(host, 'the pin carries no host contract');
	assert.equal(host.effect, 'cd-effect');
	assert.equal(host.params.length, 8);
	assert.deepEqual(host.presets.map((p) => p.id), [0, 1, 2, 3]);
	for (const p of host.presets) {
		assert.equal(typeof p.step_bam, 'number', `preset ${p.name} has no step_bam`);
	}
	assert.ok(host.lod.length >= 4, 'the LOD table lost a level');
});

// ── THE TREE RULE: THE PIN IS DERIVED FROM A COMMIT, NOT A WORKING TREE ───═
// `sourceCommit` is `git rev-parse HEAD`, so a pin stamped from a dirty tree
// describes bytes no commit contains — the consumer dereferences it, this repo
// does not. The rule has exactly one tolerated entry: the pin file itself,
// because the commit that follows a run is that file alone.
//
// Driven against the REAL script, in a scratch git repository: the artefact
// exists, so the tree rule is the first thing that can refuse. The tolerated
// case cannot be taken all the way to a written pin here (that needs the
// pinned emcc and the native colour runner), so it asserts the run got PAST the
// rule — it stops at the missing runner, which is the next step after the bytes.
function pinScratch() {
	const dir = mkdtempSync(join(tmpdir(), 'leafos-pin-dirty-'));
	const env = {
		...process.env,
		GIT_CONFIG_GLOBAL: '/dev/null',
		GIT_CONFIG_SYSTEM: '/dev/null',
		GIT_CONFIG_NOSYSTEM: '1',
		GIT_AUTHOR_NAME: 'pin selftest',
		GIT_AUTHOR_EMAIL: 'selftest@leafos.invalid',
		GIT_COMMITTER_NAME: 'pin selftest',
		GIT_COMMITTER_EMAIL: 'selftest@leafos.invalid'
	};
	const git = (args) =>
		execFileSync('git', args, { cwd: dir, encoding: 'utf8', env, stdio: ['ignore', 'pipe', 'pipe'] });

	for (const sub of ['scripts', 'dist', 'styles', 'src']) mkdirSync(join(dir, sub), { recursive: true });
	copyFileSync(join(root, 'scripts', 'publish-pin.mjs'), join(dir, 'scripts', 'publish-pin.mjs'));
	// An 8-byte empty module: valid, so the run reaches the tree rule and then
	// the runner, and cannot fail early on a malformed artefact.
	writeFileSync(join(dir, 'dist', 'leafos-core.wasm'), Buffer.from([0, 97, 115, 109, 1, 0, 0, 0]));
	writeFileSync(join(dir, 'styles', 'leafos.styles.json'), JSON.stringify({
		metrics: { 'medallion-r': 88, 'slice-band-in': 40, 'slice-band-out': 60, 'aperture-r': 118 }
	}));
	writeFileSync(join(dir, 'src', 'math.c'), '/* committed */\n');
	git(['init', '-q', '-b', 'main', '.']);
	git(['add', '--', 'scripts', 'dist', 'styles', 'src']);
	git(['commit', '-q', '-m', 'initial']);

	const run = () => {
		try {
			const stdout = execFileSync(process.execPath,
				[join(dir, 'scripts', 'publish-pin.mjs'), '--tag', 'v0.0.1'],
				{ cwd: dir, encoding: 'utf8', env, stdio: ['ignore', 'pipe', 'pipe'] });
			return { code: 0, stdout, stderr: '' };
		} catch (e) {
			return { code: e.status ?? 1, stdout: String(e.stdout ?? ''), stderr: String(e.stderr ?? '') };
		}
	};

	return { dir, git, run };
}

test('publish-pin refuses a dirty tree and names every offending path', () => {
	const s = pinScratch();
	writeFileSync(join(s.dir, 'src', 'math.c'), '/* edited, not committed */\n');
	writeFileSync(join(s.dir, 'src', 'brand-new.c'), '/* untracked */\n');
	writeFileSync(join(s.dir, 'dist', 'leafos-core.pin.json'), '{"stale": true}\n');

	const r = s.run();
	assert.equal(r.code, 1, `a dirty tree must exit 1:\n${r.stdout}\n${r.stderr}`);
	assert.match(r.stderr, /REFUSING to stamp a pin from a tree that is not the commit it names/);
	assert.match(r.stderr, /M src\/math\.c/, 'the refusal must name the modified path');
	assert.match(r.stderr, /\?\? src\/brand-new\.c/, 'the refusal must name the untracked path');
	assert.doesNotMatch(r.stderr, /^\s+[MDARCU?]{1,2} dist\/leafos-core\.pin\.json$/m,
		'the pin file is tolerated and must not be listed as offending');
	// Refused before anything was written: the stale pin is untouched.
	assert.equal(readFileSync(join(s.dir, 'dist', 'leafos-core.pin.json'), 'utf8'), '{"stale": true}\n');
});

test('publish-pin proceeds when the pin is the only dirty file', () => {
	const s = pinScratch();
	writeFileSync(join(s.dir, 'dist', 'leafos-core.pin.json'), '{"stale": true}\n');

	const r = s.run();
	assert.doesNotMatch(r.stderr, /REFUSING/,
		'the pin file is what this command writes; a pin-only tree must not be refused');
	// It stops at the next thing it cannot do in a bare scratch tree (no build/,
	// no emcc): the point is only that the tree rule let it through.
	assert.match(r.stderr, /native colour runner missing under build\//);
});
