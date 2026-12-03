// check-release-tag.mjs — prove that a published tag's own tree holds a pin
// that hashes the wasm in that same tree.
//
// This is the contract every consumer of a release depends on, and it is the
// one thing about a release that cannot be verified by looking at the working
// tree that produced it: the consumer clones AT THE TAG and reads both files
// from that tree. So the assertion has to be made against the tag, not against
// the commit the release job happened to build on.
//
// Why it is not free: the ABI this check enforces is "the tag's tree is
// self-consistent", and a release can violate it in one way that looks fine
// locally — tagging the artefact commit while the pin lands in the NEXT commit,
// so the tag carries the PREVIOUS release's pin and a consumer pairing the
// manifest from the tag with the artefact from the tag gets a sha mismatch that
// reads as that consumer's bug. It is the tag's. Since the pin stopped carrying
// sourceCommit, scripts/release.mjs commits the wasm and the pin TOGETHER and
// tags that one commit, so the violation is unreachable — and this check is what
// proves a published tag actually has that shape rather than assuming it.
//
// Usage:
//   node scripts/check-release-tag.mjs --tag v0.12.26
//   node scripts/check-release-tag.mjs --tag v0.12.26 --remote origin
//
// Exit 0 prints the values it verified. Exit 1 names the claim that failed.
// Exit 2 is a usage error. It reads git objects only: no checkout, no network
// unless --remote is given, in which case it fetches that single tag first.
import { execFileSync } from 'node:child_process';
import { createHash } from 'node:crypto';

import { sourceCommitOf, verifyTagTree } from './pin-identity.mjs';

const arg = (name) => {
	const i = process.argv.indexOf(name);
	return i === -1 ? undefined : process.argv[i + 1];
};

const tag = arg('--tag');
const remote = arg('--remote');

if (!tag) {
	console.error('check-release-tag: --tag is required (e.g., --tag v0.12.26)');
	process.exit(2);
}

const git = (...args) =>
	execFileSync('git', args, { maxBuffer: 1 << 28, stdio: ['ignore', 'pipe', 'pipe'] });

const blame = (claim, detail) => {
	console.error(`FAIL ${claim}: ${detail}`);
	process.exit(1);
};

if (remote) {
	try {
		git('fetch', '--force', '--quiet', remote, `refs/tags/${tag}:refs/tags/${tag}`);
	} catch (error) {
		blame(`fetch ${remote} ${tag}`, String(error.stderr || error.message).trim());
	}
}

const ref = `refs/tags/${tag}`;

let tagCommit;
try {
	tagCommit = git('rev-parse', '--verify', `${ref}^{commit}`).toString().trim();
} catch {
	blame(`tag ${tag}`, 'does not resolve in this repository (fetch it, or pass --remote)');
}

const readFromTag = (path) => {
	try {
		return git('cat-file', 'blob', `${ref}:${path}`);
	} catch {
		return null;
	}
};

const pinBytes = readFromTag('dist/leafos-core.pin.json');
if (pinBytes === null) {
	blame(`tag ${tag}`, 'tree holds no dist/leafos-core.pin.json, so no consumer can read a pin from it');
}
const wasmBytes = readFromTag('dist/leafos-core.wasm');
if (wasmBytes === null) {
	blame(`tag ${tag}`, 'tree holds no dist/leafos-core.wasm, so the pin has nothing to hash');
}

const pin = JSON.parse(pinBytes.toString('utf8'));
const wasmSha = createHash('sha256').update(wasmBytes).digest('hex');

const inTree = verifyTagTree(pin, wasmBytes, tag);
if (!inTree.ok) {
	blame(
		'the tag tree is self-consistent',
		`${inTree.why}. A consumer who vendors this manifest would pair it with this ` +
			"tree's wasm and see a sha mismatch."
	);
}

// A LEGACY pin carries sourceCommit; a new one derives the commit from its tag.
// Either way the answer must be a commit that still holds these bytes, or the
// pin cannot be dereferenced by anyone cloning this history.
const sourceCommit = sourceCommitOf(pin, process.cwd());
if (!sourceCommit) {
	blame(
		'pin sourceCommit',
		`the pin has no sourceCommit and its tag ${tag} does not resolve here, so nothing names the ` +
			'commit that holds these bytes'
	);
}
let sourceBytes;
try {
	sourceBytes = git('cat-file', 'blob', `${sourceCommit}:dist/leafos-core.wasm`);
} catch {
	blame(
		'pin sourceCommit dereferences',
		`${sourceCommit} does not hold dist/leafos-core.wasm in this repository (unpushed or ` +
			'rewritten away), so nothing can check the bytes the pin names'
	);
}
const sourceSha = createHash('sha256').update(sourceBytes).digest('hex');
if (sourceSha !== pin.wasmSha256) {
	blame(
		'pin sourceCommit holds the pinned bytes',
		`${sourceCommit}:dist/leafos-core.wasm hashes to ${sourceSha}, the pin claims ${pin.wasmSha256}`
	);
}

/* ── THE SECOND ARTEFACT OF THE SAME TAG ─────────────────────────────────
 * One release carries TWO artefacts under ONE tag: the core proved above, and
 * the v4 creative guest (dist/leafos-creative.wasm) with its own pin. A tag
 * whose tree holds one of that pair and not the other is a release a consumer
 * cannot verify, so it is refused here — in the workflow, AFTER the tag, which
 * is the only place a published tree can be judged.
 *
 * LEGACY TAGS ARE NOT RE-TAGGED INTO FAILURE. A release cut before this
 * contract carries neither file, and that is reported as what it is. What is
 * never tolerated is HALF the pair: the artefact with no pin to check it
 * against, or a pin whose bytes the tree does not hold. */
const guestWasm = readFromTag('dist/leafos-creative.wasm');
const guestPinBytes = readFromTag('dist/leafos-creative.pin.json');
let guestLine = '     guest         (none: this tag predates the two-artefact contract)';
if (guestWasm !== null || guestPinBytes !== null) {
	if (guestWasm === null) {
		blame(`tag ${tag}`, 'tree holds dist/leafos-creative.pin.json but no dist/leafos-creative.wasm to check it against');
	}
	if (guestPinBytes === null) {
		blame(`tag ${tag}`, 'tree holds dist/leafos-creative.wasm but no dist/leafos-creative.pin.json, so the guest cannot be pinned');
	}
	let guestPin;
	try {
		guestPin = JSON.parse(guestPinBytes.toString('utf8'));
	} catch (error) {
		blame('guest pin parses', `dist/leafos-creative.pin.json is not JSON: ${String(error.message ?? error)}`);
	}
	const guestInTree = verifyTagTree(guestPin, guestWasm, tag);
	if (!guestInTree.ok) {
		blame(
			'the guest half of the tag tree is self-consistent',
			`${guestInTree.why}. A consumer who vendors this guest manifest would pair it with this ` +
				"tree's module and see a sha mismatch."
		);
	}
	guestLine = `     guest         ${guestWasm.length} B  sha256 ${guestInTree.sha}  (abi ${guestPin.abi}, ${(guestPin.imports ?? []).length} imports)`;
}

console.log(`[OK] ${tag} -> ${tagCommit}`);
console.log(`     pin tag       ${pin.tag}`);
console.log(`     wasm          ${wasmBytes.length} B  sha256 ${wasmSha}`);
console.log(guestLine);
console.log(
	`     sourceCommit  ${sourceCommit}${pin.sourceCommit ? '' : ` (derived from ${tag})`} holds the same bytes`
);
