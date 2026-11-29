// tests/leafos-release.test.mjs — scripts/release.mjs, driven for real in a
// scratch git repository.
//
// The command exists because a release is a sequence of four hand-typed
// commands whose ORDER is the whole correctness argument, and because every one
// of them can be run in a state where it "works" and produces a pin nobody can
// re-derive. So the thing worth testing is not the happy path's output — it is
// that each failure REFUSES, names the step, and leaves nothing behind.
//
// HERMETIC, ON PURPOSE. Nothing here needs the network, a C toolchain, emcc or
// the colour runner: the scratch repo carries stub copies of the two
// leafos-specific commands the release calls (build writes the artefact from
// src/version.txt, publish-pin derives the manifest from `rev-parse HEAD`), and
// a bare repository on disk stands in for the kin-engines remote. Everything
// the release itself does — the tree rule, the two commits, the tag, the four
// proofs — is the real code, against real git.
//
// A release stub is also how the interesting failures are produced. The
// honest writer is the shape publish-pin.mjs has; the others are the defects a
// human produces by hand: deriving the pin one commit late, naming a tag the
// repository does not have, and a pinned engines commit nobody pushed. If the
// release printed a proof it could not derive, these runs would pass — they are
// the reason it refuses instead.
//
// Cost: seconds (git only). Runs under `npm test`.
import assert from 'node:assert/strict';
import test from 'node:test';
import { execFileSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { copyFileSync, mkdirSync, mkdtempSync, readFileSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';

const root = fileURLToPath(new URL('..', import.meta.url));
const RELEASE = join(root, 'scripts', 'release.mjs');

const WASM_REL = 'dist/leafos-core.wasm';
const PIN_REL = 'dist/leafos-core.pin.json';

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

// The stub build: the artefact's bytes are a function of src/version.txt, so a
// "source change" is one committed line and the rebuild then produces genuinely
// new bytes.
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

// The stub pin writer. `source` is the commit expression it names, `tag` the
// expression for the tag it stamps, `after` runs once the pin is on disk.
function STUB_PIN({ source = "git(['rev-parse', 'HEAD'])", tag = "arg('--tag')", dropTag = false, tamper = false } = {}) {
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
const hashed = ${tamper ? "Buffer.concat([bytes, Buffer.from('tampered')])" : 'bytes'};
const manifest = {
	tag: ${tag},
	sourceCommit: ${source},
	wasmSha256: createHash('sha256').update(hashed).digest('hex'),
	wasmBytes: hashed.length
};
writeFileSync(join(root, 'dist', 'leafos-core.pin.json'), JSON.stringify(manifest, null, '\\t') + '\\n');
console.log('stub pin: ' + manifest.tag + ' ' + manifest.sourceCommit);
${dropTag ? "git(['tag', '-d', arg('--tag')]);\nconsole.log('stub pin: dropped the tag ' + arg('--tag'));" : ''}
`;
}

// ── THE SCRATCH REPOSITORY ────────────────────────────────────────────────
// Layout:
//   <tmp>/kin-engines.git   bare, one ref (main) — the "remote" the pin's
//                           engines gitlink must be found on
//   <tmp>/leafos-origin.git bare, EMPTY — an origin the release must never push
//   <tmp>/leafos            the checkout, committed once, ready to release
function scratch({ pinWriter = {}, gitlink = 'remote' } = {}) {
	const dir = mkdtempSync(join(tmpdir(), 'leafos-release-'));
	const kinRemote = join(dir, 'kin-engines.git');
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
		`[submodule "third_party/kin-engines"]\n\tpath = third_party/kin-engines\n\turl = ${kinRemote}\n`);
	write(join(work, 'src', 'version.txt'), 'v1\n');
	write(join(work, 'dist', 'leafos-core.wasm'), 'LEAFOS-WASM v1\n');
	mkdirSync(join(work, 'scripts'), { recursive: true });
	copyFileSync(RELEASE, join(work, 'scripts', 'release.mjs'));
	write(join(work, 'scripts', 'build-leafos-wasm.mjs'), STUB_BUILD);
	write(join(work, 'scripts', 'publish-pin.mjs'), STUB_PIN(pinWriter));

	// The engines gitlink. `remote` is the commit the bare remote carries;
	// `absent` is a well-formed sha no ref there points at — the state a pin
	// reaches when the engines were pinned before they were pushed.
	const pinned = gitlink === 'absent' ? 'f'.repeat(40) : kinSha;
	mkdirSync(join(work, 'third_party', 'kin-engines'), { recursive: true });
	git(work, ['update-index', '--add', '--cacheinfo', `160000,${pinned},third_party/kin-engines`]);
	git(work, ['add', '--', '.gitmodules', 'scripts', 'dist', 'src']);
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

// A committed "source change", so the rebuild has new bytes to commit.
function bumpSource(work, version) {
	write(join(work, 'src', 'version.txt'), `${version}\n`);
	git(work, ['add', '--', 'src/version.txt']);
	git(work, ['commit', '-q', '-m', `src: version ${version}`]);
}

// ── THE COMMAND'S OWN SURFACE ──────────────────────────────────────────────
test('--help names the six steps and says it never pushes', () => {
	const out = execFileSync(process.execPath, [RELEASE, '--help'], { encoding: 'utf8' });
	assert.match(out, /^\s*1\s+rebuild the artefact/m);
	assert.match(out, /^\s*6\s+commit the pin alone/m);
	assert.match(out, /never pushes/);
	assert.match(out, /Exit 1 names the step/);
});

test('a release with no --tag is a usage error, and only --tag/-m are accepted', () => {
	const missing = release(root, []);
	assert.equal(missing.code, 2, 'a release without a name must not start');
	assert.match(missing.stderr, /--tag is required/);

	const unknown = release(root, ['--tag', 'v0.0.1', '--fast']);
	assert.equal(unknown.code, 2, 'no option may exist that reads as a skip');
	assert.match(unknown.stderr, /no skip path/);
});

// ── THE HAPPY PATH, PROVED AS VALUES ──────────────────────────────────────
test('a clean tree releases: two commits, the tag on the pin commit, five proofs printed', () => {
	const s = scratch();
	bumpSource(s.work, 'v2');

	const r = release(s.work, ['--tag', 'v0.1.1']);
	assert.equal(r.code, 0, `the release refused a clean tree:\n${r.stderr}\n${r.stdout}`);

	// The five proofs, as VALUES. A prose "verified" would pass this test with
	// a wrong sha; these regexps are the values themselves.
	assert.match(r.stdout, /1\. tag -> dist commit\n\s+v0\.1\.1 -> [0-9a-f]{40} /,
		'the tag proof does not print the commit the tag dereferences to');
	assert.match(r.stdout, /2\. pin sourceCommit -> the pin's bytes\n\s+[0-9a-f]{40}:dist\/leafos-core\.wasm -> \d+ B \/ sha256 [0-9a-f]{64}/,
		'the pin proof does not print the bytes the sourceCommit holds');
	assert.match(r.stdout, /3\. the artefact on disk -> the same pair\n\s+dist\/leafos-core\.wasm -> \d+ B \/ sha256 [0-9a-f]{64}/,
		'the artefact proof does not print the sha it hashed');
	assert.match(r.stdout, new RegExp(`4\\. pinned kin-engines on the remote\\n\\s+${s.pinned} is on .* \\(1 ref\\(s\\): refs/heads/main\\)`),
		'the engines proof does not print the sha and the ref it found it on');
	assert.match(r.stdout, /5\. tag tree holds its own pin\n\s+v0\.1\.1 \([0-9a-f]{7,40}\) -> dist\/leafos-core\.pin\.json \(tag v0\.1\.1, source [0-9a-f]{7,40}\) \+ dist\/leafos-core\.wasm \d+ B \/ sha256 [0-9a-f]{64}/,
		'the tag-tree proof does not print both files read from the tag');

	// The two commits, in the order that makes the pin nameable.
	const pinCommit = git(s.work, ['rev-parse', 'HEAD']).trim();
	const distCommit = git(s.work, ['rev-parse', 'HEAD^']).trim();
	assert.equal(git(s.work, ['rev-parse', 'v0.1.1^{commit}']).trim(), pinCommit,
		'the tag must name the pin commit: consumers clone the tag and read the pin from its tree');
	assert.equal(git(s.work, ['show', '--name-only', '--format=', distCommit]).trim(), WASM_REL,
		'the dist commit must carry the artefact and nothing else');
	assert.equal(git(s.work, ['show', '--name-only', '--format=', pinCommit]).trim(), PIN_REL,
		'the pin commit must carry the pin and nothing else');

	// What the release actually produced, read back from git.
	const pin = JSON.parse(git(s.work, ['show', `${pinCommit}:${PIN_REL}`]));
	assert.equal(pin.sourceCommit, distCommit, 'the pin must name the dist commit');
	assert.equal(pin.tag, 'v0.1.1');
	assert.equal(git(s.work, ['show', `${pin.sourceCommit}:${WASM_REL}`]).trim(), 'LEAFOS-WASM v2',
		'the commit the pin names must hold the bytes the pin describes');

	// The consumer's view: both files come FROM THE TAG, not from HEAD.
	const taggedPin = JSON.parse(git(s.work, ['show', `v0.1.1:${PIN_REL}`]));
	const taggedWasm = git(s.work, ['show', `v0.1.1:${WASM_REL}`], { encoding: 'buffer' });
	assert.equal(taggedPin.tag, 'v0.1.1');
	assert.equal(taggedPin.sourceCommit, distCommit,
		"the tag's pin must still name the dist commit");
	assert.equal(taggedPin.wasmBytes, taggedWasm.length);
	assert.equal(taggedPin.wasmSha256, createHash('sha256').update(taggedWasm).digest('hex'),
		"the pin in the tag's tree must hash the wasm in the same tree");

	// A release leaves nothing behind, and it never pushes.
	assert.equal(git(s.work, ['status', '--porcelain']).trim(), '',
		'the release left the tree dirty');
	assert.equal(git(s.dir, ['-C', s.origin, 'for-each-ref']).trim(), '',
		'the release pushed: the origin gained a ref');

	// The website is a separate lane: printed, never run.
	assert.match(r.stdout, /does NOT run these/);
	assert.match(r.stdout, /apps\/store\/static\/leafos-core\.wasm/);
	assert.match(r.stdout, /git push origin HEAD --follow-tags/);
});

test('a second release with no new bytes tags its own pin commit', () => {
	const s = scratch();
	assert.equal(release(s.work, ['--tag', 'v0.1.1']).code, 0);

	// Same tag again: refused, because a release is a new name.
	const again = release(s.work, ['--tag', 'v0.1.1']);
	assert.notEqual(again.code, 0, 're-releasing an existing tag must refuse');
	assert.match(again.stderr, /the tag v0\.1\.1 already exists/);
	assert.match(again.stderr, /git tag -d v0\.1\.1/);

	// A new tag over unchanged bytes: step 3 states the no-op instead of
	// pretending to commit, and the tag still names the commit with the bytes.
	const before = git(s.work, ['rev-parse', 'HEAD']).trim();
	const r = release(s.work, ['--tag', 'v0.1.2']);
	assert.equal(r.code, 0, r.stderr);
	assert.match(r.stdout, /nothing to commit: HEAD [0-9a-f]{7} already holds sha256/);
	const pin = JSON.parse(git(s.work, ['show', `HEAD:${PIN_REL}`]));
	assert.equal(pin.sourceCommit, before, 'the pin must name the commit that already held the bytes');
	assert.equal(git(s.work, ['rev-parse', 'v0.1.2^{commit}']).trim(), git(s.work, ['rev-parse', 'HEAD']).trim(),
		'the new tag must name the pin commit, not the commit that already held the bytes');
	assert.equal(git(s.work, ['show', `v0.1.2:${PIN_REL}`]).includes('v0.1.2'), true,
		'the tag tree must carry the pin for THIS release');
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

	// ...and the rebuild ran FIRST: the artefact on disk is the new one, while
	// HEAD still holds the old bytes. That is the order the contract names.
	assert.equal(readFileSync(join(s.work, WASM_REL), 'utf8'), 'LEAFOS-WASM v1\n');
	assert.equal(git(s.work, ['show', `HEAD:${WASM_REL}`]).trim(), 'LEAFOS-WASM v1');
});

test('a pin derived one commit late refuses by name, and is never committed', () => {
	// The defect a human produces: publish-pin run one commit late, so
	// sourceCommit names the parent of the commit that holds the artefact.
	const s = scratch({ pinWriter: { source: "git(['rev-parse', 'HEAD^'])" } });
	bumpSource(s.work, 'v2');

	const r = release(s.work, ['--tag', 'v0.1.1']);
	assert.notEqual(r.code, 0, 'a pin that does not dereference to its bytes must refuse');
	assert.match(r.stderr, /FAILED at step 5\/6/,
		'the refusal must be at the pin step, before the pin commits');
	assert.match(r.stderr, /the pin names sourceCommit [0-9a-f]{40}, not the dist commit [0-9a-f]{40}/,
		'the refusal must name both commits');

	// The tag exists (step 4 ran), but the pin did NOT enter history.
	const tagCommit = git(s.work, ['rev-parse', 'v0.1.1^{commit}']).trim();
	assert.equal(git(s.work, ['rev-parse', 'HEAD']).trim(), tagCommit,
		'the pin commit must not exist when its sourceCommit does not hold the bytes');
	assert.match(git(s.work, ['log', '-1', '--format=%s']).trim(), /^dist: rebuild the module for v0\.1\.1/);
});

test('a pin describing bytes its sourceCommit does not hold refuses at the dereference', () => {
	// sourceCommit is right and the pin is still a lie: the manifest hashes
	// bytes that commit does not contain. Only asking git for the blob shows it.
	const s = scratch({ pinWriter: { tamper: true } });
	bumpSource(s.work, 'v2');

	const r = release(s.work, ['--tag', 'v0.1.1']);
	assert.notEqual(r.code, 0, 'a pin whose sourceCommit holds other bytes must refuse');
	assert.match(r.stderr, /FAILED at step 5\/6/);
	assert.match(r.stderr, /does not contain the bytes the pin describes/);
	assert.equal(git(s.work, ['rev-parse', 'HEAD']).trim(),
		git(s.work, ['rev-parse', 'v0.1.1^{commit}']).trim(),
		'a pin that does not dereference must never be committed');
});

test('a pin naming a tag this release did not create refuses', () => {
	const s = scratch({ pinWriter: { tag: "'v0.0.0'" } });

	const r = release(s.work, ['--tag', 'v0.1.1']);
	assert.notEqual(r.code, 0);
	assert.match(r.stderr, /FAILED at step 5\/6/);
	assert.match(r.stderr, /the pin names tag "v0\.0\.0", not v0\.1\.1/);
	assert.equal(gitOrNull(s.work, ['rev-parse', '--verify', '--quiet', 'HEAD^']), null);
});

test('a tag that does not resolve refuses instead of printing a proof it cannot derive', () => {
	// The stub drops the tag the release just made — the state a consumer is in
	// when the tag was never published, or was moved out from under the pin.
	const s = scratch({ pinWriter: { dropTag: true } });
	bumpSource(s.work, 'v2');

	const r = release(s.work, ['--tag', 'v0.1.1']);
	assert.notEqual(r.code, 0, 'a missing tag must refuse, not print "verified"');
	assert.match(r.stderr, /v0\.1\.1 dereferences to \(it does not resolve\)/,
		'the refusal must name the tag and say it does not resolve');
	assert.match(r.stderr, /fix: git tag -d v0\.1\.1/, 'the refusal must name the fixing command');
});

test('a pinned engines commit named only by an annotated tag is reachable', () => {
	const s = scratch({ gitlink: 'tag' });
	bumpSource(s.work, 'v2');

	const r = release(s.work, ['--tag', 'v0.1.1']);
	assert.equal(r.code, 0, `an annotated tag must prove reachability:\n${r.stderr}\n${r.stdout}`);
	assert.match(r.stdout, /4\. pinned kin-engines on the remote/);
});

test('a pinned engines commit that no ref on the remote carries refuses', () => {
	const s = scratch({ gitlink: 'absent' });
	bumpSource(s.work, 'v2');

	const r = release(s.work, ['--tag', 'v0.1.1']);
	assert.notEqual(r.code, 0, 'a pin whose engines commit is unreachable must refuse');
	assert.match(r.stderr, /the pinned third_party\/kin-engines commit f{40} is not reachable from any ref on/,
		'the refusal must name the commit and the remote it looked at');
	assert.match(r.stderr, new RegExp(`git ls-remote lists 1 ref\\(s\\)`));
	assert.match(r.stderr, /pushing is not done here|git -C third_party\/kin-engines push/);
});

// ── THE PUBLISHED WORKFLOW ───────────────────────────────────────────────
// The local command above is only half the contract: releases actually ship
// through release.yml. A hard gate in the script with an advisory gate here
// would still publish a red tree, so the workflow is part of this test.
test('the release workflow blocks on correctness and names the design exemption', () => {
	const yml = readFileSync(join(root, '.github', 'workflows', 'release.yml'), 'utf8');

	assert.equal((yml.match(/continue-on-error/g) ?? []).length, 0,
		'the release gate must be a hard stop: no continue-on-error anywhere');
	assert.doesNotMatch(yml, /\|\| echo "GATE FAILED/,
		'an || echo fallback would print a red gate and keep publishing');
	assert.match(yml, /LEAFOS_DESIGN_GOLDENS:\s*"1"/,
		'the design-only exemption must stay explicit');

	const gate = yml.indexOf('Run gate in design mode');
	const pin = yml.indexOf('name: Commit pin');
	const dispatch = yml.indexOf('Trigger downstream consumers');
	assert.ok(gate > 0 && gate < pin && pin < dispatch,
		`the hard gate must run before the pin commit and the dispatch (positions ${gate}, ${pin}, ${dispatch})`);
});
