#!/usr/bin/env node
// release.mjs — one leafos release: six steps, in the order that works, each
// one REFUSING rather than reporting green over something it cannot prove.
//
// ── WHY THIS EXISTS ───────────────────────────────────────────────────────
// A release is four hand-typed commands in a specific order, and every one of
// them is a step where the order is the whole correctness argument:
//
//   1. node scripts/build-leafos-wasm.mjs        (new bytes in dist/)
//   2. git add dist/leafos-core.wasm && git commit
//   3. git tag vX.Y.Z                           (temporary, on the dist commit)
//   4. node scripts/publish-pin.mjs --tag vX.Y.Z
//   5. git add dist/leafos-core.pin.json && git commit
//   6. git tag -f -a vX.Y.Z <pin commit>        (the tag consumers actually clone)
//
// Typing them by hand failed in a way no test could see: `publish-pin.mjs`
// derives `sourceCommit` from `git rev-parse HEAD`, so run one commit too late
// or from a dirty tree it stamps a pin for bytes no commit contains — and the
// pin is the ONLY thing the consumer (the website) checks, so the first
// evidence of the mistake is a rejected pin on the other side of the wire.
// `tests/leafos-pin.test.mjs` now dereferences `sourceCommit`, which makes that
// mistake red HERE, and this command is what makes the red unreachable.
//
// ── THE ORDER, AND WHY EACH EDGE IS THE WAY IT IS ─────────────────────────
// The rebuild is FIRST because the bytes it writes are what steps 3-6 describe;
// running the tree check before the rebuild would validate a tree that is about
// to change. The tree check is SECOND and tolerates exactly the two files this
// command owns — the artefact it just wrote and the pin it is about to
// re-derive — and nothing else, so an unrelated edit cannot ride into the dist
// commit. The dist commit is THIRD, and the pin is derived ON it in step 5:
// `publish-pin.mjs` stamps `sourceCommit` from `rev-parse HEAD`, so deriving it
// one commit later names bytes no commit contains — which is the defect the
// dereference proof catches. The tag made in step 4 is only a local NAME for
// that in-flight release; it is moved to the pin commit in step 6, while it is
// still unpublished, because consumers clone AT THE TAG and must read a pin
// that hashes the wasm in that same tree. The pin commit carries only the pin,
// so sourceCommit still names the dist commit (the tag's parent) and the two
// remain separable in `git log`. `check-release-tag.mjs` proves the published
// ref, not this working tree.
//
// ── WHAT IT WILL NOT DO ───────────────────────────────────────────────────
// It never pushes (AGENTS.md §4: publishing is the owner's), and it never
// touches the website lane — it PRINTS the copy commands, after the four
// proofs, and stops. It also does not run the gate: the pin commit does not
// exist until step 6, so the gate cannot be green before the release ends
// (AGENTS.md §7). Run it after, over what the release committed.
//
// Usage: node scripts/release.mjs --tag vX.Y.Z [-m <tag message>]
//        node scripts/release.mjs --help
// Exit: 0 released and proved · 1 refused, with the step and the fix named ·
//       2 usage error.
import { execFileSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { existsSync, readFileSync } from 'node:fs';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';

const root = fileURLToPath(new URL('..', import.meta.url));

const WASM_REL = 'dist/leafos-core.wasm';
const PIN_REL = 'dist/leafos-core.pin.json';
const GITLINK_REL = 'third_party/kin-engines';

// ── THE TREE RULE ─────────────────────────────────────────────────────────
// Stated twice on purpose: here and in scripts/publish-pin.mjs. It cannot be
// imported from there (that script executes on import — it writes the pin), and
// a third file for ~20 lines would owe its own place in the tree. The two
// allowed sets are DIFFERENT and that is the point:
//
//   publish-pin  tolerates {dist/leafos-core.pin.json} — the file it writes
//   release      tolerates {dist/leafos-core.wasm, dist/leafos-core.pin.json} —
//                step 1 has just rebuilt the artefact, and step 3 is the commit
//                that makes it part of a commit, so a clean tree here would be
//                a release that rebuilds nothing
//
// Each copy is driven by its own test (tests/leafos-pin.test.mjs and
// tests/leafos-release.test.mjs), so a drift between them is a red row rather
// than a silent difference.

// `git status --porcelain -z`: NUL-separated, root-relative paths. A rename or
// copy entry is followed by its ORIGINAL path in the next field, which is not a
// second change — it is the other half of the same one.
function treeEntries(repo) {
	const out = execFileSync('git', ['status', '--porcelain', '-z', '--untracked-files=normal'], {
		cwd: repo,
		encoding: 'utf8',
		stdio: ['ignore', 'pipe', 'pipe'],
		maxBuffer: 16 * 1024 * 1024
	});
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

function step(name) {
	stepNo += 1;
	stepName = name;
	console.log(`\n== release ${stepNo}/6: ${name}`);
}

function fail(lines, fix) {
	console.error(`\nrelease: FAILED at step ${stepNo}/6 (${stepName})`);
	for (const line of lines) console.error(`  ${line}`);
	if (fix) console.error(`  fix: ${fix}`);
	console.error('  Nothing was pushed: publishing is the owner\'s (AGENTS.md §4).');
	process.exit(1);
}

// ── GIT, AND THE RULE THAT A SILENT `null` IS NOT A PASS ───────────────────
// `gitOrNull` exists for the questions where absence is an answer ("does this
// tag exist?"). Every question where absence is a FAILURE uses `git`, which
// throws and is turned into a named refusal — a swallowed error is how a check
// becomes decorative.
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
	console.log(`release.mjs — one leafos release, six steps, each refusing rather than guessing.

Usage: node scripts/release.mjs --tag vX.Y.Z [-m <tag message>]

  1  rebuild the artefact    node scripts/build-leafos-wasm.mjs
  2  refuse a dirty tree     anything dirty except ${WASM_REL} and
                             ${PIN_REL} is refused, by path
  3  commit the artefact     the dist commit the pin will name
  4  tag the artefact commit FIRST — a tag made after the pin commit would name
                             the pin commit, not the bytes
  5  derive the pin          node scripts/publish-pin.mjs --tag vX.Y.Z, run ON
                             the dist commit (it reads \`git rev-parse HEAD\`)
  6  commit the pin alone    so a pin commit never carries artefact bytes

Then it PRINTS four proofs as values, not as a claim:
  · <tag>^{commit} == the dist commit
  · the pin's sourceCommit:<wasm> hashes to the pin's wasmSha256 / wasmBytes
  · ${WASM_REL} on disk hashes to the same wasmSha256 / wasmBytes
  · the pinned kin-engines gitlink is on its REMOTE (git ls-remote)

It never pushes and never edits the website: it prints the website lane's copy
commands instead. Exit 1 names the step and the fix; exit 2 is a usage error.
`);
}

function usageError(message) {
	console.error(`release: ${message}`);
	console.error('  usage: node scripts/release.mjs --tag vX.Y.Z [-m <tag message>]');
	console.error('  (node scripts/release.mjs --help prints the six steps)');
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
		} else {
			usageError(`unknown argument "${a}" — this command has no skip path, only --tag and -m`);
		}
	}
	if (tag === undefined) usageError('--tag is required: a release is named, not derived');
	if (!/^v\d+\.\d+\.\d+$/.test(tag ?? '')) usageError(`--tag must look like vX.Y.Z (got "${tag}")`);

	if (gitOrNull(['rev-parse', '--is-inside-work-tree']) !== 'true') {
		fail(['this is not a git working tree'], 'cd into the leafos checkout');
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
	step('refuse a tree that is not the commit it will name');
	const tolerated = new Set([WASM_REL, PIN_REL]);
	let entries;
	try {
		entries = treeEntries(root);
	} catch (e) {
		fail([`git status --porcelain exited ${e.status ?? '?'}`], 'git status --porcelain');
	}
	const offending = entries.filter((entry) => !tolerated.has(entry.file));
	if (offending.length > 0) {
		fail([
			`${offending.length} path(s) differ from HEAD and the pin would name a commit that does not hold them:`,
			...offending.map((entry) => `    ${entry.code} ${entry.file}`),
			`the only tolerated entries are ${WASM_REL} (this step just wrote it) and ${PIN_REL} (step 5 rewrites it)`
		], 'commit or discard those paths, then re-run this command unchanged');
	}
	const toleratedNow = entries.map((entry) => `${entry.code} ${entry.file}`);
	console.log(`   clean apart from: ${toleratedNow.length ? toleratedNow.join(', ') : '(nothing)'}`);

	// ── 3/6 commit the artefact ────────────────────────────────────────────
	step('commit the artefact (the dist commit the pin will name)');
	const artifactDirty = entries.some((entry) => entry.file === WASM_REL && entry.code !== ' D');
	let distCommit;
	if (!artifactDirty) {
		// Not a skip: the bytes in HEAD ARE these bytes, so HEAD is the dist
		// commit and the tag can name it. Said as a value, never as a silent pass.
		distCommit = git(['rev-parse', 'HEAD']).trim();
		console.log(`   nothing to commit: HEAD ${short(distCommit)} already holds sha256 ${artifactSha}`);
	} else {
		git(['add', '--', WASM_REL]);
		// The commit must be the artefact and nothing else. `git add -- <path>`
		// cannot stage anything else, so this is an assertion about git's
		// behaviour, not a second implementation of it — and it is cheap.
		const staged = git(['diff', '--cached', '--name-only']).trim().split('\n').filter(Boolean);
		if (staged.length !== 1 || staged[0] !== WASM_REL) {
			fail([`the staged set is ${JSON.stringify(staged)}, not just ${WASM_REL}`],
				`git restore --staged ${staged.join(' ') || '(nothing)'}   # then re-run`);
		}
		commit([
			`dist: rebuild the module for ${tag}`,
			'',
			`Artefact: ${bytes.length} B / sha256 ${artifactSha}`,
			`Written by scripts/release.mjs step 3/6. The pin is derived on THIS commit in`,
			`the next commit, so its sourceCommit is this HEAD and ${tag} names it.`
		], 'git status');
		distCommit = git(['rev-parse', 'HEAD']).trim();
	}

	// ── 4/6 name the dist commit locally; the tag is moved in step 6 ───────
	step(`name the artefact commit locally (${tag} -> ${short(distCommit)}); moved to the pin in step 6`);
	const existing = gitOrNull(['rev-parse', '--verify', '--quiet', `refs/tags/${tag}`]);
	if (existing) {
		fail([
			`the tag ${tag} already exists (${short(existing)})`,
			'a release is a new name; re-tagging would move a tag other clones already hold'
		], `git tag -d ${tag}   # only if it is yours to move, then re-run`);
	}
	commitTag(tag, note, bytes, artifactSha, distCommit);

	// ── 5/6 derive the pin, ON the dist commit ─────────────────────────────
	step(`derive the pin ON ${short(distCommit)} (publish-pin reads rev-parse HEAD)`);
	const headNow = git(['rev-parse', 'HEAD']).trim();
	if (headNow !== distCommit) {
		fail([`HEAD is ${short(headNow)} but the pin must be derived on ${short(distCommit)}`],
			`git checkout ${distCommit}   # then re-run: node scripts/publish-pin.mjs --tag ${tag}`);
	}
	try {
		execFileSync('node', ['scripts/publish-pin.mjs', '--tag', tag], { cwd: root, stdio: 'inherit' });
	} catch (e) {
		fail([`node scripts/publish-pin.mjs --tag ${tag} exited ${e.status ?? '?'}`],
			`node scripts/publish-pin.mjs --tag ${tag}   # it refuses a dirty tree; read its own message`);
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
	if (pin.sourceCommit !== distCommit) {
		fail([`the pin names sourceCommit ${pin.sourceCommit}, not the dist commit ${distCommit}`],
			`node scripts/publish-pin.mjs --tag ${tag}   # on ${short(distCommit)}`);
	}

	// The proofs that read the pin are checked BEFORE the pin is committed: a
	// pin that cannot be dereferenced must never enter history, because the
	// consumer reads the pin and nothing else.
	prove({ tag, distCommit, pin, bytes, artifactSha });

	// ── 6/6 commit the pin alone ───────────────────────────────────────────
	step('commit the pin alone');
	const pinDirty = treeEntries(root).some((entry) => entry.file === PIN_REL);
	const pinCommit = pinDirty ? commitPin(tag, distCommit, artifactSha) : git(['rev-parse', 'HEAD']).trim();
	if (!pinDirty) {
		console.log(`   nothing to commit: HEAD ${short(pinCommit)} already carries this pin`);
	}

	// ── PROOFS, AS VALUES ──────────────────────────────────────────────────
	// Read the pin from DISK again: the proofs are about the commit that was just
	// made, not about the object this process happens to hold.
	const committedPin = JSON.parse(readFileSync(join(root, PIN_REL), 'utf8'));
	const proofs = prove({ tag, distCommit, pin: committedPin, bytes, artifactSha });

	// The consumer's tag does not exist until NOW. Move the local tag off the
	// dist commit and onto the pin commit, then prove the tree it names carries
	// both files. Nothing is pushed here, so this never rewrites a published ref.
	stepName = `move ${tag} to the pin commit (${short(pinCommit)}) and prove its tree`;
	console.log(`\n== release 6/6 (continued): ${stepName}`);
	moveTag(tag, pinCommit, note, bytes, artifactSha);
	proofs.push(proveTagTree({ tag, pinCommit, distCommit, pin: committedPin, bytes, artifactSha }));

	console.log('\n  THE FIVE PROOFS (values, re-derived after the pin commit):');
	for (const proof of proofs) console.log(`    ${proof.name}\n      ${proof.value}`);

	// ── THE WEBSITE LANE, PRINTED AND NOT RUN ──────────────────────────────
	console.log('\n  WEBSITE (a separate lane — this command does NOT run these):');
	console.log('    WEBSITE=${WEBSITE:-$HOME/Desktop/WEBSITE}');
	console.log(`    cp ${WASM_REL}      "$WEBSITE/apps/store/static/leafos-core.wasm"`);
	console.log(`    cp ${PIN_REL}  "$WEBSITE/apps/store/static/leafos-core.pin.json"`);
	console.log(`    ( cd "$WEBSITE" && node scripts/check-device-pin.mjs --ref ${pinCommit} && pnpm test )`);
	console.log('\n  NOT DONE HERE — publishing is the owner\'s (AGENTS.md §4):');
	console.log(`    git log --oneline ${short(distCommit)}..HEAD   # the two dist commits, in order`);
	console.log(`    git push origin HEAD --follow-tags            # when the owner chooses to publish`);
	console.log(`\nrelease: done — ${tag} -> ${short(pinCommit)} (pin commit), pin sourceCommit ${short(distCommit)}, nothing pushed.`);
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

function commitTag(tag, note, bytes, artifactSha, distCommit) {
	const body = note ?? [
		`${tag}: artefact ${bytes.length} B / sha256 ${artifactSha}`,
		'',
		`Named by scripts/release.mjs step 4/6 on the commit that holds the bytes.`,
		'This is a temporary local name. Step 6 moves it to the pin commit, whose',
		`tree carries the pin and the bytes. The pin's sourceCommit stays ${short(distCommit)}.`,
		'Replace this note with the release note with `git tag -f -a …`'
	].join('\n');
	try {
		git(['tag', '-a', tag, distCommit, '-m', body]);
	} catch (e) {
		fail([`git tag -a ${tag} ${short(distCommit)} exited ${e.status ?? '?'}: ${String(e.stderr ?? e.message).trim()}`],
			`git tag -a ${tag} ${short(distCommit)} -m "<release note>"   # needs a commit user and no signing prompt`);
	}
	const tagged = gitOrNull(['rev-parse', `refs/tags/${tag}^{commit}`]);
	if (tagged !== distCommit) {
		fail([`${tag} dereferences to ${tagged ?? '(nothing)'}, not the dist commit ${distCommit}`],
			`git tag -d ${tag}   # then re-run`);
	}
	console.log(`   ${tag} -> ${short(tagged)} (temporary, annotated)`);
}

// The tag is moved locally, never pushed from here. `-f` is safe only because
// step 4 just created this name and nothing in this command contacts a remote;
// check-release-tag.mjs is the proof that the published ref has this shape.
function moveTag(tag, pinCommit, note, bytes, artifactSha) {
	const body = note ?? [
		`${tag}: artefact ${bytes.length} B / sha256 ${artifactSha}`,
		'',
		`Moved by scripts/release.mjs step 6/6 to the pin commit ${short(pinCommit)}.`,
		'The tag tree now holds BOTH dist/leafos-core.pin.json and the wasm it',
		'hashes, which is what every consumer clones and dereferences.',
		'Replace this note with the release note with `git tag -f -a …`'
	].join('\n');
	try {
		git(['tag', '-f', '-a', tag, pinCommit, '-m', body]);
	} catch (e) {
		fail([`git tag -f -a ${tag} ${short(pinCommit)} exited ${e.status ?? '?'}: ${String(e.stderr ?? e.message).trim()}`],
			`git tag -f -a ${tag} ${short(pinCommit)} -m "<release note>"   # local only; nothing is pushed here`);
	}
	const tagged = gitOrNull(['rev-parse', `refs/tags/${tag}^{commit}`]);
	if (tagged !== pinCommit) {
		fail([`${tag} dereferences to ${tagged ?? '(nothing)'}, not the pin commit ${pinCommit}`],
			`git tag -f -a ${tag} ${short(pinCommit)}   # then re-run`);
	}
	console.log(`   ${tag} -> ${short(tagged)} (pin commit, annotated)`);
}

// Proof 5 is the consumer's contract: read both files FROM THE TAG, not from
// HEAD or the working tree. A tag whose own tree lacks either file, or whose
// pin hashes different bytes, is the defect that used to need a manual retag.
function proveTagTree({ tag, pinCommit, distCommit, pin, bytes, artifactSha }) {
	const ref = `refs/tags/${tag}`;
	const tagged = gitOrNull(['rev-parse', '--verify', '--quiet', `${ref}^{commit}`]);
	if (tagged !== pinCommit) {
		fail([`${tag} dereferences to ${tagged ?? '(it does not resolve)'}, not the pin commit ${pinCommit}`],
			`git tag -f -a ${tag} ${short(pinCommit)}   # then re-run`);
	}
	let taggedPin;
	let taggedWasm;
	try {
		taggedPin = JSON.parse(git(['cat-file', 'blob', `${ref}:${PIN_REL}`], { encoding: 'utf8' }));
	} catch (e) {
		fail([`${ref}:${PIN_REL} is not readable JSON (${String(e.stderr ?? e.message).trim()})`],
			`git cat-file blob ${ref}:${PIN_REL}   # move the tag to the pin commit`);
	}
	try {
		taggedWasm = git(['cat-file', 'blob', `${ref}:${WASM_REL}`], { encoding: 'buffer' });
	} catch (e) {
		fail([`${ref}:${WASM_REL} does not exist (${String(e.stderr ?? e.message).trim()})`],
			`git cat-file -t ${ref}:${WASM_REL}   # move the tag to the pin commit`);
	}
	if (taggedPin.tag !== tag || taggedPin.sourceCommit !== distCommit) {
		fail([`the pin in ${tag}'s tree names tag ${JSON.stringify(taggedPin.tag)} and sourceCommit ${JSON.stringify(taggedPin.sourceCommit)}`,
			`the release names ${tag} and the dist commit ${distCommit}`],
			`node scripts/publish-pin.mjs --tag ${tag}   # on ${short(distCommit)}`);
	}
	const taggedSha = sha256(taggedWasm);
	if (taggedWasm.length !== taggedPin.wasmBytes || taggedSha !== taggedPin.wasmSha256) {
		fail([`the wasm in ${tag}'s tree is ${taggedWasm.length} B / sha256 ${taggedSha}`,
			`its pin claims            ${taggedPin.wasmBytes} B / sha256 ${taggedPin.wasmSha256}`],
			`git tag -f -a ${tag} ${short(pinCommit)}   # the tag must name the pin commit`);
	}
	if (bytes.length !== taggedWasm.length || artifactSha !== taggedSha) {
		fail(['the tag tree and the rebuilt artefact disagree', `${artifactSha} / ${bytes.length} B vs ${taggedSha} / ${taggedWasm.length} B`],
			`node scripts/build-leafos-wasm.mjs   # then re-run the release`);
	}
	// `pin` is passed in so the on-disk manifest must be the one in the tag tree.
	if (pin.wasmSha256 !== taggedPin.wasmSha256 || pin.sourceCommit !== taggedPin.sourceCommit) {
		fail(['the on-disk pin is not the pin in the tag tree'], `git show ${ref}:${PIN_REL}`);
	}
	return {
		name: '5. tag tree holds its own pin',
		value: `${tag} (${short(pinCommit)}) -> ${PIN_REL} (tag ${taggedPin.tag}, source ${short(taggedPin.sourceCommit)}) + ${WASM_REL} ${taggedWasm.length} B / sha256 ${taggedSha}`
	};
}

function commitPin(tag, distCommit, artifactSha) {
	git(['add', '--', PIN_REL]);
	const staged = git(['diff', '--cached', '--name-only']).trim().split('\n').filter(Boolean);
	if (staged.length !== 1 || staged[0] !== PIN_REL) {
		fail([`the staged set is ${JSON.stringify(staged)}, not just ${PIN_REL}`],
			`git restore --staged ${staged.join(' ') || '(nothing)'}   # then re-run`);
	}
	commit([
		`dist: re-derive the pin at the ${tag} tag`,
		'',
		`sourceCommit ${distCommit}, sha256 ${artifactSha}.`,
		'Written by scripts/release.mjs step 6/6: the pin is a commit of its own so a',
		'pin commit can never carry artefact bytes.'
	], 'git status');
	const pinCommit = git(['rev-parse', 'HEAD']).trim();
	console.log(`   committed ${short(pinCommit)} (${PIN_REL} only)`);
	return pinCommit;
}

// ── THE FOUR PROOFS ───────────────────────────────────────────────────────
// Each one is a DEREFERENCE, not a shape check, and each returns the value it
// read so the transcript carries the evidence and not an adjective. A proof
// that cannot be derived is a refusal: "could not check" and "checked" are
// different states and only one of them may print a value.
function prove({ tag, distCommit, pin, bytes, artifactSha }) {
	const proofs = [];

	// 1 — the tag names the commit that holds the bytes.
	const tagCommit = gitOrNull(['rev-parse', '--verify', '--quiet', `refs/tags/${tag}^{commit}`]);
	if (tagCommit !== distCommit) {
		fail([
			`${tag} dereferences to ${tagCommit ?? '(it does not resolve)'}, the dist commit is ${distCommit}`,
			'a tag that does not name the artefact commit cannot re-derive this release'
		], `git tag -d ${tag}   # then re-run the release under a new tag name`);
	}
	proofs.push({ name: `1. tag -> dist commit`, value: `${tag} -> ${tagCommit} (annotated tag, dereferenced with ^{commit})` });

	// 2 — the pin's own sourceCommit holds the very bytes the pin hashes.
	let blob;
	try {
		blob = git(['cat-file', 'blob', `${pin.sourceCommit}:${WASM_REL}`], { encoding: 'buffer' });
	} catch (e) {
		fail([
			`${pin.sourceCommit}:${WASM_REL} does not exist (${String(e.stderr ?? e.message).trim()})`,
			'the pin names a commit whose tree has no such path, so nothing can re-derive the bytes'
		], `node scripts/publish-pin.mjs --tag ${tag}   # ON ${short(distCommit)}`);
	}
	const blobSha = sha256(blob);
	if (blobSha !== pin.wasmSha256 || blob.length !== pin.wasmBytes) {
		fail([
			`${pin.sourceCommit}:${WASM_REL} is ${blob.length} B / sha256 ${blobSha}`,
			`the pin claims            ${pin.wasmBytes} B / sha256 ${pin.wasmSha256}`,
			'the commit the pin names does not contain the bytes the pin describes'
		], `node scripts/publish-pin.mjs --tag ${tag}   # ON ${short(distCommit)}`);
	}
	proofs.push({
		name: `2. pin sourceCommit -> the pin's bytes`,
		value: `${pin.sourceCommit}:${WASM_REL} -> ${blob.length} B / sha256 ${blobSha}`
	});

	// 3 — the artefact on disk is the same pair.
	const diskSha = sha256(bytes);
	if (diskSha !== pin.wasmSha256 || bytes.length !== pin.wasmBytes) {
		fail([
			`${WASM_REL} on disk is ${bytes.length} B / sha256 ${diskSha}`,
			`the pin claims     ${pin.wasmBytes} B / sha256 ${pin.wasmSha256}`
		], `node scripts/publish-pin.mjs --tag ${tag} && git add -- ${PIN_REL} && git commit`);
	}
	proofs.push({
		name: `3. the artefact on disk -> the same pair`,
		value: `${WASM_REL} -> ${bytes.length} B / sha256 ${diskSha}`
	});

	// 4 — the pinned engines commit is on the remote. This is the only check in
	// the whole pipeline that needs the network, and it lives HERE, in the
	// command that writes the pin, not in the gate: a gate that reached the
	// network would be red on a plane and silently skipped in CI.
	proofs.push(proveGitlink());

	return proofs;
}

function proveGitlink() {
	let tree;
	try {
		tree = git(['ls-tree', 'HEAD', GITLINK_REL]);
	} catch (e) {
		fail([`git ls-tree HEAD ${GITLINK_REL} exited ${e.status ?? '?'}`], 'git ls-tree HEAD third_party/');
	}
	const match = /^160000 commit ([0-9a-f]{40})\t/.exec(tree);
	if (!match) {
		fail([`HEAD carries no 160000 gitlink at ${GITLINK_REL} (ls-tree says ${JSON.stringify(tree.trim())})`],
			`git ls-tree HEAD ${GITLINK_REL}   # the pinned engines tree must be a submodule gitlink`);
	}
	const pinned = match[1];
	// The url comes from .gitmodules so the answer is about the source the pin
	// names, not about whatever `origin` happens to be.
	let url;
	try {
		url = git(['config', '-f', '.gitmodules', '--get', `submodule.${GITLINK_REL}.url`]).trim();
	} catch {
		fail([`.gitmodules names no url for ${GITLINK_REL}`],
			`git config -f .gitmodules submodule.${GITLINK_REL}.url <url>`);
	}
	let listing;
	try {
		listing = git(['ls-remote', url]);
	} catch (e) {
		fail([
			`git ls-remote ${url} exited ${e.status ?? '?'}: ${String(e.stderr ?? e.message).trim()}`,
			'the pinned engines commit cannot be proved to be on the remote from here'
		], `git ls-remote ${url}   # network, credentials, or the engines were never pushed`);
	}
	const refs = [];
	for (const line of listing.split('\n')) {
		const m = /^([0-9a-f]{40})\t(.+)$/.exec(line.trim());
		if (!m || m[1] !== pinned) continue;
		// An annotated tag's peeled ref IS the commit consumers clone by sha.
		// Discarding it made a published, reachable pin look unpushed.
		refs.push(m[2].endsWith('^{}') ? m[2].slice(0, -3) : m[2]);
	}
	if (refs.length === 0) {
		fail([
			`the pinned ${GITLINK_REL} commit ${pinned} is not reachable from any ref on ${url}`,
			`git ls-remote lists ${listing.split('\n').filter(Boolean).length} ref(s) and none of them is that commit`,
			'a consumer that clones the engines cannot reach the commit this pin names'
		], `git -C third_party/kin-engines push   # then move the pin here and re-run`);
	}
	return {
		name: `4. pinned kin-engines on the remote`,
		value: `${pinned} is on ${url} (${refs.length} ref(s): ${refs.slice(0, 3).join(', ')}${refs.length > 3 ? ', …' : ''})`
	};
}

main();
