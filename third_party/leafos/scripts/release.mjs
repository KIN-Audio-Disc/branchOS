// release.mjs — the REHEARSAL for a leafos release: build, pin, commit, tag, prove.
//
// ── THIS FILE DOES NOT PUBLISH. .github/workflows/release.yml DOES. ───────
// CI's clang builds the bytes that actually ship (a local build differs in
// size, measured), so the workflow is the authoritative release: it rebuilds,
// writes both pins, commits the artefact and the pins in ONE commit, tags that
// commit, runs the gate after the tag, publishes the asset (with a provenance
// attestation where the platform allows one) and dispatches the consumers.
// Keeping a second publisher here was a lie of omission: two implementations of
// one release, and only one of them ever ran against the bytes that shipped.
//
// What this command IS, then, is that workflow's mechanical spine, runnable on
// a laptop: the same steps in the same order, so every refusal can be driven and
// the order rehearsed before an immutable tag is at stake. `--dry-run` is the
// point of the file — it runs the build, both pin derivations, the digest check
// against the artefact and the determinism row, then PRINTS the git argv it would
// run and stops. A rehearsal that cannot burn a tag is cheap enough to run on
// every change to this lane; the release pipeline once took six dispatches to
// publish one release, five of them failing on one fault — a definition that
// lives in two places where one copy had drifted — and each of those cost an
// immutable tag to learn something a rehearsal prints for free.
//
// ── WHY THE ORDER IS THE ARGUMENT ────────────────────────────────────────
// A release is four commands in an order where the order IS the correctness
// argument, so the order lives in one reviewed program instead of in an
// operator's memory:
//
//   1. node scripts/build-leafos-wasm.mjs          new bytes in dist/
//   2. node scripts/publish-pin.mjs --tag vX.Y.Z    BOTH manifests for THOSE bytes
//   3. git commit                                    the wasm AND the pins, together
//   4. git tag -a vX.Y.Z                             on that commit
//
// The pin states (tag, wasmSha256, wasmBytes). It used to also state
// `sourceCommit: git rev-parse HEAD`, and that field is the entire reason this
// script used to be six steps: a manifest naming a commit cannot be committed in
// that same commit, so the artefact went in first, the pin was derived ON it,
// the pin was committed second, and — because consumers clone AT THE TAG — the
// tag was then MOVED onto the second commit. A tag that has to be moved is a tag
// that has to be force-pushed once it is published, which the workspace guard
// refuses, and rightly. The field was redundant with the tag it already carried,
// so it is gone for new pins (scripts/pin-identity.mjs derives the commit from
// the tag when someone needs it, and legacy pins keep their field and stay
// checkable).
//
// What that buys: ONE commit and ONE tag per release, no tag ever re-pointed, and
// no window in which a consumer can clone a tag whose tree holds another
// release's pin. The last of those is the defect the old step 6 existed to close.
//
// ── WHAT IT WILL NOT DO ───────────────────────────────────────────────────
// It never pushes (AGENTS.md §4: publishing is the owner's) and never touches
// the website lane — it prints both lanes' commands, after the proofs, and stops.
// It does not run the gate: two of the gate's rows derive their answer from the
// tag, so a gate run before the tag is red by construction — CI runs it after the
// tag (AGENTS.md §7), and --dry-run prints that it did NOT run it rather than
// implying coverage it does not have.
//
// Usage: node scripts/release.mjs --tag vX.Y.Z [-m <tag message>] [--dry-run]
//        node scripts/release.mjs --help
// Exit: 0 released and proved (or rehearsed) · 1 refused, naming the step and the
//       fix · 2 usage error.
import { execFileSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { existsSync, readFileSync } from 'node:fs';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';

import { verifyTagTree } from './pin-identity.mjs';

const root = fileURLToPath(new URL('..', import.meta.url));

const WASM_REL = 'dist/leafos-core.wasm';
const PIN_REL = 'dist/leafos-core.pin.json';
const GITLINK_REL = 'third_party/kin-engines';
const STEPS = 6;
// A rehearsal stops where the release would start writing history: its last step
// prints argv instead of running it, so it has one step fewer than a release.
const REHEARSAL_STEPS = 5;
const RELEASE_WORKFLOW = '.github/workflows/release.yml';

// ── THE TREE RULE ─────────────────────────────────────────────────────────
// The release's OWN FILES are tolerated and nothing else: the artefact step 1
// just rebuilt, and the two manifests step 3 writes (the host pin is DERIVED from
// the core pin, so it is a release file like the other two). Those three become
// one commit, and the tag names it, so any other dirty path would ride into a
// release nobody reviewed. scripts/publish-pin.mjs states the same three (this
// copy additionally allows an unpopulated kin-engines gitlink, which is what a
// fresh clone has); each copy is driven by its own test, so a drift is a red row
// rather than a silent difference.
const HOST_PIN_REL = 'dist/leafos-host.pin.json';
const TOLERATED = new Set([WASM_REL, PIN_REL, HOST_PIN_REL]);

// `git status --porcelain -z`: NUL-separated, root-relative paths. A rename or
// copy entry is followed by its ORIGINAL path in the next field — the other half
// of the same change, not a second change.
function treeEntries() {
	const out = git(['status', '--porcelain', '-z', '--untracked-files=normal']);
	const fields = out.split('\0');
	const entries = [];
	for (let i = 0; i < fields.length; i++) {
		const field = fields[i];
		if (!field) continue;
		const code = field.slice(0, 2);
		entries.push({ code, file: field.slice(3) });
		if (code[0] === 'R' || code[0] === 'C') i++;
	}
	return entries;
}

// ── OUTPUT ────────────────────────────────────────────────────────────────
// Every failure names the step and the command that fixes it. A message that
// only says "refusing" makes the operator read the source to find out what to
// type, which is how a refusal becomes a `--no-verify`.
let stepNo = 0;
let stepName = 'startup';
let dryRun = false;

function step(name) {
	stepNo += 1;
	stepName = name;
	console.log(`\n== ${dryRun ? 'rehearsal' : 'release'} ${stepNo}/${dryRun ? REHEARSAL_STEPS : STEPS}: ${name}`);
}

function fail(lines, fix) {
	console.error(`\nrelease: FAILED at step ${stepNo}/${dryRun ? REHEARSAL_STEPS : STEPS} (${stepName})`);
	for (const line of lines) console.error(`  ${line}`);
	if (fix) console.error(`  fix: ${fix}`);
	console.error("  Nothing was pushed: publishing is the owner's (AGENTS.md §4).");
	process.exit(1);
}

function git(args, opts = {}) {
	return execFileSync('git', args, {
		cwd: root,
		encoding: opts.encoding ?? 'utf8',
		stdio: ['ignore', 'pipe', 'pipe'],
		maxBuffer: 64 * 1024 * 1024
	});
}

function gitOrNull(args) {
	try {
		return git(args).trim();
	} catch {
		return null;
	}
}

function short(sha) {
	return String(sha).slice(0, 7);
}

function sha256(bytes) {
	return createHash('sha256').update(bytes).digest('hex');
}

// ── USAGE ─────────────────────────────────────────────────────────────────
function usage() {
	console.log(`release.mjs — the REHEARSAL for a leafos release (build, pin, commit, tag, prove).

Usage: node scripts/release.mjs --tag vX.Y.Z [-m <tag message>] [--dry-run]

  --dry-run   rehearse: build, derive BOTH pins, check them against the artefact,
              run the determinism row, PRINT the git argv, exit 0. Never commits,
              tags or pushes. This is the point of the command.

PUBLISHING HAPPENS IN CI. ${RELEASE_WORKFLOW} is the release: CI's clang
builds the bytes that ship, and that workflow commits, tags, runs the gate after
the tag, publishes the asset and dispatches the consumers. This command runs the
same steps locally so a defect costs a minute instead of an immutable tag.

A release (no --dry-run) is six steps in an order that is the argument:

  1  rebuild the artefact    node scripts/build-leafos-wasm.mjs
  2  refuse a dirty tree     anything dirty except ${WASM_REL},
                             ${PIN_REL} and ${HOST_PIN_REL} is refused, by path
  3  derive the pins         node scripts/publish-pin.mjs --tag vX.Y.Z — ONE call,
                             which writes the core pin AND the host pin derived
                             from it (it hashes the bytes step 1 wrote)
  4  commit the pair         ONE commit carrying the wasm and both manifests
  5  tag that commit         git tag -a vX.Y.Z — made once, never moved
  6  prove it                four values, re-derived from git objects:
                             · <tag>^{commit} is the commit step 4 made
                             · the tag's tree holds the pins AND the wasm
                             · that wasm hashes to the pin's wasmSha256/bytes
                             · the pinned kin-engines gitlink is on its remote

--dry-run runs steps 1-3, then the determinism row, then PRINTS steps 4-5 as git
argv. It does NOT run the gate, and says so: two gate rows derive their answer
from the tag, so the gate is tag-blocked until CI runs it after the tag
(AGENTS.md §7). It leaves the regenerated pins on disk, uncommitted, and prints
what to commit.

The pin no longer carries sourceCommit: a tag is an immutable name for a commit,
and scripts/pin-identity.mjs derives the commit from the tag when a consumer
needs it. That is what makes FOUR commands enough where the old flow needed six
and had to move the tag.

Neither mode pushes and neither edits the website: both print both lanes'
commands instead. Exit 1 names the step and the fix; exit 2 is a usage error.
`);
}

function usageError(message) {
	console.error(`release: ${message}`);
	console.error('  usage: node scripts/release.mjs --tag vX.Y.Z [-m <tag message>] [--dry-run]');
	console.error('  (node scripts/release.mjs --help prints the steps)');
	process.exit(2);
}

// ── THE RELEASE ───────────────────────────────────────────────────────────
function main() {
	let tag;
	let note;
	const argv = process.argv.slice(2);
	for (let i = 0; i < argv.length; i++) {
		const a = argv[i];
		if (a === '--help' || a === '-h') {
			usage();
			process.exit(0);
		} else if (a === '--tag') {
			tag = argv[++i];
		} else if (a === '-m' || a === '--message') {
			note = argv[++i];
		} else if (a === '--dry-run') {
			dryRun = true;
		} else {
			usageError(`unknown argument "${a}" — this command has no skip path, only --tag, -m and --dry-run`);
		}
	}
	if (tag === undefined) usageError('--tag is required: a release is named, not derived');
	/* The SAME anchored semver ${RELEASE_WORKFLOW} enforces before it uses the tag,
	 * with its optional -suffix. Two definitions of "a valid release tag" would be
	 * the drift this lane exists to stop, and the suffix is what lets a rehearsal
	 * name itself v0.0.0-dryrun without ever looking like a publishable version. */
	if (!/^v\d+\.\d+\.\d+(-[0-9A-Za-z.-]+)?$/.test(tag ?? '')) usageError(`--tag must look like vX.Y.Z (got "${tag}")`);

	if (gitOrNull(['rev-parse', '--is-inside-work-tree']) !== 'true') {
		fail(['this is not a git working tree'], 'cd into the leafos checkout');
	}

	if (dryRun) {
		console.log('release: DRY RUN — the rehearsal for the CI release, not the release.');
		console.log(`  ${RELEASE_WORKFLOW} publishes; this runs its steps and PRINTS its git argv.`);
		console.log('  It will not commit, tag or push, and it will not run the gate (both said again at the end).');
	}

	// A release is a NEW name. Everything downstream (the tag tree, the GitHub
	// release asset, the consumer's pin) is keyed on it, so an existing tag is
	// refused before any work is done rather than after the build.
	const existingTag = gitOrNull(['rev-parse', '--verify', '--quiet', `refs/tags/${tag}`]);
	if (existingTag) {
		fail([
			`the tag ${tag} already exists (${short(existingTag)})`,
			'a release is a new name; re-tagging would move a ref other clones already hold'
		], `git tag -d ${tag}   # only if it is yours to move, then re-run`);
	}

	// ── 1/6 rebuild ────────────────────────────────────────────────────────
	step('rebuild the artefact (dist/leafos-core.wasm, pinned compiler)');
	try {
		execFileSync('node', ['scripts/build-leafos-wasm.mjs'], { cwd: root, stdio: 'inherit' });
	} catch (e) {
		fail([`node scripts/build-leafos-wasm.mjs exited ${e.status ?? '?'}`],
			'node scripts/build-leafos-wasm.mjs   # and read its own report');
	}
	if (!existsSync(join(root, WASM_REL))) {
		fail([`${WASM_REL} is not on disk after the rebuild`], 'node scripts/build-leafos-wasm.mjs');
	}
	const bytes = readFileSync(join(root, WASM_REL));
	const artifactSha = sha256(bytes);
	console.log(`   ${WASM_REL}  ${bytes.length} B  sha256 ${artifactSha}`);

	// ── 2/6 the tree rule ──────────────────────────────────────────────────
	step('refuse a tree that is not the commit the tag will name');
	let entries;
	try {
		entries = treeEntries();
	} catch (e) {
		fail([`git status --porcelain exited ${e.status ?? '?'}`], 'git status --porcelain');
	}
	/* An UNPOPULATED submodule is not a change. `git status` reports the gitlink
	 * as deleted whenever third_party/kin-engines has not been checked out, which
	 * is the normal state of a fresh clone and of CI before
	 * `git submodule update`; refusing that would make the release unrunnable from
	 * a clean clone. A POPULATED submodule pointing elsewhere is a real difference
	 * and is still refused, because its code is not the code the gitlink names. */
	const offending = entries.filter(
		(entry) => !TOLERATED.has(entry.file) && !(entry.file === GITLINK_REL && entry.code === ' D')
	);
	if (offending.length > 0) {
		fail([
			`${offending.length} path(s) differ from HEAD and the release would carry them into the tagged tree:`,
			...offending.map((entry) => `    ${entry.code} ${entry.file}`),
			`the only tolerated entries are ${WASM_REL}, ${PIN_REL} and ${HOST_PIN_REL} — the release's own files, committed together in step 4`
		], 'commit or discard those paths, then re-run this command unchanged');
	}
	const toleratedNow = entries
		.filter((entry) => TOLERATED.has(entry.file))
		.map((entry) => `${entry.code} ${entry.file}`);
	console.log(`   clean apart from: ${toleratedNow.length ? toleratedNow.join(', ') : '(nothing)'}`);

	// ── 3/6 derive the pins ─────────────────────────────────────────────────
	step(`derive the pins for ${tag} (core pin + the host pin derived from it, from the bytes step 1 wrote)`);
	/* ONE call writes BOTH pins (scripts/publish-pin.mjs), because the host pin is
	 * derived from the core pin and inherits its tag: a second command here is how
	 * the core pin once moved while the host pin kept naming the previous release. */
	try {
		execFileSync('node', ['scripts/publish-pin.mjs', '--tag', tag], { cwd: root, stdio: 'inherit' });
	} catch (e) {
		fail([`node scripts/publish-pin.mjs --tag ${tag} exited ${e.status ?? '?'}`],
			`node scripts/publish-pin.mjs --tag ${tag}   # read its own refusal`);
	}
	let pin;
	try {
		pin = JSON.parse(readFileSync(join(root, PIN_REL), 'utf8'));
	} catch (e) {
		fail([`${PIN_REL} is not readable JSON after publish-pin: ${e.message}`],
			`node scripts/publish-pin.mjs --tag ${tag}`);
	}
	if (pin.tag !== tag) {
		fail([`the pin names tag ${JSON.stringify(pin.tag)}, not ${tag}`],
			`node scripts/publish-pin.mjs --tag ${tag}`);
	}
	if (pin.sourceCommit !== undefined) {
		// Not a warning: a NEW pin must not carry the field, because carrying it
		// is what forced the two-commit dance this release is retiring. A legacy
		// re-derivation passes --source-commit explicitly and does not come here.
		fail([
			`the pin carries sourceCommit ${pin.sourceCommit}; a new pin states (tag, digest) and derives the commit`,
			'this release writes exactly what step 3 produced'
		], `node scripts/publish-pin.mjs --tag ${tag}   # without --source-commit`);
	}
	const pinCheck = verifyTagTree(pin, bytes, tag);
	if (!pinCheck.ok) {
		fail([pinCheck.why], `node scripts/publish-pin.mjs --tag ${tag}`);
	}
	console.log(`   pin tag ${pin.tag} · ${pin.wasmBytes} B · sha256 ${pin.wasmSha256}`);

	/* The host pin is the SECOND half of the pair, and the release must not go on
	 * without it: a commit that carried the artefact and the core pin while the
	 * host pin on disk named the previous release is the defect this lane was
	 * fixed for. Asserted as a value here, not trusted to the writer's prose. */
	let hostPin;
	try {
		hostPin = JSON.parse(readFileSync(join(root, HOST_PIN_REL), 'utf8'));
	} catch (e) {
		fail([
			`${HOST_PIN_REL} is not readable JSON after publish-pin: ${e.message}`,
			'publish-pin is supposed to write BOTH pins in one call; a core pin alone is half a release'
		], `node scripts/publish-pin.mjs --tag ${tag}   # read its own refusal`);
	}
	if (hostPin.tag !== tag) {
		fail([
			`the host pin names tag ${JSON.stringify(hostPin.tag)}, not ${tag}`,
			'it inherits the core pin\'s tag, so a mismatch means it was not re-derived for this release'
		], `node scripts/publish-pin.mjs --tag ${tag}   # it writes both pins`);
	}
	console.log(`   host pin tag ${hostPin.tag} · ${HOST_PIN_REL} (tag inherited from the core pin)`);

	if (dryRun) {
		step('rehearse the release determinism row (node --test tests/release/leafos-wasm.test.mjs)');
		try {
			execFileSync('node', ['--test', 'tests/release/leafos-wasm.test.mjs'], { cwd: root, stdio: 'inherit' });
		} catch (e) {
			fail([`node --test tests/release/leafos-wasm.test.mjs exited ${e.status ?? '?'}`],
				'node --test tests/release/leafos-wasm.test.mjs   # and read the failing row');
		}
		step('print the git argv this release would run — and stop');
		rehearse({ tag, note, bytes, artifactSha, pin, hostPin });
		process.exit(0);
	}

	// ── 4/6 commit the pair ────────────────────────────────────────────────
	step('commit the artefact AND its manifest — one commit, which the tag will name');
	/* Re-read the tree: step 3 just WROTE the manifest, so the walk taken at
	 * step 2 cannot see it. Asking the tree as it is now is the difference
	 * between committing the pair and tagging a commit that has no pin in it. */
	const afterPin = treeEntries();
	const pairDirty = afterPin.some((entry) => TOLERATED.has(entry.file) && entry.code !== ' D');
	let releaseCommit;
	if (!pairDirty) {
		// Not a skip: the bytes in HEAD ARE these bytes and the pin in HEAD is
		// this pin, so HEAD is the commit to tag. Said as a value, never silently.
		releaseCommit = git(['rev-parse', 'HEAD']).trim();
		console.log(`   nothing to commit: HEAD ${short(releaseCommit)} already holds this pair`);
	} else {
		/* Stage exactly the pair entries that are dirty: a second release over
		 * unchanged bytes has a new manifest and the same artefact, and demanding
		 * both would refuse a legitimate re-tag. */
		const dirty = afterPin
			.filter((entry) => TOLERATED.has(entry.file) && entry.code !== ' D')
			.map((entry) => entry.file);
		git(['add', '--', ...dirty]);
		const staged = git(['diff', '--cached', '--name-only']).trim().split('\n').filter(Boolean).sort();
		const want = [...dirty].sort();
		if (staged.length !== want.length || staged.some((f, i) => f !== want[i])) {
			fail([`the staged set is ${JSON.stringify(staged)}, not exactly ${JSON.stringify(want)}`],
				'git restore --staged <paths>   # then re-run this command');
		}
		commit(releaseMessage({ tag, bytes, artifactSha, pin }), 'git status');
		releaseCommit = git(['rev-parse', 'HEAD']).trim();
	}
	console.log(`   release commit ${short(releaseCommit)}`);

	// ── 5/6 tag it ─────────────────────────────────────────────────────────
	step(`tag that commit (${tag} -> ${short(releaseCommit)}), once`);
	const body = note ?? tagBody({ tag, bytes, artifactSha });
	try {
		git(['tag', '-a', tag, releaseCommit, '-m', body]);
	} catch (e) {
		fail([`git tag -a ${tag} ${short(releaseCommit)} exited ${e.status ?? '?'}: ${String(e.stderr ?? e.message).trim()}`],
			`git tag -a ${tag} ${short(releaseCommit)} -m "<release note>"   # needs a commit user and no signing prompt`);
	}
	const tagged = gitOrNull(['rev-parse', `refs/tags/${tag}^{commit}`]);
	if (tagged !== releaseCommit) {
		fail([`${tag} dereferences to ${tagged ?? '(nothing)'}, not ${short(releaseCommit)}`],
			`git tag -d ${tag}   # then re-run`);
	}
	console.log(`   ${tag} -> ${short(tagged)} (annotated, immutable)`);

	// ── 6/6 prove, from git objects ────────────────────────────────────────
	step('prove the tag tree, the bytes and the pin');
	const proofs = proveTag({ tag, releaseCommit, bytes, artifactSha, pin });

	console.log('\n  THE PROOFS (values, read back from the tag, not from this process):');
	for (const proof of proofs) console.log(`    ${proof.name}\n      ${proof.value}`);

	// ── THE TWO PUBLISHING LANES, PRINTED AND NOT RUN ──────────────────────
	console.log('\n  GITHUB (what makes this distributable — run when publishing):');
	console.log(`    git push origin HEAD --follow-tags                # the tag is the release name`);
	console.log(`    gh release create ${tag} ${WASM_REL} ${PIN_REL} ${HOST_PIN_REL} \\`);
	console.log(`        --title "${tag}" --notes "<release note>"      # the assets ARE the release`);
	console.log('    # .github/workflows/release.yml does the same on a dispatch, and adds');
	console.log('    #   actions/attest-build-provenance, so a consumer can run');
	console.log('    #   `gh attestation verify leafos-core.wasm --repo two1zero3/leafos`.');
	console.log('    # Consumers fetch by (tag, sha256) — WEBSITE does it in');
	console.log('    #   scripts/fetch-leafos.mjs and keeps only the pin in git.');
	console.log('\n  WEBSITE (a separate lane — this command does NOT run these):');
	console.log('    WEBSITE=${WEBSITE:-$HOME/Desktop/WEBSITE}');
	console.log(`    cp ${WASM_REL}      "$WEBSITE/apps/store/static/leafos-core.wasm"`);
	console.log(`    cp ${PIN_REL}  "$WEBSITE/apps/store/static/leafos-core.pin.json"`);
	console.log(`    ( cd "$WEBSITE" && node scripts/check-device-pin.mjs --tag ${tag} && pnpm test )`);
	console.log(`\nrelease: done — ${tag} -> ${short(releaseCommit)}, one commit, nothing moved, nothing pushed.`);
}

// ── THE TWO HISTORY-WRITING PAYLOADS, SHARED BY BOTH MODES ────────────────
// Shared so the rehearsal PRINTS the message the release would COMMIT, not a
// paraphrase of it: a printed argv that differs from the real one is a rehearsal
// of something else.
function releaseMessage({ tag, bytes, artifactSha, pin }) {
	return [
		`release: ${tag}`,
		'',
		`Artefact: ${bytes.length} B / sha256 ${artifactSha}`,
		`Pin: tag ${tag}, ${Object.keys(pin.exports ?? {}).length || (pin.exports ?? []).length} exports, ${Object.keys(pin.goldens ?? {}).length} goldens`,
		'',
		'The wasm and its manifests are ONE commit so the tag can name both: the pin',
		'states (tag, digest) and the commit is derived from the tag, which is what',
		'replaces the old dist-commit/pin-commit/tag-move sequence.'
	];
}

function tagBody({ tag, bytes, artifactSha }) {
	return [
		`${tag}: artefact ${bytes.length} B / sha256 ${artifactSha}`,
		'',
		'Tagged by scripts/release.mjs on the commit that holds BOTH the wasm and',
		'the pins that describe it. This tag is not moved afterwards: the pin derives',
		'the commit from it, not the other way round.'
	].join('\n');
}

// A shell-shaped rendering of one argv, so the printed line can be copied into a
// terminal and is the same line the script would have run.
function shellArg(value) {
	return /^[A-Za-z0-9_@%+=:,./-]+$/.test(value) ? value : `'${String(value).replace(/'/g, `'\\''`)}'`;
}
const shellArgv = (argv) => argv.map(shellArg).join(' ');

/* ── THE REHEARSAL'S OUTPUT ────────────────────────────────────────────────
 * Called with the pins already derived and checked, it prints the half of the
 * release that writes history instead of writing it. Two rules it follows:
 *   1. it PRINTS the argv the script would run, built from the same values, so a
 *      rehearsal cannot quietly pass while the release would fail;
 *   2. it states what it did NOT verify — the gate is tag-blocked, so claiming
 *      it was covered would be worse than not running it. */
function rehearse({ tag, note, bytes, artifactSha, pin, hostPin }) {
	const entries = treeEntries();
	const dirty = entries
		.filter((entry) => TOLERATED.has(entry.file) && entry.code !== ' D')
		.map((entry) => entry.file);
	const message = releaseMessage({ tag, bytes, artifactSha, pin });
	const body = note ?? tagBody({ tag, bytes, artifactSha });

	console.log(`   the pins ARE these bytes: ${WASM_REL} ${bytes.length} B / sha256 ${artifactSha}`);
	console.log(`\n  THE FILES THIS RELEASE WOULD PUBLISH (the GitHub release assets):`);
	console.log(`    ${WASM_REL}  ${bytes.length} B / sha256 ${artifactSha}`);
	console.log(`    ${PIN_REL}  tag ${pin.tag} · ${pin.wasmBytes} B / sha256 ${pin.wasmSha256}`);
	console.log(`    ${HOST_PIN_REL}  tag ${hostPin.tag} (inherited from the core pin)`);

	console.log('\n  THE GIT ARGV IT WOULD RUN, IN ORDER (printed, not run):');
	if (dirty.length === 0) {
		console.log(`    (nothing to commit: HEAD ${short(git(['rev-parse', 'HEAD']).trim())} already holds this pair, so the tag would name HEAD)`);
	} else {
		console.log(`    ${shellArgv(['git', 'add', '--', ...dirty])}`);
		console.log(`    ${shellArgv(['git', 'commit', ...message.flatMap((line) => ['-m', line])])}`);
	}
	console.log(`    git tag -a ${tag} <the commit the line above makes> -m ${shellArg(body)}`);
	console.log('    # the release resolves that target as `git rev-parse HEAD` after its commit');
	console.log('    git push origin HEAD --follow-tags    # the tag is the release name — the OWNER runs this');
	console.log(`    gh release create ${tag} ${WASM_REL} ${PIN_REL} ${HOST_PIN_REL} \\`);
	console.log(`        --repo two1zero3/leafos --target <that commit> --title "${tag}" --notes "<release note>"`);

	console.log('\n  WHAT THIS REHEARSAL DID NOT VERIFY — read this before trusting the run:');
	console.log(`    The gate (./scripts/gate.sh) was NOT run, and that is deliberate: it is tag-blocked.`);
	console.log(`    tests/leafos-pin.test.mjs derives the released commit from the pin's tag`);
	console.log(`    (git rev-parse ${tag}^{commit}), and ${tag} does not exist until the release`);
	console.log('    creates it — so a pre-tag gate is red by construction. CI is where the gate runs,');
	console.log(`    AFTER the tag: ${RELEASE_WORKFLOW}.`);
	console.log('    Also unproven here, for the same reason: the tagged tree (nothing was tagged),');
	console.log('    the published asset (gh release create was printed), and the two off-tree rows');
	console.log('    (the provenance attestation, where the platform allows one, and the consumer dispatch)');
	console.log('    that only the workflow performs.');

	console.log('\n  THE TREE, NOW — the state this rehearsal leaves behind:');
	console.log(`    REGENERATED, UNCOMMITTED: ${dirty.length ? dirty.join(', ') : '(nothing — the pins and bytes already match HEAD)'}`);
	console.log('    Nothing was staged, committed, tagged or pushed: the index, `git tag -l` and HEAD');
	console.log('    are exactly as this rehearsal found them. There is no half-tagged state to undo.');
	if (dirty.length) {
		console.log(`    to keep them:  git add -- ${dirty.join(' ')}`);
		console.log(`    to drop them:  git checkout -- ${dirty.join(' ')}   (all three are derived; the`);
		console.log('                   release, or this rehearsal, rewrites them)');
	}
	console.log(`\nrehearsal: done — ${tag} rehearsed up to the point where the release writes history.`);
	console.log(`  ${RELEASE_WORKFLOW} is what publishes; nothing was committed, tagged or pushed.`);
}

function commit(messageLines, fix) {
	const args = [];
	for (const line of messageLines) args.push('-m', line);
	try {
		git(['commit', ...args]);
	} catch (e) {
		fail([`git commit exited ${e.status ?? '?'}: ${String(e.stderr ?? e.message).trim()}`], fix);
	}
}

/* The consumer contract, asserted against the tag's OWN tree: this is what a
 * clone at the tag sees, and the only thing that can catch a tag pointing at a
 * commit whose tree holds a different release's pin. */
function proveTag({ tag, releaseCommit, bytes, artifactSha, pin }) {
	const ref = `refs/tags/${tag}`;
	const proofs = [];

	proofs.push({
		name: '1. the tag names the released commit',
		value: `${tag}^{commit} = ${releaseCommit}`
	});

	let taggedPin;
	let taggedWasm;
	try {
		taggedPin = JSON.parse(git(['cat-file', 'blob', `${ref}:${PIN_REL}`], { encoding: 'utf8' }));
	} catch (e) {
		fail([`${ref}:${PIN_REL} is not readable JSON (${String(e.stderr ?? e.message).trim()})`],
			`git cat-file blob ${ref}:${PIN_REL}`);
	}
	try {
		taggedWasm = git(['cat-file', 'blob', `${ref}:${WASM_REL}`], { encoding: 'buffer' });
	} catch (e) {
		fail([`${ref}:${WASM_REL} does not exist (${String(e.stderr ?? e.message).trim()})`],
			`git cat-file -t ${ref}:${WASM_REL}`);
	}

	const inTree = verifyTagTree(taggedPin, taggedWasm, tag);
	if (!inTree.ok) {
		fail([inTree.why], `git show ${ref}:${PIN_REL}`);
	}
	proofs.push({
		name: '2. the tag tree holds a pin and the wasm it hashes',
		value: `${tag} -> ${PIN_REL} (tag ${taggedPin.tag}) + ${WASM_REL} ${taggedWasm.length} B / sha256 ${inTree.sha}`
	});

	if (taggedWasm.length !== bytes.length || sha256(taggedWasm) !== artifactSha) {
		fail([
			'the tagged bytes and the rebuilt artefact disagree',
			`${artifactSha} / ${bytes.length} B (disk) vs ${sha256(taggedWasm)} / ${taggedWasm.length} B (tag)`
		], 'node scripts/build-leafos-wasm.mjs   # then re-run the release');
	}
	proofs.push({
		name: '3. the artefact on disk is the tagged artefact',
		value: `${WASM_REL} -> ${bytes.length} B / sha256 ${artifactSha}`
	});

	if (taggedPin.wasmSha256 !== pin.wasmSha256) {
		fail(['the on-disk pin is not the pin in the tag tree'], `git show ${ref}:${PIN_REL}`);
	}
	if (taggedPin.sourceCommit !== undefined) {
		fail([
			`the pinned manifest carries sourceCommit ${taggedPin.sourceCommit}`,
			'a new pin derives the commit from its tag; carrying the field reintroduces the two-commit release'
		], `node scripts/publish-pin.mjs --tag ${tag}   # without --source-commit`);
	}

	// The engine the artefact was built against. A gitlink that only exists on
	// this machine cannot be cloned, so it is checked against the ENGINE's remote
	// — read from .gitmodules, because `origin` is leafos and knows nothing about
	// it. This is the one proof in this script that leaves the repository, and it
	// is read-only.
	const gitlink = gitOrNull(['rev-parse', `refs/tags/${tag}:${GITLINK_REL}`]);
	if (!gitlink) {
		fail([`${tag}'s tree has no ${GITLINK_REL} gitlink`], `git ls-tree ${tag} ${GITLINK_REL}`);
	}
	const gitmodulesPath = join(root, '.gitmodules');
	if (!existsSync(gitmodulesPath)) {
		fail(['.gitmodules is missing, so the pinned engine has no remote to check'],
			'git submodule add <url> third_party/kin-engines');
	}
	const gitmodules = readFileSync(gitmodulesPath, 'utf8');
	const urlMatch = new RegExp(
		`\\[submodule "[^"]+"\\]\\s*\\n\\s*path = ${GITLINK_REL.replace(/[/.]/g, '\\$&')}\\s*\\n\\s*url = (\\S+)`
	).exec(gitmodules);
	if (!urlMatch) {
		fail([`.gitmodules has no url for ${GITLINK_REL}`], `git config -f .gitmodules submodule.${GITLINK_REL}.url <url>`);
	}
	const engineUrl = urlMatch[1];
	let remotes;
	try {
		remotes = git(['ls-remote', '--heads', '--tags', engineUrl]).split('\n');
	} catch (e) {
		fail([`git ls-remote ${engineUrl} exited ${e.status ?? '?'}; the pinned engine cannot be shown to exist`],
			'check network access and the .gitmodules url, then re-run');
	}
	const refs = remotes.filter((line) => line.startsWith(gitlink));
	if (refs.length === 0) {
		fail([
			`the pinned kin-engines commit ${gitlink} is not on ${engineUrl}`,
			'a tag whose gitlink exists only locally cannot be cloned'
		], `cd ${GITLINK_REL} && git push origin HEAD   # then re-run`);
	}
	proofs.push({
		name: '4. the pinned engine commit is on its remote',
		value: `${short(gitlink)} (${refs.length} ref(s): ${refs.map((l) => l.split('\t')[1]).slice(0, 2).join(', ')})`
	});

	return proofs;
}

main();
