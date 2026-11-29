// check-release-tag.mjs — prove that a published tag's own tree holds a pin
// that hashes the wasm in that same tree.
//
// This is the contract every consumer of a release depends on, and it is the
// one thing about a release that cannot be verified by looking at the working
// tree that produced it: the consumer clones AT THE TAG and reads both files
// from that tree. So the assertion has to be made against the tag, not against
// the commit the release job happened to build on.
//
// Why it is not free: leafos cuts its tag on the DIST commit and commits the
// pin one step later (AGENTS.md §7 — the pin's sourceCommit has to name the
// commit that holds the bytes). A tag made that way carries the PREVIOUS
// release's pin, so a consumer pairing the manifest from the tag with the
// artefact from the tag gets a sha mismatch that reads as that consumer's bug.
// It is the tag's. Both scripts/release.mjs (step 6) and the release workflow
// therefore move the tag onto the pin commit before publishing, and this check
// is what proves the move landed and stayed put on the remote ref.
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

if (pin.tag !== tag) {
	blame(
		'pin names its own release',
		`the pin in ${tag}'s tree declares tag ${pin.tag}. The tag carries another release's pin: ` +
			'this is the tag-carries-previous-pin defect, and a consumer who vendors this manifest ' +
			'would pair it with this tree\'s wasm and see a sha mismatch.'
	);
}

if (wasmBytes.length !== pin.wasmBytes) {
	blame(
		'wasm size',
		`the wasm in ${tag}'s tree is ${wasmBytes.length} B, the pin in the same tree claims ${pin.wasmBytes} B`
	);
}

if (wasmSha !== pin.wasmSha256) {
	blame(
		'wasm sha256',
		`the wasm in ${tag}'s tree hashes to ${wasmSha}, the pin in the same tree claims ${pin.wasmSha256}`
	);
}

// The pin's sourceCommit is the commit that INTRODUCED the artefact, which for
// a moved tag is the tag's parent rather than the tag itself. Whatever commit
// it names must still hold those exact bytes, or the pin cannot be dereferenced.
let sourceBytes;
try {
	sourceBytes = git('cat-file', 'blob', `${pin.sourceCommit}:dist/leafos-core.wasm`);
} catch {
	blame(
		'pin sourceCommit dereferences',
		`pin.sourceCommit ${pin.sourceCommit} does not hold dist/leafos-core.wasm in this repository ` +
			'(unpushed or rewritten away), so nothing can check the bytes the pin names'
	);
}
const sourceSha = createHash('sha256').update(sourceBytes).digest('hex');
if (sourceSha !== pin.wasmSha256) {
	blame(
		'pin sourceCommit holds the pinned bytes',
		`${pin.sourceCommit}:dist/leafos-core.wasm hashes to ${sourceSha}, the pin claims ${pin.wasmSha256}`
	);
}

console.log(`[OK] ${tag} -> ${tagCommit}`);
console.log(`     pin tag       ${pin.tag}`);
console.log(`     wasm          ${wasmBytes.length} B  sha256 ${wasmSha}`);
console.log(`     sourceCommit  ${pin.sourceCommit} holds the same bytes`);
