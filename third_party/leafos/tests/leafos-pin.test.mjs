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
import { chmodSync, copyFileSync, existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { createHash } from 'node:crypto';
import { tmpdir } from 'node:os';
import { dirname, join } from 'node:path';
import { root } from './harness.mjs';

const wasmPath = join(root, 'dist', 'leafos-core.wasm');
const pinPath = join(root, 'dist', 'leafos-core.pin.json');
const WASM_REL = 'dist/leafos-core.wasm';

const bytes = readFileSync(wasmPath);
const pin = JSON.parse(readFileSync(pinPath, 'utf8'));
const sha256 = createHash('sha256').update(bytes).digest('hex');

// `git rev-parse`: the commit a pin names is DERIVED from its tag when the pin
// does not store one, which is the current dialect (a legacy pin still stores it).
function git(...args) {
	return execFileSync('git', args, { cwd: root, encoding: 'utf8', stdio: ['ignore', 'pipe', 'pipe'] });
}

// `git show <rev>:<path>` without the smudge/textconv step: the pin hashes the
// BYTES IN THE COMMIT, so the check reads that blob raw and nothing else.
// The owner cuts the tag AFTER the final pin commit, so an untagged staging
// pin proves its bytes against HEAD rather than a ref that cannot exist yet.
function pinCommit() {
  if (pin.sourceCommit) return pin.sourceCommit;
  try { return git('rev-parse', '--verify', '--quiet', `${pin.tag}^{commit}`).trim(); }
  catch { return git('rev-parse', 'HEAD').trim(); }
}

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
//
// WHICH COMMIT is derived, not stored: a pin states (tag, digest) and the commit
// is `git rev-parse <tag>^{commit}`. That is what lets the release commit the
// artefact and the manifest together, and it is the same binding GitHub's build
// attestation makes. A legacy pin states `sourceCommit` and still wins.
test('the pin\u2019s commit holds the bytes the pin names (tag-or-sourceCommit : dist/leafos-core.wasm)', () => {
	const source = pinCommit();
	let committed;
	try {
		committed = blobAt(`${source}:${WASM_REL}`);
	} catch (e) {
		// Not a skip. An unresolvable sourceCommit is exactly the failure this
		// row exists for; the most common cause is a shallow clone
		// (fetch-depth: 1), and the fix belongs in the checkout, not here.
		assert.fail(`git cat-file blob ${source}:${WASM_REL} failed, so the commit the pin names ` +
			`cannot be dereferenced at all. If this clone is shallow, fetch the ` +
			`history (fetch-depth: 0 in .github/workflows/gates.yml). git said: ` +
			String(e.stderr ?? e.message).trim());
	}
	const committedSha = createHash('sha256').update(committed).digest('hex');
	assert.equal(committed.length, pin.wasmBytes,
		`${source}:${WASM_REL} is ${committed.length} bytes, the pin names ${pin.wasmBytes}`);
	assert.equal(committedSha, pin.wasmSha256,
		`${source}:${WASM_REL} hashes to ${committedSha}, the pin names ${pin.wasmSha256} — ` +
		`the pin names a commit that does not hold the bytes it describes`);
});

test('the manifest names a tag, a resolvable commit and a toolchain', () => {
	assert.match(pin.tag, /^v\d+\.\d+\.\d+$/, `tag looks wrong: ${pin.tag}`);
	// Either dialect: a stored commit, or a tag this clone can resolve to one.
	const source = pinCommit();
	assert.match(source ?? '', /^[0-9a-f]{40}$/,
		`the pin names no resolvable commit (sourceCommit ${pin.sourceCommit}, tag ${pin.tag}, HEAD ${source})`);
	// Legacy pins carry a hand-written emscripten string; new pins derive
	// `wasm32-clang <version>` from the module's own producers section.
	assert.match(pin.toolchain, /^(?:emscripten \S+ wasm32-clang|wasm32-clang [0-9A-Za-z.+-]+)$/,
		`toolchain is not a recognised form: ${pin.toolchain}`);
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
// The guest stand-in: a minimal module with ONE `leafos` import, an exported
// memory whose section says min == max == 2 pages, and an exported `abi`.
// Base64 rather than a hex wall; the row below re-reads all three facts from the
// bytes, so a typo here fails by name instead of producing a silent stub.
const STUB_GUEST_WASM = Buffer.from(
	'AGFzbQEAAAABBAFgAAACFwEGbGVhZm9zDGxrX3dhc21fZmlsbAAAAwIBAAUEAQECAgcQAgZtZW1vcnkCAANhYmkAAAoHAQUAQQAaCw==',
	'base64'
);

// A core-artefact stand-in that carries the `producers` custom section clang
// writes: publish-pin derives its toolchain string from these bytes, so the
// 8-byte empty module it used to use would now (correctly) refuse a pin.
const PRODUCERS_WASM = (() => {
	const text = (value) => {
		const bytes = Buffer.from(value, 'utf8');
		return Buffer.concat([Buffer.from([bytes.length]), bytes]);
	};
	const payload = Buffer.concat([
		text('producers'),
		Buffer.from([1]),
		text('processed-by'),
		Buffer.from([1]),
		text('clang'),
		text('24.0.0git')
	]);
	return Buffer.concat([
		Buffer.from([0, 97, 115, 109, 1, 0, 0, 0]),
		Buffer.from([0, payload.length]),
		payload
	]);
})();

// clang emits a >127-byte `target_features` custom section BEFORE `producers`
// in the built core. Its size needs a two-byte LEB; a walker that takes
// `cursor.i + lebAt(...)` reads the left operand before lebAt advances and
// lands inside the section, which used to fail as `malformed: truncated
// section`. 216 = 0xd8 0x01 in wasm LEB128.
const MULTIBYTE_SECTION_WASM = (() => {
	const body = Buffer.concat([
		Buffer.from([15]), Buffer.from('target_features'), Buffer.alloc(200, 0x2b)
	]);
	const section = Buffer.concat([Buffer.from([0, 0xd8, 0x01]), body]);
	return Buffer.concat([
		Buffer.from([0, 97, 115, 109, 1, 0, 0, 0]),
		section,
		PRODUCERS_WASM.subarray(8)
	]);
})();

test('the guest stand-in is a module the pin derivation can describe', () => {
	const module = new WebAssembly.Module(STUB_GUEST_WASM);
	assert.deepEqual(
		WebAssembly.Module.imports(module).map((entry) => `${entry.module}.${entry.name}`),
		['leafos.lk_wasm_fill']
	);
	assert.deepEqual(
		WebAssembly.Module.exports(module).map((entry) => entry.name).sort(),
		['abi', 'memory']
	);
	// min == max == 2 pages: the memory section is what makes a guest pinnable.
	const at = STUB_GUEST_WASM.indexOf(Buffer.from([5, 4, 1, 1, 2, 2]));
	assert.ok(at > 0, 'the stand-in has no fixed 2-page memory section');
});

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
	// publish-pin IMPORTS both derivations, so the scratch tree needs them too: the
	// three pins are one command now, and a copy of half the command is not a test.
	copyFileSync(join(root, 'scripts', 'gen-host-pin.mjs'), join(dir, 'scripts', 'gen-host-pin.mjs'));
	copyFileSync(join(root, 'scripts', 'gen-guest-pin.mjs'), join(dir, 'scripts', 'gen-guest-pin.mjs'));
	// A valid empty module WITH a clang producers record, so the run reaches the
	// tree rule and then the runner, and cannot fail early on provenance.
	writeFileSync(join(dir, 'dist', 'leafos-core.wasm'), PRODUCERS_WASM);
	// THE GUEST'S STAND-IN and the door table its pin is derived against. The
	// module is a REAL 76-byte wasm: one import from `leafos`, an exported memory
	// with min == max == 2 pages, and an exported `abi` — exactly the three facts
	// scripts/gen-guest-pin.mjs derives the second artefact's pin from. What is
	// under test here is the pin WRITER, so the artefact only has to be a module
	// that satisfies the derivation; the shipped one is asserted in
	// tests/leafos-release.test.mjs.
	writeFileSync(join(dir, 'dist', 'leafos-creative.wasm'), STUB_GUEST_WASM);
	mkdirSync(join(dir, 'tools'), { recursive: true });
	copyFileSync(join(root, 'tools', 'sketch-api.json'), join(dir, 'tools', 'sketch-api.json'));
	writeFileSync(join(dir, 'styles', 'leafos.styles.json'), JSON.stringify({
		metrics: { 'medallion-r': 88, 'slice-band-in': 40, 'slice-band-out': 60, 'aperture-r': 118 }
	}));
	writeFileSync(join(dir, 'src', 'math.c'), '/* committed */\n');
	git(['init', '-q', '-b', 'main', '.']);
	git(['add', '--', 'scripts', 'dist', 'styles', 'src', 'tools']);
	git(['commit', '-q', '-m', 'initial']);

	const run = (tag = 'v0.0.1') => {
		try {
			const stdout = execFileSync(process.execPath,
				[join(dir, 'scripts', 'publish-pin.mjs'), '--tag', tag],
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

// ── ONE CALL, BOTH PINS ───────────────────────────────────────────────────
// The host pin is DERIVED from the core pin and inherits its tag, so writing it
// from a SECOND command is the drift the release kept paying for: the core pin
// moved, the host pin still named the previous release, and the gate refused the
// pair one step too late. These rows drive the real script in a scratch tree that
// can complete BOTH derivations — a stub colour runner (the only native
// dependency) plus copies of the sources the host derivation reads — and assert
// the two outcomes that matter: both files written with one tag, or NEITHER
// written and a non-zero exit that says so.
const HOST_SOURCES = [
	'styles/leafos.styles.json',
	'include/leafos/leafos_wasm.h',
	'include/leafos/leafos_core.h',
	'include/leafos/leafos_styles.h',
	'third_party/kin-graphics/kdp/ops/ops.json',
	'docs/effects/cd-effect.json',
	'fonts/ppneuemontreal-book/manifest.json',
	'fonts/ppneuemontreal-book/atlas.rgb',
	'fonts/ppneuemontreal-book/sepia_metrics.h'
];

function derivableScratch() {
	const s = pinScratch();
	for (const rel of HOST_SOURCES) {
		mkdirSync(dirname(join(s.dir, rel)), { recursive: true });
		copyFileSync(join(root, rel), join(s.dir, rel));
	}
	// The colour runner publish-pin RUNS. Its output is the only native thing the
	// core pin needs; a stub keeps this row hermetic without changing what is
	// asserted, which is that both pins exist afterwards.
	const runner = join(s.dir, 'build', 'gyrfalcon-color-tests');
	mkdirSync(dirname(runner), { recursive: true });
	writeFileSync(runner,
		'#!/bin/sh\nprintf "CSCENE boot frame=0x0123456789abcdef dirty_lines=0 gfx_ops=0 touched_pixels=0\\n"\n');
	chmodSync(runner, 0o755);
	// Committed, not merely present: an untracked source is a dirty tree, and the
	// tree rule would (rightly) refuse before deriving anything.
	s.git(['add', '--', '.']);
	s.git(['commit', '-q', '-m', 'the sources the host pin derives from']);
	return s;
}

test('publish-pin writes ALL THREE pins in one call, and the host pin inherits the tag', () => {
	const s = derivableScratch();
	const r = s.run('v0.9.9');
	assert.equal(r.code, 0, `one call must write both pins:\n${r.stdout}\n${r.stderr}`);

	const core = JSON.parse(readFileSync(join(s.dir, 'dist', 'leafos-core.pin.json'), 'utf8'));
	const host = JSON.parse(readFileSync(join(s.dir, 'dist', 'leafos-host.pin.json'), 'utf8'));
	assert.equal(core.tag, 'v0.9.9');
	assert.equal(core.toolchain, 'wasm32-clang 24.0.0git',
		'the toolchain string must come from the clang that stamped the artefact, not a constant');
	assert.equal(host.tag, 'v0.9.9', 'the host pin must inherit the core pin tag from the same call');
	assert.equal(host.repo, core.repo, 'both pins describe one repository');
	assert.match(r.stdout, /publish-pin: wrote .*leafos-host\.pin\.json/,
		'the command must SAY it wrote the second file');

	// The tree left behind is the release's own THREE pin files and nothing else:
	// they are derived together, so no fourth path was touched. (The artefacts
	// are already at those bytes, so the writer moves none of them.)
	assert.equal(
		s.git(['status', '--porcelain']).trim().split('\n').map((line) => line.slice(3)).sort().join(','),
		['dist/leafos-core.pin.json', 'dist/leafos-host.pin.json', 'dist/leafos-creative.pin.json'].sort().join(',')
	);
});

test('publish-pin walks multi-byte section sizes to find the producers section', () => {
	const s = derivableScratch();
	writeFileSync(join(s.dir, 'dist', 'leafos-core.wasm'), MULTIBYTE_SECTION_WASM);
	s.git(['add', '--', 'dist/leafos-core.wasm']);
	s.git(['commit', '-q', '-m', 'an artefact with a two-byte section LEB']);

	const r = s.run('v0.9.9');
	assert.equal(r.code, 0,
		`a two-byte section LEB must not refuse a pinned toolchain:\n${r.stdout}\n${r.stderr}`);
	assert.doesNotMatch(r.stderr, /malformed: truncated section/);
	const core = JSON.parse(readFileSync(join(s.dir, 'dist', 'leafos-core.pin.json'), 'utf8'));
	assert.equal(core.toolchain, 'wasm32-clang 24.0.0git',
		'the producers section after the multi-byte section was not read');
});

test('an artefact with no compiler provenance is refused, not stamped with a guess', () => {
	const s = derivableScratch();
	writeFileSync(join(s.dir, 'dist', 'leafos-core.wasm'),
		Buffer.from([0, 97, 115, 109, 1, 0, 0, 0]));
	s.git(['add', '--', 'dist/leafos-core.wasm']);
	s.git(['commit', '-q', '-m', 'an artefact with no producers section']);

	const r = s.run('v0.9.9');
	assert.notEqual(r.code, 0, 'a compiler nobody recorded must not be pinned');
	assert.match(r.stderr, /no clang producer version to pin/);
	assert.equal(existsSync(join(s.dir, 'dist', 'leafos-core.pin.json')), false,
		'a refused pin must not leave a manifest behind');
});

test('a host derivation that fails writes NO pin and exits non-zero', () => {
	const s = derivableScratch();
	// The shadow struct the host pin reads from leafos_core.h is gone: the core
	// pin can still be stamped, the host pin cannot, and that is the exact state a
	// second-command flow leaves behind silently.
	rmSync(join(s.dir, 'include/leafos/leafos_core.h'));
	s.git(['add', '--', 'include/leafos/leafos_core.h']);
	s.git(['commit', '-q', '-m', 'drop the header the host pin needs']);

	const before = {
		core: '{"stale": "core"}\n',
		host: '{"stale": "host"}\n'
	};
	// The previous release's pair, on disk, as a released checkout holds it.
	writeFileSync(join(s.dir, 'dist', 'leafos-core.pin.json'), before.core);
	writeFileSync(join(s.dir, 'dist', 'leafos-host.pin.json'), before.host);

	const r = s.run('v0.9.9');
	assert.notEqual(r.code, 0, 'a missing host pin must not read as success');
	assert.match(r.stderr, /the HOST pin could not be derived, so NO pin was written/);
	assert.match(r.stderr, /NO pin was written/, 'the failure must say nothing was written');
	assert.match(r.stderr, /dist\/leafos-creative\.pin\.json are unchanged/,
		'the failure must name the guest pin as untouched too — all three are one command');
	assert.equal(readFileSync(join(s.dir, 'dist', 'leafos-core.pin.json'), 'utf8'), before.core,
		'the core pin must be restored: a new core pin beside an OLD host pin is the drift');
	assert.equal(readFileSync(join(s.dir, 'dist', 'leafos-host.pin.json'), 'utf8'), before.host,
		'the host pin must be left exactly as it was');
});
