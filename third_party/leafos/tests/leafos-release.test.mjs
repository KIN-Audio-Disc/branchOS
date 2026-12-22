// tests/leafos-release.test.mjs — scripts/release.mjs, driven for real in a
// scratch git repository.
//
// The command exists because a release is a sequence of commands whose ORDER is
// the whole correctness argument, and because each of them can be run in a state
// where it "works" and produces a pin nobody can re-derive. So what is worth
// testing is not the happy path's prose — it is that every step REFUSES by name
// and leaves nothing behind.
//
// ── WHAT CHANGED AND WHY THESE TESTS CHANGED WITH IT ──────────────────────
// The old flow took two commits and then MOVED the tag, because the pin carried
// `sourceCommit: rev-parse HEAD` and a manifest cannot name the commit it is
// committed in. New pins state (tag, digest); the commit is derived from the tag
// by scripts/pin-identity.mjs. So a release is now ONE commit that the tag names,
// the tag is never moved, and the tests that proved the two-commit dance (a pin
// "derived one commit late", a tag "moved onto the pin commit") are replaced by
// the invariants that replace it: a new pin must NOT carry the field, and the
// tag's own tree must hold both files.
//
// ── ONE RELEASE CONTRACT, TWO ARTEFACTS ───────────────────────────────────
// The release carries the freestanding CORE and the v4 creative GUEST in ONE
// commit and ONE tag (owner decision: not a second tag), so the release's file
// set is SIX paths, not three: two artefacts, three pins and the history
// fixture whose stamp names the core bytes. Every row below that used to count
// three counts six, and the two refusals that could only exist on a partial set
// are driven here: a commit carrying the core pair and no guest pin, and a
// guest pin that describes bytes the guest artefact does not have. The fixed-memory contract
// (min == max, so the guest cannot be relocated) is asserted on the SHIPPED
// bytes, read from the same memory-section reader scripts/build-creative-guest.mjs
// refuses with and scripts/gen-guest-pin.mjs states.
//
// HERMETIC, ON PURPOSE. Nothing here needs the network, a C toolchain, emcc or
// the colour runner: the scratch repo carries stub copies of the two leafos
// commands the release calls, and a bare repository on disk stands in for the
// kin-graphics remote. Everything the release itself does — the tree rule, the
// commit, the tag, the proofs — is the real code, against real git.
//
// Cost: seconds (git only). Runs under `npm test`.
import assert from 'node:assert/strict';
import test from 'node:test';
import { execFileSync, spawnSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { copyFileSync, mkdirSync, mkdtempSync, readFileSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { pathToFileURL } from 'node:url';
import { root } from './harness.mjs';

const RELEASE = join(root, 'scripts', 'release.mjs');
const PIN_IDENTITY = join(root, 'scripts', 'pin-identity.mjs');
// The guest pin's ONE derivation, imported the way scripts/publish-pin.mjs
// imports it: the way to ask "what does this artefact's pin say" against the
// bytes the build script just produced, with no fixture in between.
const { derive: deriveGuestPin, memoryLimits } =
	await import(pathToFileURL(join(root, 'scripts', 'gen-guest-pin.mjs')).href);
// The SOURCE contract for the shipped guest, not the last release's pin: a
// pending door change legitimately differs from the committed artefact.
const { EXPECTED_SHIPPED_IMPORTS } =
	await import(pathToFileURL(join(root, 'tools', 'sketch-host.mjs')).href);

const WASM_REL = 'dist/leafos-core.wasm';
const PIN_REL = 'dist/leafos-core.pin.json';
const HOST_PIN_REL = 'dist/leafos-host.pin.json';
const GUEST_WASM_REL = 'dist/leafos-creative.wasm';
const GUEST_PIN_REL = 'dist/leafos-creative.pin.json';
const HISTORY_FIXTURE_REL = 'tests/fixtures/history.synthetic.json';
// The release's own file set — the six paths the release commit must carry, and
// the only six the tree rule tolerates. The fixture is stamped by the owner
// command before the release; no gate writes it.
const RELEASE_FILES = [
	WASM_REL,
	PIN_REL,
	HOST_PIN_REL,
	GUEST_WASM_REL,
	GUEST_PIN_REL,
	HISTORY_FIXTURE_REL
].sort();
// The exact six assets both publishing lanes must list, in the order they list them.
const RELEASE_ASSETS = [
	WASM_REL,
	PIN_REL,
	HOST_PIN_REL,
	GUEST_WASM_REL,
	GUEST_PIN_REL,
	HISTORY_FIXTURE_REL
];

// No user config, no signing, no hooks: a scratch repo must behave the same on
// a developer's box (where commit.gpgsign may be on) and in CI.
const GIT_ENV = {
	...process.env,
	GIT_CONFIG_GLOBAL: '/dev/null',
	GIT_CONFIG_SYSTEM: '/dev/null',
	GIT_CONFIG_NOSYSTEM: '1',
	GIT_AUTHOR_NAME: 'release selftest',
	GIT_AUTHOR_EMAIL: 'selftest@leafos.invalid',
	GIT_COMMITTER_NAME: 'release selftest',
	GIT_COMMITTER_EMAIL: 'selftest@leafos.invalid'
};

function git(cwd, args, opts = {}) {
	return execFileSync('git', args, {
		cwd,
		encoding: 'utf8',
		env: GIT_ENV,
		stdio: ['ignore', 'pipe', 'pipe'],
		maxBuffer: 16 * 1024 * 1024,
		...opts
	});
}

function gitOrNull(cwd, args) {
	try {
		return git(cwd, args).trim();
	} catch {
		return null;
	}
}

function write(path, text) {
	mkdirSync(join(path, '..'), { recursive: true });
	writeFileSync(path, text);
}

// The core bytes the stub build produces for a version, and the fixture whose
// determinism stamp names them. The real fixture is written by
// scripts/stamp-history-fixture.mjs --write; the scratch repo carries the one
// fact this lane proves about it: the stamp names the wasm in the same tag.
const coreShaFor = (version) =>
	createHash('sha256').update(`LEAFOS-WASM ${version}\n`).digest('hex');

function fixtureJson(wasmSha) {
	return `${JSON.stringify(
		{
			format: 'leafos-history-fixture-spec',
			synthetic: true,
			determinism: {
				stamp_version: 'leafos-history-fixture-stamp-v1',
				spec_sha256: 'a'.repeat(64),
				generator_sha256: 'b'.repeat(64),
				wasm_sha256: wasmSha,
				pack_sha256: 'c'.repeat(64),
				stamp: 'd'.repeat(64)
			},
			image: { file: 'history.synthetic.bin', bytes: 1, sha256: 'e'.repeat(64) },
			sessions: []
		},
		null,
		'\t'
	)}\n`;
}

// The stub core build script is part of the scratch TREE but is NOT invoked:
// the C rebuild lane is retired and release.mjs never calls it. Its bytes are a
// function of src/version.txt so bumpSource() can stage genuinely new PINNED
// core bytes the way an owner moving a pin would. The GUEST's stub is the same
// shape (and honours `--out`, because the
// rehearsal builds the guest a SECOND time into a scratch directory for its
// determinism row), so a partial set can be driven by simply not writing one.
const STUB_BUILD = `// selftest stub for scripts/build-leafos-wasm.mjs — see tests/leafos-release.test.mjs
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';
const root = fileURLToPath(new URL('..', import.meta.url));
const version = readFileSync(join(root, 'src', 'version.txt'), 'utf8').trim();
mkdirSync(join(root, 'dist'), { recursive: true });
writeFileSync(join(root, 'dist', 'leafos-core.wasm'), 'LEAFOS-WASM ' + version + '\\n');
console.log('stub build: LEAFOS-WASM ' + version);
`;

// The guest stub, shaped like the real one and honouring `--out` (the rehearsal
// builds the guest a SECOND time into a scratch directory for its determinism
// row). `write: false` is the build that produces NOTHING and exits 0 — the
// partial set a release must refuse, because a stage that silently ships one
// artefact of two is how a consumer ends up pinning a guest no tag describes.
function STUB_GUEST({ write = true, bytes = "readFileSync(join(root, 'src', 'version.txt'), 'utf8').trim()" } = {}) {
	return `// selftest stub for scripts/build-creative-guest.mjs — see tests/leafos-release.test.mjs
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';
const root = fileURLToPath(new URL('..', import.meta.url));
const at = process.argv.indexOf('--out');
const outDir = at === -1 ? join(root, 'dist') : process.argv[at + 1];
const version = ${bytes};
mkdirSync(outDir, { recursive: true });
${write ? "writeFileSync(join(outDir, 'leafos-creative.wasm'), 'LEAFOS-GUEST ' + version + '\\n');" : '/* writes nothing on purpose: the partial set */'}
console.log('stub guest build: LEAFOS-GUEST ' + version);
`;
}

// The stub pin writer, shaped like the real one: it states (tag, digest) and
// OMITS sourceCommit. `source` re-adds the field — that is the defect a stale
// script produces, and the release must refuse it by name. It writes ALL THREE
// pins, because the real command does: `host: false` is a writer that leaves the
// host pin behind and `guest: false` one that leaves the guest pin behind, which
// are the two ways this release can carry half of itself.
//
// `guestTamper` hashes bytes the guest artefact does not have, and `guestTag`
// names another release: each is a manifest that LOOKS derived and is not.
function STUB_PIN({ source = null, tag = "arg('--tag')", tamper = false, host = true, guest = true, guestTamper = false, guestTag = null } = {}) {
	return `// selftest stub for scripts/publish-pin.mjs — see tests/leafos-release.test.mjs
import { execFileSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';
const root = fileURLToPath(new URL('..', import.meta.url));
const arg = (n) => { const i = process.argv.indexOf(n); return i === -1 ? undefined : process.argv[i + 1]; };
const git = (args) => execFileSync('git', args, { cwd: root, encoding: 'utf8' }).trim();
const bytes = readFileSync(join(root, 'dist', 'leafos-core.wasm'));
const hashed = ${tamper ? 'Buffer.from(bytes).fill(0x7a, 0, 1)' : 'bytes'};
const manifest = {
	tag: ${tag},
	wasmSha256: createHash('sha256').update(hashed).digest('hex'),
	wasmBytes: hashed.length${source ? `,\n\tsourceCommit: ${source}` : ''}
};
writeFileSync(join(root, 'dist', 'leafos-core.pin.json'), JSON.stringify(manifest, null, '\\t') + '\\n');
console.log('stub pin: ' + manifest.tag + ' ' + manifest.wasmSha256);
${host ? `writeFileSync(join(root, 'dist', 'leafos-host.pin.json'), JSON.stringify({ effect: 'cd-effect', tag: manifest.tag }, null, String.fromCharCode(9)) + String.fromCharCode(10));
console.log('stub host pin: ' + manifest.tag);
` : ''}${guest ? `{
	const guestBytes = readFileSync(join(root, 'dist', 'leafos-creative.wasm'));
	const guestHashed = ${guestTamper ? 'Buffer.from(guestBytes).fill(0x7a, 0, 1)' : 'guestBytes'};
	const guestPin = {
		tag: ${guestTag ?? 'manifest.tag'},
		wasmSha256: createHash('sha256').update(guestHashed).digest('hex'),
		wasmBytes: guestHashed.length,
		abi: 65617,
		imports: ['leafos.lk_wasm_fill']
	};
	writeFileSync(join(root, 'dist', 'leafos-creative.pin.json'), JSON.stringify(guestPin, null, String.fromCharCode(9)) + String.fromCharCode(10));
	console.log('stub guest pin: ' + guestPin.tag);
}
` : ''}`;
}

// A stub determinism row: scripts/release.mjs runs
// `node --test tests/release/leafos-wasm.test.mjs` BY PATH in --dry-run, so a
// scratch repository needs one that can pass. The real row is exercised against
// the real tree; what is under test here is the rehearsal's step order.
const STUB_DETERMINISM = `// selftest stub for tests/release/leafos-wasm.test.mjs — see tests/leafos-release.test.mjs
import assert from 'node:assert/strict';
import test from 'node:test';
import { root } from './harness.mjs';
test('the rehearsal reached the determinism row', () => {
	assert.ok(true);
});
`;

// ── THE SCRATCH REPOSITORY ────────────────────────────────────────────────
// Layout:
//   <tmp>/kin-graphics.git  bare, one ref (main) — the "remote" the pin's
//                           graphics gitlink must be found on
//   <tmp>/leafos-origin.git bare, EMPTY — an origin the release must never push
//   <tmp>/leafos            the checkout, committed once, ready to release
function scratch({ pinWriter = {}, gitlink = 'remote', guest = { build: STUB_GUEST(), initial: true } } = {}) {
	const dir = mkdtempSync(join(tmpdir(), 'leafos-release-'));
	const kinRemote = join(dir, 'kin-graphics.git');
	const origin = join(dir, 'leafos-origin.git');
	const work = join(dir, 'leafos');

	// The engines commit the pin will name, reachable on the bare remote.
	const seed = join(dir, 'kin-seed');
	git(dir, ['init', '-q', seed]);
	write(join(seed, 'README'), 'engines\n');
	git(seed, ['add', '--', 'README']);
	git(seed, ['commit', '-q', '-m', 'engines seed']);
	const kinSha = git(seed, ['rev-parse', 'HEAD']).trim();
	git(dir, ['init', '-q', '--bare', kinRemote]);
	if (gitlink === 'tag') {
		git(seed, ['tag', '-a', 'engines-v1', '-m', 'engines v1']);
		git(seed, ['push', '-q', kinRemote, 'refs/tags/engines-v1']);
	} else {
		git(seed, ['push', '-q', kinRemote, 'HEAD:refs/heads/main']);
	}

	git(dir, ['init', '-q', '-b', 'main', work]);
	write(join(work, '.gitmodules'),
		`[submodule "third_party/kin-graphics"]\n\tpath = third_party/kin-graphics\n\turl = ${kinRemote}\n`);
	write(join(work, 'src', 'version.txt'), 'v1\n');
	write(join(work, 'dist', 'leafos-core.wasm'), 'LEAFOS-WASM v1\n');
	// `initial: false` is the tree before the guest ever shipped: no artefact to
	// rebuild over, which is what a release whose guest build produces nothing
	// looks like.
	if (guest.initial !== false) write(join(work, 'dist', 'leafos-creative.wasm'), 'LEAFOS-GUEST v1\n');
	mkdirSync(join(work, 'scripts'), { recursive: true });
	copyFileSync(RELEASE, join(work, 'scripts', 'release.mjs'));
	copyFileSync(PIN_IDENTITY, join(work, 'scripts', 'pin-identity.mjs'));
	write(join(work, 'scripts', 'build-leafos-wasm.mjs'), STUB_BUILD);
	write(join(work, 'scripts', 'build-creative-guest.mjs'), guest.build);
	write(join(work, 'scripts', 'publish-pin.mjs'), STUB_PIN(pinWriter));
	write(join(work, 'tests', 'release', 'leafos-wasm.test.mjs'), STUB_DETERMINISM);
	write(join(work, HISTORY_FIXTURE_REL), fixtureJson(coreShaFor('v1')));

	// The engines gitlink. `remote` is the commit the bare remote carries;
	// `absent` is a well-formed sha no ref there points at — the state a pin
	// reaches when the engines were pinned before they were pushed.
	const pinned = gitlink === 'absent' ? 'f'.repeat(40) : kinSha;
	mkdirSync(join(work, 'third_party', 'kin-graphics'), { recursive: true });
	git(work, ['update-index', '--add', '--cacheinfo', `160000,${pinned},third_party/kin-graphics`]);
	git(work, ['add', '--', '.gitmodules', 'scripts', 'dist', 'src', 'tests']);
	git(work, ['commit', '-q', '-m', 'initial: the state the previous release left']);
	const initial = git(work, ['rev-parse', 'HEAD']).trim();

	git(dir, ['init', '-q', '--bare', origin]);
	git(work, ['remote', 'add', 'origin', origin]);

	return { dir, work, origin, kinRemote, kinSha, pinned, initial };
}

// The release, as an operator runs it: node scripts/release.mjs --tag vX.Y.Z.
function release(cwd, args) {
	const script = join(cwd, 'scripts', 'release.mjs');
	try {
		const stdout = execFileSync(process.execPath, [script, ...args], {
			cwd,
			encoding: 'utf8',
			env: GIT_ENV,
			stdio: ['ignore', 'pipe', 'pipe'],
			maxBuffer: 16 * 1024 * 1024
		});
		return { code: 0, stdout, stderr: '' };
	} catch (e) {
		return { code: e.status ?? 1, stdout: String(e.stdout ?? ''), stderr: String(e.stderr ?? '') };
	}
}

// A committed "source change" plus newly pinned CORE bytes and the owner's
// re-stamp of the history fixture, all left UNCOMMITTED for the release to carry.
// The core is NOT rebuilt by the release: this is the owner staging the pinned
// artefact a release must commit with its derived pin and its fixture stamp.
function bumpSource(work, version) {
	write(join(work, 'src', 'version.txt'), `${version}\n`);
	write(join(work, WASM_REL), `LEAFOS-WASM ${version}\n`);
	write(join(work, HISTORY_FIXTURE_REL), fixtureJson(coreShaFor(version)));
	git(work, ['add', '--', 'src/version.txt']);
	git(work, ['commit', '-q', '-m', `src: version ${version}`]);
	return git(work, ['rev-parse', 'HEAD']).trim();
}

// ── THE COMMAND'S OWN SURFACE ─────────────────────────────────────────────
test('--help names the steps, the rehearsal mode and the workflow that publishes', () => {
	const out = execFileSync(process.execPath, [RELEASE, '--help'], { encoding: 'utf8' });
	assert.match(out, /^\s*1\s+rebuild the guest/m);
	assert.match(out, /^\s*5\s+tag that commit/m);
	// The widened contract, in the command's own words: ONE build script (asc),
	// two artefacts and the one tag they share. The C rebuild step is retired.
	assert.doesNotMatch(out, /node scripts\/build-leafos-wasm\.mjs/,
		'the help still advertises the retired C wasm rebuild');
	assert.match(out, /node scripts\/build-creative-guest\.mjs/,
		'the help must name the asc-built guest');
	assert.match(out, /CORE is pinned in dist\//,
		'the help must say the core is pinned, not rebuilt');
	assert.match(out, /dist\/leafos-creative\.wasm/);
	assert.match(out, /TWO ARTEFACTS and ONE TAG/,
		'the help must say a release carries two artefacts under one tag');
	assert.match(out, new RegExp(HISTORY_FIXTURE_REL.replace(/[.*+?^${}()|[\]\\]/g, '\\$&')),
		'the help must name the sixth file in the immutable set');
	assert.match(out, /node scripts\/stamp-history-fixture\.mjs --write/,
		'the help must name the only writer of that stamp');
	assert.match(out, /never moved/);
	assert.match(out, /Neither mode pushes/, 'the rehearsal must say it publishes nothing');
	assert.match(out, /--dry-run/, 'the rehearsal mode is the point of the file and must be documented');
	assert.match(out, /\.github\/workflows\/release\.yml is the release/,
		'the file must name the workflow as the publisher, not imply it is a second one');
	assert.match(out, /Exit 1 names the step/);
});

test('a release with no --tag is a usage error, and only --tag/-m/--dry-run are accepted', () => {
	const missing = release(root, []);
	assert.equal(missing.code, 2, 'a release without a name must not start');
	assert.match(missing.stderr, /--tag is required/);

	const unknown = release(root, ['--tag', 'v0.0.1', '--fast']);
	assert.equal(unknown.code, 2, 'no option may exist that reads as a skip');
	assert.match(unknown.stderr, /no skip path/);
});

// ── THE HAPPY PATH, PROVED AS VALUES ──────────────────────────────────────
test('a clean tree releases: ONE commit carrying six files, the tag on it, five proofs', () => {
	const s = scratch();
	const base = bumpSource(s.work, 'v2');

	const r = release(s.work, ['--tag', 'v0.1.1']);
	assert.equal(r.code, 0, `the release refused a clean tree:\n${r.stderr}\n${r.stdout}`);

	// The proofs, as VALUES. A prose "verified" would pass this test with a
	// wrong sha; these regexps are the values themselves.
	assert.match(r.stdout, /1\. the tag names the released commit\n\s+v0\.1\.1\^\{commit\} = [0-9a-f]{40}/,
		'the tag proof does not print the commit the tag dereferences to');
	assert.match(
		r.stdout,
		/2\. the tag tree holds both pins and the two wasm files they hash\n\s+v0\.1\.1 -> dist\/leafos-core\.pin\.json \(tag v0\.1\.1\) \+ dist\/leafos-core\.wasm \d+ B \/ sha256 [0-9a-f]{64}\n\s+dist\/leafos-creative\.pin\.json \(tag v0\.1\.1, abi \d+\) \+ dist\/leafos-creative\.wasm \d+ B \/ sha256 [0-9a-f]{64}/,
		'the tag-tree proof does not print BOTH artefact/pin pairs read FROM the tag'
	);
	assert.match(r.stdout, /tests\/fixtures\/history\.synthetic\.json \(stamp names core sha256 [0-9a-f]{64}\)/,
		'the tag-tree proof must also print the fixture read FROM the tag');
	assert.match(r.stdout, /3\. both artefacts on disk are the tagged artefacts\n\s+dist\/leafos-core\.wasm -> \d+ B \/ sha256 [0-9a-f]{64}\n\s+dist\/leafos-creative\.wasm -> \d+ B \/ sha256 [0-9a-f]{64}/,
		'the artefact proof does not print the shas it hashed');
	const sha = s.pinned.slice(0, 7);
	assert.match(
		r.stdout,
		new RegExp(`4\\. the pinned engine commit is on its remote\\n\\s+${sha} \\(\\d+ ref\\(s\\): [^)]*\\)`),
		'the engines proof does not print the sha and the refs it found it on'
	);
	assert.match(r.stdout, /5\. the history fixture stamp names the released core\n\s+tests\/fixtures\/history\.synthetic\.json stamp [0-9a-f]{16}… · wasm_sha256 [0-9a-f]{64}/,
		'the sixth file is proved by value: its stamp must name the released core');

	// ONE commit, and the tag names it. This is the whole point of the change:
	// the wasm and the manifest that hashes it are in the SAME tree, so the tag
	// can be made once and never moved.
	const releaseCommit = git(s.work, ['rev-parse', 'HEAD']).trim();
	assert.equal(git(s.work, ['rev-parse', 'v0.1.1^{commit}']).trim(), releaseCommit,
		'the tag must name the release commit');
	assert.equal(git(s.work, ['rev-parse', 'HEAD^']).trim(), base,
		'a release must add exactly ONE commit above the source it builds');
	// The release OWNS six files: the artefacts, the three pins and the history
	// fixture whose stamp names the core. A tag whose tree held only some of them
	// is the drift the old hand-run `gen-host-pin` step used to cause, and the
	// stale fixture stamp is what made the v0.36.0 post-release gate dirty the tree.
	assert.deepEqual(
		git(s.work, ['show', '--name-only', '--format=', releaseCommit]).trim().split('\n').sort(),
		RELEASE_FILES,
		'the release commit must carry BOTH artefacts, ALL THREE pins and the stamped fixture — one tag, one commit'
	);
	assert.match(git(s.work, ['log', '-1', '--format=%B']),
		/History fixture: tests\/fixtures\/history\.synthetic\.json stamp names core sha256 [0-9a-f]{64}/,
		'the commit message must name the fixture and the core digest its stamp describes');

	// The pin states (tag, digest) and NOT the commit: the commit is derived.
	const pin = JSON.parse(git(s.work, ['show', `${releaseCommit}:${PIN_REL}`]));
	assert.equal(pin.tag, 'v0.1.1');
	assert.equal(pin.sourceCommit, undefined,
		'the pin must not carry sourceCommit: the tag is the name and the commit is derived from it');
	assert.equal(pin.wasmBytes, 'LEAFOS-WASM v2\n'.length);
	assert.equal(pin.wasmSha256, createHash('sha256').update('LEAFOS-WASM v2\n').digest('hex'));

	// The consumer's view: both files come FROM THE TAG.
	const taggedPin = JSON.parse(git(s.work, ['show', `v0.1.1:${PIN_REL}`]));
	const taggedWasm = git(s.work, ['show', `v0.1.1:${WASM_REL}`], { encoding: 'buffer' });
	assert.equal(taggedPin.wasmBytes, taggedWasm.length);
	assert.equal(taggedPin.wasmSha256, createHash('sha256').update(taggedWasm).digest('hex'),
		"the pin in the tag's tree must hash the wasm in the same tree");

	// A release leaves nothing behind, and it never pushes.
	assert.equal(git(s.work, ['status', '--porcelain']).trim(), '', 'the release left the tree dirty');
	assert.equal(git(s.dir, ['-C', s.origin, 'for-each-ref']).trim(), '',
		'the release pushed: the origin gained a ref');

	// The publishing lanes are printed, never run.
	const createLine = r.stdout.split('\n').find((line) => line.includes('gh release create v0.1.1'));
	assert.ok(createLine, 'the publishing lane was not printed');
	for (const asset of RELEASE_ASSETS) {
		assert.ok(createLine.includes(asset), `the printed release does not publish ${asset}`);
	}
	assert.equal((createLine.match(/dist\/|tests\//g) ?? []).length, 6,
		'the printed release must name exactly SIX assets');
	assert.match(r.stdout, /attest-build-provenance/);
	assert.match(r.stdout, /does NOT run these/);
	assert.match(r.stdout, /apps\/store\/static\/leafos-core\.wasm/);
});

test('a second release with no new bytes tags the commit that already holds them', () => {
	const s = scratch();
	assert.equal(release(s.work, ['--tag', 'v0.1.1']).code, 0);

	// Same tag again: refused, because a release is a new name.
	const again = release(s.work, ['--tag', 'v0.1.1']);
	assert.notEqual(again.code, 0, 're-releasing an existing tag must refuse');
	assert.match(again.stderr, /the tag v0\.1\.1 already exists/);
	assert.match(again.stderr, /git tag -d v0\.1\.1/);

	// A new tag over unchanged ARTEFACT: the manifest changes (it names the new
	// tag) and the wasm does not, so the release commits only the pin — still one
	// commit, still one tag, and the tag tree carries the pin for THIS release.
	const before = git(s.work, ['rev-parse', 'HEAD']).trim();
	const r = release(s.work, ['--tag', 'v0.1.2']);
	assert.equal(r.code, 0, r.stderr);
	assert.equal(git(s.work, ['rev-parse', 'HEAD^']).trim(), before,
		'a second release adds exactly one commit');
	assert.deepEqual(
		git(s.work, ['show', '--name-only', '--format=', 'HEAD']).trim().split('\n').sort(),
		[PIN_REL, 'dist/leafos-host.pin.json', GUEST_PIN_REL].sort(),
		'with unchanged bytes the second release commits only the three manifests'
	);
	const taggedPin = JSON.parse(git(s.work, ['show', `v0.1.2:${PIN_REL}`]));
	assert.equal(taggedPin.tag, 'v0.1.2', 'the tag tree must carry the pin for THIS release');
	assert.equal(JSON.parse(git(s.work, ['show', `v0.1.2:${GUEST_PIN_REL}`])).tag, 'v0.1.2',
		'the guest pin in the tag tree must name THIS release too — one tag, both artefacts');
});

// ── THE REHEARSAL: A DRY RUN THAT CANNOT BURN A TAG ───────────────────────
// The release pipeline once burned six dispatches to publish one release, five on
// one fault, and every one of those cost an immutable tag. `--dry-run` is the
// rehearsal that makes that free: it runs everything up to the point where
// history is written, then PRINTS the argv. So the assertions are (a) the argv is
// there, by value; (b) no commit, tag or push happened; (c) the output states what
// it did NOT verify, because a rehearsal that overstates its coverage is worse
// than none.
test('--dry-run rehearses to the printed argv and writes no git state', () => {
	const s = scratch();
	const base = bumpSource(s.work, 'v2');

	const r = release(s.work, ['--tag', 'v0.1.1', '--dry-run']);
	assert.equal(r.code, 0, `the rehearsal refused a clean tree:\n${r.stderr}\n${r.stdout}`);

	// Nothing was written to history, and the index it found is the index it left.
	assert.equal(git(s.work, ['rev-parse', 'HEAD']).trim(), base, 'the rehearsal committed');
	assert.equal(gitOrNull(s.work, ['rev-parse', '--verify', '--quiet', 'refs/tags/v0.1.1']), null,
		'the rehearsal created a tag');
	assert.equal(git(s.dir, ['-C', s.origin, 'for-each-ref']).trim(), '',
		'the rehearsal pushed to origin');
	assert.equal(git(s.work, ['diff', '--cached', '--name-only']).trim(), '',
		'the rehearsal staged files');

	// The git argv it would run, as values — copy-pasteable and complete.
	assert.match(r.stdout, /THE GIT ARGV IT WOULD RUN/);
	const addLine = r.stdout.split('\n').find((line) => line.includes('git add --'));
	assert.ok(addLine, 'the rehearsal must print the `git add` it would run');
	// Compared as a SET: git lists modified paths before untracked ones, so the
	// order is git's, not the release's — what must hold is that all six are there.
	assert.deepEqual(
		addLine.trim().split(/\s+/).slice(3).sort(),
		[...RELEASE_FILES],
		'the printed add must stage ALL SIX files the release owns — both artefacts, all three pins and the stamped fixture'
	);
	assert.match(r.stdout, /git commit -m 'release: v0\.1\.1'/);
	assert.match(r.stdout, /git tag -a v0\.1\.1 <the commit the line above makes>/);
	assert.match(r.stdout, /git push origin HEAD --follow-tags/);
	const assetLine = r.stdout.split('\n').find((line) => line.includes('gh release create v0.1.1'));
	assert.ok(assetLine, 'the rehearsal must print the asset command');
	for (const asset of RELEASE_ASSETS) {
		assert.ok(assetLine.includes(asset), `the printed release does not publish ${asset}`);
	}
	assert.equal((assetLine.match(/dist\/|tests\//g) ?? []).length, 6,
		'the printed release must name exactly SIX assets');
	assert.match(r.stdout, /--repo two1zero3\/leafOS/);

	// The pins ARE these bytes: the digests it printed are the artefacts'.
	assert.match(r.stdout, /the pins ARE these bytes: dist\/leafos-core\.wasm \d+ B \/ sha256 [0-9a-f]{64}/);
	assert.match(r.stdout, /dist\/leafos-creative\.wasm \d+ B \/ sha256 [0-9a-f]{64}/,
		'the rehearsal must print the guest digest it derived the pin from');
	// The determinism rows are RUN, not described: the guest's is two builds.
	assert.match(r.stdout, /guest determinism row: two builds, one digest — [0-9a-f]{64}/,
		'the rehearsal must build the guest twice and say the digests matched');

	// (c) The coverage it does NOT have, stated in its own words.
	assert.match(r.stdout, /The gate \(\.\/scripts\/gate\.sh\) was NOT run/,
		'the rehearsal must say it did not run the gate');
	assert.match(r.stdout, /tag-blocked/, 'the rehearsal must say WHY the gate is not run');
	assert.match(r.stdout, /red by construction/);
	assert.match(r.stdout, /AFTER the tag: \.github\/workflows\/release\.yml/,
		'the rehearsal must name where the gate does run');

	// The state it leaves behind, stated and true: the pins regenerated, uncommitted.
	assert.deepEqual(
		git(s.work, ['status', '--porcelain']).split('\n').filter(Boolean)
			.map((line) => line.replace(/^..\s+/, ''))
			.sort(),
		RELEASE_FILES,
		'the rehearsal must leave exactly the six release files modified'
	);
	assert.match(r.stdout, /REGENERATED, UNCOMMITTED: dist\/leafos-core\.wasm/);
	assert.match(r.stdout, /tests\/fixtures\/history\.synthetic\.json/,
		'the printed state must include the owner-stamped fixture');
	assert.match(r.stdout, /Nothing was staged, committed, tagged or pushed/);
});

// ── THE REFUSALS ──────────────────────────────────────────────────────────
test('a dirty tree refuses at step 2 and names the path, committing nothing', () => {
	const s = scratch();
	write(join(s.work, 'src', 'scratch-edit.txt'), 'not part of any release\n');

	const r = release(s.work, ['--tag', 'v0.1.1']);
	assert.notEqual(r.code, 0, 'a dirty tree must refuse');
	assert.match(r.stderr, /FAILED at step 2\/6/);
	assert.match(r.stderr, /src\/scratch-edit\.txt/, 'the refusal must name the offending path');

	// Nothing was committed and nothing was tagged: the refusal is the whole
	// outcome, not a partial release with a warning.
	assert.equal(git(s.work, ['rev-parse', 'HEAD']).trim(), s.initial);
	assert.equal(gitOrNull(s.work, ['rev-parse', '--verify', '--quiet', 'refs/tags/v0.1.1']), null);

	// ...and nothing rebuilt the CORE: the pinned bytes on disk are still the
	// old ones, the same as HEAD. The refusal wrote no history.
	assert.equal(readFileSync(join(s.work, WASM_REL), 'utf8'), 'LEAFOS-WASM v1\n');
	assert.equal(git(s.work, ['show', `HEAD:${WASM_REL}`]).trim(), 'LEAFOS-WASM v1');
});

test('a pin that still carries sourceCommit refuses by name — the two-commit dance stays retired', () => {
	// A stale publish-pin from before the change: it stamps the field, which is
	// exactly what forced a second commit and a moved tag.
	const s = scratch({ pinWriter: { source: "git(['rev-parse', 'HEAD'])" } });
	const base = bumpSource(s.work, 'v2');

	const r = release(s.work, ['--tag', 'v0.1.1']);
	assert.notEqual(r.code, 0, 'a pin carrying sourceCommit must refuse');
	assert.match(r.stderr, /FAILED at step 3\/6/, 'the refusal must be at the pin step');
	assert.match(r.stderr, /the pin carries sourceCommit [0-9a-f]{40}/);
	assert.match(r.stderr, /without --source-commit/, 'the refusal must name the fixing command');

	assert.equal(git(s.work, ['rev-parse', 'HEAD']).trim(), base,
		'a refused pin must not be committed');
	assert.equal(gitOrNull(s.work, ['rev-parse', '--verify', '--quiet', 'refs/tags/v0.1.1']), null,
		'a refused pin must not be tagged');
});

test('a pin describing bytes the artefact does not have refuses before any commit', () => {
	// The manifest hashes bytes that do not exist: only comparing it with the
	// rebuilt artefact shows it, which is what step 3 does.
	const s = scratch({ pinWriter: { tamper: true } });
	const base = bumpSource(s.work, 'v2');

	const r = release(s.work, ['--tag', 'v0.1.1']);
	assert.notEqual(r.code, 0, 'a pin whose digest is a lie must refuse');
	assert.match(r.stderr, /FAILED at step 3\/6/);
	assert.match(r.stderr, /the artefact hashes to [0-9a-f]{64}/,
		'the refusal must print the real digest next to the claim');
	assert.equal(git(s.work, ['rev-parse', 'HEAD']).trim(), base);
});

test('a pin naming a tag this release did not create refuses', () => {
	const s = scratch({ pinWriter: { tag: "'v0.0.0'" } });

	const r = release(s.work, ['--tag', 'v0.1.1']);
	assert.notEqual(r.code, 0);
	assert.match(r.stderr, /FAILED at step 3\/6/);
	assert.match(r.stderr, /the pin names tag "v0\.0\.0", not v0\.1\.1/);
	assert.equal(gitOrNull(s.work, ['rev-parse', '--verify', '--quiet', 'HEAD^']), null);
});

test('a pinned engines commit named only by an annotated tag is reachable', () => {
	const s = scratch({ gitlink: 'tag' });
	bumpSource(s.work, 'v2');

	const r = release(s.work, ['--tag', 'v0.1.1']);
	assert.equal(r.code, 0, `an annotated tag must prove reachability:\n${r.stderr}\n${r.stdout}`);
	assert.match(r.stdout, /4\. the pinned engine commit is on its remote/);
});

test('a pinned engines commit that no ref on the remote carries refuses', () => {
	const s = scratch({ gitlink: 'absent' });
	bumpSource(s.work, 'v2');

	const r = release(s.work, ['--tag', 'v0.1.1']);
	assert.notEqual(r.code, 0, 'a pin whose engines commit is unreachable must refuse');
	assert.match(r.stderr, /the pinned kin-graphics commit f{40} is not on \S+/,
		'the refusal must name the commit and the remote it looked at');
	assert.match(r.stderr, /git push origin HEAD/, 'the refusal must name the fixing command');
});

test('a pin writer that leaves the HOST pin behind refuses at step 3', () => {
	// The drift this lane was fixed for: the core pin moves, the host pin (which
	// inherits its tag) is never re-derived, and the release commits one of the two.
	const s = scratch({ pinWriter: { host: false } });
	const base = bumpSource(s.work, 'v2');

	const r = release(s.work, ['--tag', 'v0.1.1']);
	assert.notEqual(r.code, 0, 'a release whose host pin was never written must refuse');
	assert.match(r.stderr, /FAILED at step 3\/6/, 'the refusal must be at the pin step');
	assert.match(r.stderr, /dist\/leafos-host\.pin\.json is not readable JSON after publish-pin/);
	assert.match(r.stderr, /BOTH pins in one call/, 'the refusal must name the contract it broke');
	assert.equal(git(s.work, ['rev-parse', 'HEAD']).trim(), base, 'a refused pin must not be committed');
	assert.equal(gitOrNull(s.work, ['rev-parse', '--verify', '--quiet', 'refs/tags/v0.1.1']), null);
});

test('a history fixture stamp naming another core refuses at the proof, naming the stamper', () => {
	// The v0.36.0 defect in one value: the rebuilt core moved, the fixture's
	// stamp did not. The release may not tag a tree whose fixture describes a
	// different artefact, and the refusal must name the ONE command that writes
	// the stamp instead of leaving a gate to rewrite it after publication.
	const s = scratch();
	bumpSource(s.work, 'v2');
	write(join(s.work, HISTORY_FIXTURE_REL), fixtureJson('0'.repeat(64)));

	const r = release(s.work, ['--tag', 'v0.1.1']);
	assert.notEqual(r.code, 0, 'a stale fixture stamp must refuse');
	assert.match(r.stderr, /the released history fixture names core sha256 0{64}, not [0-9a-f]{64}/);
	assert.match(r.stderr, /node scripts\/stamp-history-fixture\.mjs --write/);
	assert.equal(git(s.dir, ['-C', s.origin, 'for-each-ref']).trim(), '',
		'a refused release pushed nothing');
});

// ── THE WIDENED SET: TWO ARTEFACTS, ONE TAG ──────────────────────────────
// Everything above drives ONE artefact's refusals. These rows drive the second
// half of the contract: a release commit must carry BOTH artefacts and ALL THREE
// pins, and a stage that quietly drops one of them has to be refused by name
// rather than committed and tagged.
test('a release that would stage only PART of the set is refused at the step that lost it', () => {
	// (a) The guest build produces nothing: the release must refuse at step 1,
	// naming the path — a tag over one artefact of two is the defect the widened
	// contract exists to stop.
	const empty = scratch({ guest: { build: STUB_GUEST({ write: false }), initial: false } });
	const base = bumpSource(empty.work, 'v2');
	const r1 = release(empty.work, ['--tag', 'v0.1.1']);
	assert.notEqual(r1.code, 0, 'a release with no guest artefact must refuse');
	assert.match(r1.stderr, /FAILED at step 1\/6/);
	assert.match(r1.stderr, /dist\/leafos-creative\.wasm is not on disk after the rebuild/,
		'the refusal must name the artefact that was not produced');
	assert.equal(git(empty.work, ['rev-parse', 'HEAD']).trim(), base, 'a refused release commits nothing');
	assert.equal(gitOrNull(empty.work, ['rev-parse', '--verify', '--quiet', 'refs/tags/v0.1.1']), null,
		'a refused release tags nothing');

	// (b) The guest artefact is there but its PIN was never written: the core pair
	// would be committed and the tag would name a tree a consumer cannot verify.
	const noPin = scratch({ pinWriter: { guest: false } });
	bumpSource(noPin.work, 'v2');
	const r2 = release(noPin.work, ['--tag', 'v0.1.1']);
	assert.notEqual(r2.code, 0, 'a release whose guest pin was never written must refuse');
	assert.match(r2.stderr, /FAILED at step 3\/6/);
	assert.match(r2.stderr, /dist\/leafos-creative\.pin\.json is not readable JSON after publish-pin/);
	assert.match(r2.stderr, /HALF a release/, 'the refusal must name the contract it broke');
	assert.equal(gitOrNull(noPin.work, ['rev-parse', '--verify', '--quiet', 'refs/tags/v0.1.1']), null);
});

test('each pin must describe ITS OWN artefact — a guest pin is checked like the core one', () => {
	// Same refusal shape as the core pin's two digest rows, one artefact over: a
	// manifest whose digest is a lie, and a manifest naming another release.
	const liar = scratch({ pinWriter: { guestTamper: true } });
	bumpSource(liar.work, 'v2');
	const r1 = release(liar.work, ['--tag', 'v0.1.1']);
	assert.notEqual(r1.code, 0, 'a guest pin whose digest does not match the guest must refuse');
	assert.match(r1.stderr, /FAILED at step 3\/6/, 'the refusal must be at the pin step');
	assert.match(r1.stderr, /the artefact hashes to [0-9a-f]{64}, the pin claims [0-9a-f]{64}/,
		'the refusal must print the real digest next to the claim');
	assert.equal(gitOrNull(liar.work, ['rev-parse', '--verify', '--quiet', 'refs/tags/v0.1.1']), null);

	const foreign = scratch({ pinWriter: { guestTag: "'v0.0.0'" } });
	bumpSource(foreign.work, 'v2');
	const r2 = release(foreign.work, ['--tag', 'v0.1.1']);
	assert.notEqual(r2.code, 0, 'a guest pin naming another release must refuse');
	assert.match(r2.stderr, /the guest pin names tag "v0\.0\.0", not v0\.1\.1/);
	assert.equal(gitOrNull(foreign.work, ['rev-parse', '--verify', '--quiet', 'refs/tags/v0.1.1']), null);
});

// ── THE SHIPPED GUEST'S OWN PROPERTIES, READ FROM THE BYTES ──────────────
// The rows above prove the CONTRACT. This one proves the ARTEFACT the contract
// describes: the module the build script produces has a FIXED memory section
// (min == max, so it cannot be relocated under a host that holds an offset into
// it) and the pin derived from it states the door table's abi — never a typed
// number. The build goes to a scratch directory, because the release path
// (dist/) refuses a working tree and this row must run before the artefact is
// committed; the bytes are the same bytes, from the same one asc definition.
test('the guest is built with FIXED linear memory, and its pin states the door table abi', () => {
	const outDir = mkdtempSync(join(tmpdir(), 'leafos-guest-selftest-'));
	const built = spawnSync(process.execPath, [join(root, 'scripts', 'build-creative-guest.mjs'), '--out', outDir], {
		cwd: root,
		encoding: 'utf8',
		maxBuffer: 16 * 1024 * 1024
	});
	assert.equal(built.status, 0, `the guest build failed:\n${built.stdout}\n${built.stderr}`);
	assert.match(built.stdout, /memory\s+2\/2 page\(s\) .*FIXED: min == max/,
		'the build must SAY the memory is fixed, not only do it');

	const wasm = readFileSync(join(outDir, 'leafos-creative.wasm'));

	// (1) THE MEMORY SECTION, read from the bytes: one memory, min == max.
	const limits = memoryLimits(wasm);
	assert.ok(limits && limits.length === 1, 'the guest has no readable memory section');
	assert.equal(limits[0].max, limits[0].min,
		`the guest linear memory can GROW (min ${limits[0].min}, max ${limits[0].max}): a host holding an offset into guest memory would write to the old address`);
	assert.equal(limits[0].min, 2, 'the fixed size is the MEASURED two pages (see GUEST_MEMORY_PAGES)');

	// (2) THE PIN, derived from those bytes: the abi is the door table's, and the
	// import list is the module's own — asc tree-shakes the façade, so the module's
	// set is the contract, not the generated source.
	const api = JSON.parse(readFileSync(join(root, 'tools', 'sketch-api.json'), 'utf8'));
	const pin = deriveGuestPin(root, 'v0.0.0-selftest', { wasmPath: join(outDir, 'leafos-creative.wasm') });
	assert.equal(pin.abi, api.abi, 'the guest pin abi must be tools/sketch-api.json abi');
	assert.equal(pin.module, api.module);
	assert.equal(pin.tag, 'v0.0.0-selftest');
	assert.equal(pin.memory.fixed, true);
	/* The split is derived, not typed: tools/sketch-api.json owns the module
	 * name, the abi and the set of declarable doors. The committed guest pin is
	 * the last PUBLISHED set of bytes; the settings doors, the authored-world
	 * publish and the three WEBSITE-bridge doors are pending until a release
	 * carries them. Once the
	 * pin has been refreshed in the publication commit, those doors are in it
	 * already — add only the ones it still lacks. The source contract is
	 * tools/sketch-host.mjs's shipped import set, checked below. */
	const released = JSON.parse(readFileSync(join(root, 'dist', 'leafos-creative.pin.json'), 'utf8'));
	const declared = new Set([...api.imports, ...api.hostImports].map((entry) => entry.export));
	assert.equal(api.abi & 0xffff, api.imports.length + api.hostImports.length,
		'the abi low half must be the door table\'s import + host-helper split');
	const oldDoor = `${api.module}.lk_wasm_state_read`;
	const laneDoor = `${api.module}.lk_wasm_state_read_lane`;
	const pendingSet = released.imports.map((name) => name === oldDoor ? laneDoor : name);
	const publicationDoors = [`${api.module}.lk_wasm_setting_get`,
		`${api.module}.lk_wasm_setting_set`,
		`${api.module}.lk_wasm_world_authored`,
		'albatross.alb_as_pingpong_start',
		'albatross.alb_as_pingpong_status',
		'albatross.alb_as_pingpong_stop'];
	const pendingDoors = publicationDoors.filter((name) => !released.imports.includes(name));
	pendingSet.push(...pendingDoors);
	assert.deepEqual([...pin.imports].sort(), pendingSet.sort(),
		`the only changes from the published guest are the lane read replacing the whole-state read plus ${pendingDoors.length} pending door(s)`);
	assert.deepEqual([...pin.imports].sort(), [...EXPECTED_SHIPPED_IMPORTS].sort(),
		'the built guest import set matches the shipped source contract');
	const leafosPrefix = `${api.module}.`;
	const expectedLeafos = released.imports.filter((name) => name.startsWith(leafosPrefix));
	const leafosImports = pin.imports.filter((name) => name.startsWith(leafosPrefix));
	const pendingSettings = publicationDoors.filter((name) =>
		name.startsWith(leafosPrefix) && !released.imports.includes(name));
	assert.equal(leafosImports.length, expectedLeafos.length + pendingSettings.length,
		`the ${api.module} surface moved to ${leafosImports.length} doors (${pendingSettings.length} pending settings door(s))`);
	assert.deepEqual(pin.imports.filter((name) => !name.startsWith(leafosPrefix)).sort(),
		['albatross.alb_as_media_duration', 'albatross.alb_as_media_position',
			'albatross.alb_as_pingpong_start', 'albatross.alb_as_pingpong_status',
			'albatross.alb_as_pingpong_stop', 'albatross.alb_as_toggle'],
		'the guest must name the three PLAYING doors and the three ping-pong doors');
	for (const name of leafosImports) {
		assert.ok(declared.has(name.slice(api.module.length + 1)),
			`import ${name} is not a door in tools/sketch-api.json`);
	}
	assert.equal(pin.exports.includes('memory'), true, 'the guest must export its memory');
	assert.equal(pin.exports.includes('abi'), true, 'the guest must export the handshake answer');
});
// ── THE PUBLISHED WORKFLOW ───────────────────────────────────────────────
// The local command above is only half the contract: releases actually ship
// through release.yml. A hard gate in the script with an advisory gate here
// would still publish a red tree, so the workflow is part of this test.
test('the release workflow blocks on correctness and attests what it publishes', () => {
	const yml = readFileSync(join(root, '.github', 'workflows', 'release.yml'), 'utf8');

	assert.equal((yml.match(/continue-on-error/g) ?? []).length, 0,
		'the release gate must be a hard stop: no continue-on-error anywhere');
	assert.doesNotMatch(yml, /\|\| echo "GATE FAILED/,
		'an || echo fallback would print a red gate and keep publishing');
	assert.doesNotMatch(yml, /LEAFOS_DESIGN_GOLDENS/,
		'the release gate must not skip design goldens: LEAFOS_RELEASE_GATE refuses any skip');
	assert.match(yml, /node scripts\/stamp-history-fixture\.mjs --write/,
		'the release must stamp the fixture for the bytes it commits');
	const gateStep = yml.slice(yml.indexOf('id: gate'), yml.indexOf('run: ./scripts/gate.sh'));
	assert.match(gateStep, /LEAFOS_RELEASE_GATE:\s*"1"/,
		'the release gate step must refuse skipped design goldens');

	const gate = yml.indexOf('Run gate in enforced mode');
	const publish = yml.indexOf('gh release create');
	assert.ok(gate > 0 && gate < publish,
		`the hard gate must run before anything is published (positions ${gate}, ${publish})`);

	// The published asset set is SIX paths, mirrored in order from the rehearsal.
	const lines = yml.split('\n');
	const start = lines.findIndex((line) => line.includes('gh release create'));
	assert.ok(start >= 0, 'the workflow has no gh release create command');
	const command = lines.slice(start, start + 6).join(' ');
	for (const asset of RELEASE_ASSETS) {
		assert.ok(command.includes(asset), `the workflow does not publish ${asset}`);
	}
	assert.equal((command.match(/dist\/|tests\//g) ?? []).length, 6,
		'the workflow must publish exactly SIX assets, not four or five');
	const addStart = lines.findIndex((line) => line.trim().startsWith('git add'));
	assert.ok(addStart >= 0, 'the workflow has no git add command');
	const add = lines.slice(addStart, addStart + 4).join(' ');
	assert.ok(add.includes(HISTORY_FIXTURE_REL),
		'the workflow commit must carry the stamped fixture with the bytes it describes');
});

// A green happy path proves nothing about the refusal, so drive the SHIPPED
// verdict function (not a copy) with a skipped golden in the release mode the
// workflow sets. The same function must still permit a local design skip.
test('a skipped design golden cannot produce release-green (negative control)', () => {
	const gateScript = readFileSync(join(root, 'scripts', 'gate.sh'), 'utf8');
	const start = gateScript.indexOf('# BEGIN DESIGN VERDICT');
	const end = gateScript.indexOf('# END DESIGN VERDICT', start);
	assert.ok(start >= 0 && end > start, 'the gate no longer embeds the design verdict');
	const verdict = gateScript.slice(start, end);
	const drive = (design, release, ctest, node) => spawnSync('sh', [
		'-c',
		`${verdict}\ndesign_verdict "$1" "$2" "$3" "$4"`,
		'design-verdict-proof', design, release, String(ctest), String(node)
	], { encoding: 'utf8' });

	for (const [ctest, node] of [[0, 1], [1, 0], [1, 1]]) {
		const release = drive('1', '1', ctest, node);
		assert.notEqual(release.status, 0,
			`a release with ${ctest}+${node} skipped golden(s) went green`);
		assert.match(release.stderr, /FAILED — [0-9]+ design golden\(s\) were SKIPPED in release mode/);
	}
	const localDesign = drive('1', '', 0, 1);
	assert.equal(localDesign.status, 0,
		`local design mode must still work: ${localDesign.stderr}`);
	assert.match(localDesign.stderr, /DESIGN MODE: 1 design golden\(s\) SKIPPED/);
	const enforced = drive('', '1', 0, 0);
	assert.equal(enforced.status, 0,
		`a release with zero skips must pass: ${enforced.stderr}`);
	const enforcedSkip = drive('', '', 0, 1);
	assert.notEqual(enforcedSkip.status, 0, 'an enforced-mode skip went green');
});
