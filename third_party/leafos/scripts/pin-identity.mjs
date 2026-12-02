// pin-identity.mjs — WHICH COMMIT DOES A PIN NAME, and does that commit hold
// the bytes the pin hashes?
//
// ── WHY THIS FILE EXISTS ──────────────────────────────────────────────────
// A pin used to carry `sourceCommit: git rev-parse HEAD`, and that field is the
// only reason a release took two commits: the manifest must name a commit whose
// tree already holds the wasm, so the wasm had to be committed FIRST, the pin
// derived ON that commit, and the pin committed SECOND — and because consumers
// clone AT THE TAG, the tag then had to be MOVED onto the second commit. A tag
// that must be moved is a tag that must be force-pushed later, which is exactly
// what the workspace guard forbids for good reason.
//
// The field was redundant. An annotated tag is an immutable name for a commit,
// and `git rev-parse <tag>^{commit}` is the same answer, computed later, from
// the thing consumers actually clone. So a new pin omits `sourceCommit` and
// states (tag, wasmSha256, wasmBytes): the digest is the identity, the tag is
// the name, and the commit is derivable. One commit, one tag, never moved.
//
// Legacy pins that still carry `sourceCommit` stay valid: when the field is
// present it is authoritative, and every checker below still verifies it. That
// keeps the old releases dereferenceable instead of retro-fixing history.
//
// This module is imported by check-release-tag.mjs, gen-host-pin.mjs and the
// pin/release/host tests. It has no side effects on import: the other scripts in
// this directory EXECUTE when imported, which is why they could not share code.
import { execFileSync } from 'node:child_process';
import { createHash } from 'node:crypto';

export function gitText(cwd, args) {
	return execFileSync('git', args, {
		cwd,
		encoding: 'utf8',
		stdio: ['ignore', 'pipe', 'pipe'],
		maxBuffer: 1 << 28
	}).trim();
}

export function gitBuffer(cwd, args) {
	return execFileSync('git', args, {
		cwd,
		stdio: ['ignore', 'pipe', 'pipe'],
		maxBuffer: 1 << 28
	});
}

export function gitOrNull(cwd, args) {
	try {
		return gitText(cwd, args);
	} catch {
		return null;
	}
}

/* The commit a pin names. Present field wins (a legacy pin is a statement about
 * history); otherwise the tag IS the name and the commit is resolved from it.
 * Returns null when neither answers — never a guess, because a caller that
 * cannot name a commit must refuse rather than verify nothing. */
export function sourceCommitOf(pin, cwd) {
	if (pin && typeof pin.sourceCommit === 'string' && pin.sourceCommit.length > 0) {
		return pin.sourceCommit;
	}
	if (pin && typeof pin.tag === 'string' && pin.tag.length > 0) {
		return gitOrNull(cwd, ['rev-parse', '--verify', '--quiet', `${pin.tag}^{commit}`]);
	}
	return null;
}

/* Does `bytes` match what the pin claims? The one comparison every consumer
 * makes, in one place, with the two values named on failure. */
export function bytesMatchPin(pin, bytes) {
	const sha = createHash('sha256').update(bytes).digest('hex');
	if (bytes.length !== pin.wasmBytes) {
		return {
			ok: false,
			sha,
			why: `the artefact is ${bytes.length} B, the pin claims ${pin.wasmBytes} B`
		};
	}
	if (sha !== pin.wasmSha256) {
		return {
			ok: false,
			sha,
			why: `the artefact hashes to ${sha}, the pin claims ${pin.wasmSha256}`
		};
	}
	return { ok: true, sha, why: null };
}

/* The release-tree contract, checked against git objects only: the tag's own
 * tree must hold the pin, the pin must name this tag, and the wasm in that same
 * tree must hash to what the pin says. This is the whole consumer contract;
 * everything else in the release scripts exists to make this true. */
export function verifyTagTree(pin, wasmBytes, tag) {
	if (pin.tag !== tag) {
		return { ok: false, why: `the pin in ${tag}'s tree declares tag ${JSON.stringify(pin.tag)}` };
	}
	const match = bytesMatchPin(pin, wasmBytes);
	if (!match.ok) {
		return { ok: false, why: `inside ${tag}'s tree, ${match.why}` };
	}
	return { ok: true, why: null, sha: match.sha };
}
