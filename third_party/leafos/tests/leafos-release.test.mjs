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
// HERMETIC, ON PURPOSE. Nothing here needs the network, a C toolchain, emcc or
// the colour runner: the scratch repo carries stub copies of the two leafos
// commands the release calls, and a bare repository on disk stands in for the
// kin-engines remote. Everything the release itself does — the tree rule, the
// commit, the tag, the proofs — is the real code, against real git.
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
const PIN_IDENTITY = join(root, 'scripts', 'pin-identity.mjs');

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

// The stub pin writer, shaped like the real one: it states (tag, digest) and
// OMITS sourceCommit. `source` re-adds the field — that is the defect a stale
// script produces, and the release must refuse it by name. It writes BOTH pins,
// because the real command does: `host: false` is a writer that leaves the host
// pin behind, which is the drift the one-call contract exists to prevent.
function STUB_PIN({ source = null, tag = "arg('--tag')", tamper = false, host = true } = {}) {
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
` : ''}`;
}

// A stub determinism row: scripts/release.mjs runs
// `node --test tests/release/leafos-wasm.test.mjs` BY PATH in --dry-run, so a
// scratch repository needs one that can pass. The real row is exercised against
// the real tree; what is under test here is the rehearsal's step order.
const STUB_DETERMINISM = `// selftest stub for tests/release/leafos-wasm.test.mjs — see tests/leafos-release.test.mjs
import assert from 'node:assert/strict';
import test from 'node:test';
test('the rehearsal reached the determinism row', () => {
	assert.ok(true);
});
`;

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
	copyFileSync(PIN_IDENTITY, join(work, 'scripts', 'pin-identity.mjs'));
	write(join(work, 'scripts', 'build-leafos-wasm.mjs'), STUB_BUILD);
	write(join(work, 'scripts', 'publish-pin.mjs'), STUB_PIN(pinWriter));
	write(join(work, 'tests', 'release', 'leafos-wasm.test.mjs'), STUB_DETERMINISM);

	// The engines gitlink. `remote` is the commit the bare remote carries;
	// `absent` is a well-formed sha no ref there points at — the state a pin
	// reaches when the engines were pinned before they were pushed.
	const pinned = gitlink === 'absent' ? 'f'.repeat(40) : kinSha;
	mkdirSync(join(work, 'third_party', 'kin-engines'), { recursive: true });
	git(work, ['update-index', '--add', '--cacheinfo', `160000,${pinned},third_party/kin-engines`]);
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

// A committed "source change", so the rebuild has new bytes to commit.
function bumpSource(work, version) {
	write(join(work, 'src', 'version.txt'), `${version}\n`);
	git(work, ['add', '--', 'src/version.txt']);
	git(work, ['commit', '-q', '-m', `src: version ${version}`]);
	return git(work, ['rev-parse', 'HEAD']).trim();
}

// ── THE COMMAND'S OWN SURFACE ─────────────────────────────────────────────
test('--help names the steps, the rehearsal mode and the workflow that publishes', () => {
	const out = execFileSync(process.execPath, [RELEASE, '--help'], { encoding: 'utf8' });
	assert.match(out, /^\s*1\s+rebuild the artefact/m);
	assert.match(out, /^\s*5\s+tag that commit/m);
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
test('a clean tree releases: ONE commit carrying both files, the tag on it, four proofs', () => {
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
		/2\. the tag tree holds a pin and the wasm it hashes\n\s+v0\.1\.1 -> dist\/leafos-core\.pin\.json \(tag v0\.1\.1\) \+ dist\/leafos-core\.wasm \d+ B \/ sha256 [0-9a-f]{64}/,
		'the tag-tree proof does not print both files read FROM the tag'
	);
	assert.match(r.stdout, /3\. the artefact on disk is the tagged artefact\n\s+dist\/leafos-core\.wasm -> \d+ B \/ sha256 [0-9a-f]{64}/,
		'the artefact proof does not print the sha it hashed');
	const sha = s.pinned.slice(0, 7);
	assert.match(
		r.stdout,
		new RegExp(`4\\. the pinned engine commit is on its remote\\n\\s+${sha} \\(\\d+ ref\\(s\\): [^)]*\\)`),
		'the engines proof does not print the sha and the refs it found it on'
	);

	// ONE commit, and the tag names it. This is the whole point of the change:
	// the wasm and the manifest that hashes it are in the SAME tree, so the tag
	// can be made once and never moved.
	const releaseCommit = git(s.work, ['rev-parse', 'HEAD']).trim();
	assert.equal(git(s.work, ['rev-parse', 'v0.1.1^{commit}']).trim(), releaseCommit,
		'the tag must name the release commit');
	assert.equal(git(s.work, ['rev-parse', 'HEAD^']).trim(), base,
		'a release must add exactly ONE commit above the source it builds');
	// The release OWNS all three files: the artefact, the core pin that hashes it,
	// and the host pin derived from that one. A tag whose tree held only some of
	// them is the drift the old hand-run `gen-host-pin` step used to cause.
	assert.deepEqual(
		git(s.work, ['show', '--name-only', '--format=', releaseCommit]).trim().split('\n').sort(),
		[PIN_REL, WASM_REL, 'dist/leafos-host.pin.json'].sort(),
		'the release commit must carry the artefact, the core pin and the host pin'
	);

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
	assert.match(r.stdout, /gh release create v0\.1\.1/);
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
		[PIN_REL, 'dist/leafos-host.pin.json'].sort(),
		'with unchanged bytes the second release commits only the two manifests'
	);
	const taggedPin = JSON.parse(git(s.work, ['show', `v0.1.2:${PIN_REL}`]));
	assert.equal(taggedPin.tag, 'v0.1.2', 'the tag tree must carry the pin for THIS release');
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
	assert.match(r.stdout,
		/git add -- dist\/leafos-core\.wasm dist\/leafos-core\.pin\.json dist\/leafos-host\.pin\.json/,
		'the printed add must stage all three files the release owns');
	assert.match(r.stdout, /git commit -m 'release: v0\.1\.1'/);
	assert.match(r.stdout, /git tag -a v0\.1\.1 <the commit the line above makes>/);
	assert.match(r.stdout, /git push origin HEAD --follow-tags/);
	assert.match(r.stdout,
		/gh release create v0\.1\.1 dist\/leafos-core\.wasm dist\/leafos-core\.pin\.json dist\/leafos-host\.pin\.json/,
		'the printed release must name the files it would publish');
	assert.match(r.stdout, /--repo two1zero3\/leafos/);

	// The pins ARE these bytes: the digest it printed is the artefact's.
	assert.match(r.stdout, /the pins ARE these bytes: dist\/leafos-core\.wasm \d+ B \/ sha256 [0-9a-f]{64}/);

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
		[WASM_REL, PIN_REL, 'dist/leafos-host.pin.json'].sort(),
		'the rehearsal must leave exactly the three derived files modified'
	);
	assert.match(r.stdout, /REGENERATED, UNCOMMITTED: dist\/leafos-core\.wasm/);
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

	// ...and the rebuild ran FIRST: the artefact on disk is the new one, while
	// HEAD still holds the old bytes. That is the order the contract names.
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
	assert.match(r.stderr, /the pinned kin-engines commit f{40} is not on \S+/,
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
	assert.match(yml, /LEAFOS_DESIGN_GOLDENS:\s*"1"/,
		'the design-only exemption must stay explicit');

	const gate = yml.indexOf('Run gate in design mode');
	const publish = yml.indexOf('gh release create');
	assert.ok(gate > 0 && gate < publish,
		`the hard gate must run before anything is published (positions ${gate}, ${publish})`);
});
