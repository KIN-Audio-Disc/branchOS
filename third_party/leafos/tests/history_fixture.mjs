// tests/history_fixture.mjs — the CONTENT KEY for the synthetic history fixture.
//
// THIS MODULE NEVER WRITES. `ensureHistoryFixture()` is a check: a matching
// stamp says the committed image came from these exact bytes, and a miss is a
// FAILURE that names `node scripts/stamp-history-fixture.mjs --write`. The old
// version re-ran the ~13 s generator and re-stamped the spec inside `npm test`,
// which is how a post-release gate dirtied a tracked file after v0.36.0: CI
// rebuilt the wasm, the local test saw a stale `wasm_sha256`, and wrote a new
// stamp into the release commit's tree. A gate must leave the tree it measures
// alone; re-baselining is an owner/tool command, never a test side effect.
//
// WHAT THE KEY IS OVER — content, never time. `stamp` is a sha256 over:
//   * the spec text, with this file's own `determinism` block EXCISED (a stamp
//     cannot hash itself, and it is the only part of the spec a stamper writes),
//   * the generator's own bytes,
//   * dist/leafos-core.wasm — the artefact the generator drives,
//   * the pinned catalog pack's bytes — the catalogue every row names.
// One byte anywhere in those four is a MISS. Nothing here reads an mtime.
//
// THE OTHER HALF. ctest's `history-fixture` row runs the same check through
// scripts/stamp-history-fixture.mjs, which ALSO drives
// tools/make-history-fixture.mjs --check (regenerate in memory, compare, write
// nothing) so the generator is still a witness on every gate. On a miss it
// fails with the same stamp command and changes no files. The committed image's
// sha256 pin is asserted on both paths: a stamp hit cannot excuse a byte that
// moved.
//
// USAGE
//   ensureHistoryFixture()                    // a check; returns a report on a hit
//   checkHistoryFixture(inputs, imageBytes)  // the same check, injectable for tests
//   writeHistoryStamp()                      // ONLY scripts/stamp-history-fixture.mjs --write
import { createHash } from 'node:crypto';
import { existsSync, readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';

export const root = fileURLToPath(new URL('..', import.meta.url));
export const HISTORY_SPEC_PATH = join(root, 'tests', 'fixtures', 'history.synthetic.json');
export const HISTORY_IMAGE_PATH = join(root, 'tests', 'fixtures', 'history.synthetic.bin');
export const HISTORY_GENERATOR_PATH = join(root, 'tools', 'make-history-fixture.mjs');
export const HISTORY_WASM_PATH = join(root, 'dist', 'leafos-core.wasm');
// The same override the generator honours (LEAFOS_KIN_ENGINES_DIR) and the same
// fixture pack the C tests mount; the pack's BYTES are in the key, so pointing
// at a different catalogue is a miss, not a silently different fixture.
export const HISTORY_PACK_PATH = join(
	process.env.LEAFOS_KIN_ENGINES_DIR ?? join(root, 'third_party', 'kin-engines'),
	'pica',
	'fixtures',
	'catalog.seed.pack'
);

// The ONE instruction a miss prints. A named command is what makes a refusal
// actionable; "stale stamp" would send the next reader back into this file.
export const STAMP_COMMAND = 'node scripts/stamp-history-fixture.mjs --write';

// The stamp's own version. Bumping it invalidates every recorded stamp, which is
// how a change to what the key COVERS lands without hand-editing any spec.
const STAMP_VERSION = 'leafos-history-fixture-stamp-v1';

// One line, ending in a comma, so a re-stamp is a one-line diff in a spec whose
// other lines are prose. `.*` cannot cross a newline, so this matches the block
// and nothing else; both the excision and the rewrite use the same pattern, and
// the pattern takes the line's own newline so EXCISING it leaves the text exactly
// as it was before the block was ever written (the pre-image must not depend on
// whether this file has run before).
const STAMP_LINE = /^\t"determinism": \{.*\},\n/m;
const STAMP_ANCHOR = '\t"generator": "tools/make-history-fixture.mjs",\n';

const STAMP_NOTE =
	'CONTENT KEY, written by scripts/stamp-history-fixture.mjs --write and never by hand. Gates only CHECK it: ' +
	'it is a sha256 over this spec (this block excised), tools/make-history-fixture.mjs, dist/leafos-core.wasm ' +
	'and the pinned pack. A stamp miss FAILS with that command; no gate rewrites this spec. While it matches, ' +
	'the generator is known-productive: ctest still drives it with --check (regenerate, compare, write nothing) ' +
	'and image.sha256 below pins the bytes. One byte in any input is a miss, and only the explicit stamper may ' +
	'write a new key.';

const sha256 = (bytes) => createHash('sha256').update(bytes).digest('hex');

// The spec with this file's own block replaced by an empty object: the bytes the
// stamp hashes. Without a recorded block the text is hashed as-is, so a spec that
// lost its stamp is a miss rather than a crash.
export function exciseStamp(text) {
	return text.replace(STAMP_LINE, '');
}

// The four inputs, as bytes. Read once per call: a stamper run in between must
// not be fed different bytes than the ones the stamp was computed over.
export function historyInputs() {
	if (!existsSync(HISTORY_PACK_PATH)) {
		throw new Error(
			`the pinned catalog pack is missing: ${HISTORY_PACK_PATH} ` +
				'(LEAFOS_KIN_ENGINES_DIR points at a checkout without it, or the submodule is not initialised)'
		);
	}
	return {
		specText: readFileSync(HISTORY_SPEC_PATH, 'utf8'),
		generatorBytes: readFileSync(HISTORY_GENERATOR_PATH),
		wasmBytes: readFileSync(HISTORY_WASM_PATH),
		packBytes: readFileSync(HISTORY_PACK_PATH)
	};
}

// Pure: inputs in, the recorded stamp out. Every input is named in the hash's
// own pre-image, so a mismatch can say WHICH one moved instead of "the stamp
// changed" (see `movedInputs`).
export function contentStamp(inputs) {
	const hashes = {
		spec_sha256: sha256(Buffer.from(exciseStamp(inputs.specText), 'utf8')),
		generator_sha256: sha256(inputs.generatorBytes),
		wasm_sha256: sha256(inputs.wasmBytes),
		pack_sha256: sha256(inputs.packBytes)
	};
	const stamp = sha256(
		Buffer.from(
			[
				STAMP_VERSION,
				`spec ${hashes.spec_sha256}`,
				`generator ${hashes.generator_sha256}`,
				`wasm ${hashes.wasm_sha256}`,
				`pack ${hashes.pack_sha256}`
			].join('\n') + '\n',
			'utf8'
		)
	);
	return { stamp_version: STAMP_VERSION, ...hashes, stamp };
}

// Which of the four moved, by name — the line a miss prints. An unrecorded
// stamp names nothing and says so, rather than claiming a false comparison.
export function movedInputs(recorded, computed) {
	if (!recorded) return ['no stamp recorded yet'];
	const moved = [];
	for (const k of ['spec_sha256', 'generator_sha256', 'wasm_sha256', 'pack_sha256']) {
		if (recorded[k] !== computed[k]) moved.push(k.replace('_sha256', ''));
	}
	if (moved.length === 0 && recorded.stamp !== computed.stamp) {
		moved.push(`stamp_version ${recorded.stamp_version} -> ${computed.stamp_version}`);
	}
	return moved;
}

// THE NORMAL PATH. Both failures are refusals with the one fixing command:
// neither branch writes a byte. `inputs` and `imageBytes` are injectable so the
// refusals can be driven in tests without touching the committed fixture.
export function checkHistoryFixture(inputs = historyInputs(), imageBytes = readFileSync(HISTORY_IMAGE_PATH)) {
	const spec = JSON.parse(inputs.specText);
	const computed = contentStamp(inputs);
	const recorded = spec.determinism ?? null;
	const pinSha = spec.image?.sha256 ?? null;

	if (!existsSync(HISTORY_IMAGE_PATH)) {
		throw new Error(
			`the committed fixture is missing: ${HISTORY_IMAGE_PATH}\n` +
				`  regenerate it with ${STAMP_COMMAND}`
		);
	}
	const committedSha = sha256(imageBytes);
	if (!pinSha || committedSha !== pinSha) {
		throw new Error(
			`the committed fixture (${committedSha}) is not the sha256 the spec pins (${pinSha}) — ` +
				'somebody edited one of the two by hand\n' +
				`  re-baseline deliberately with ${STAMP_COMMAND}; this check wrote nothing`
		);
	}

	const report = {
		status: 'hit',
		ran: false,
		restamped: false,
		recorded,
		computed,
		committedSha,
		pinSha,
		reason: []
	};

	if (!recorded || recorded.stamp !== computed.stamp) {
		const reason = movedInputs(recorded, computed).join(', ');
		const shown = recorded?.stamp ?? '(no stamp recorded)';
		throw new Error(
			`the history fixture stamp is a MISS (${reason}); the spec records ${shown}, ` +
				`these bytes compute ${computed.stamp}\n` +
				`  regenerate and stamp with ${STAMP_COMMAND}\n` +
				'  this is a check only: no gate rewrites the fixture'
		);
	}
	return report;
}

// The alias the node suite calls. Named for what a test reads: a check, not a
// cache that quietly repairs itself.
export const ensureHistoryFixture = () => checkHistoryFixture();

// THE ONLY WRITER. Called by scripts/stamp-history-fixture.mjs --write, never
// by a gate. Rewrites ONLY the determinism line, and proves the rewrite kept
// the content hash it was written for: a stamp that invalidates itself would
// make every subsequent check a miss, which is the bug this lane retired.
export function writeHistoryStamp() {
	const inputs = historyInputs();
	const computed = contentStamp(inputs);
	const text = inputs.specText;
	const block =
		'\t"determinism": {' +
		[
			`"stamp_version": ${JSON.stringify(computed.stamp_version)}`,
			`"spec_sha256": ${JSON.stringify(computed.spec_sha256)}`,
			`"generator_sha256": ${JSON.stringify(computed.generator_sha256)}`,
			`"wasm_sha256": ${JSON.stringify(computed.wasm_sha256)}`,
			`"pack_sha256": ${JSON.stringify(computed.pack_sha256)}`,
			`"stamp": ${JSON.stringify(computed.stamp)}`,
			`"note": ${JSON.stringify(STAMP_NOTE)}`
		].join(', ') +
		'},';

	let next;
	if (STAMP_LINE.test(text)) {
		next = text.replace(STAMP_LINE, () => `${block}\n`);
	} else {
		if (!text.includes(STAMP_ANCHOR)) {
			throw new Error(`cannot place the stamp: the spec has no ${JSON.stringify(STAMP_ANCHOR.trim())} line`);
		}
		next = text.replace(STAMP_ANCHOR, () => `${STAMP_ANCHOR}${block}\n`);
	}
	const parsed = JSON.parse(next);
	if (parsed.determinism?.stamp !== computed.stamp) {
		throw new Error('internal: the rewritten spec does not carry the stamp it was written for');
	}
	if (sha256(Buffer.from(exciseStamp(next), 'utf8')) !== computed.spec_sha256) {
		throw new Error('internal: writing the stamp moved the spec content hash it keys on');
	}
	// Do not stamp a spec somebody edited under us: the number must describe the
	// text on disk, not a snapshot from a generator run.
	if (readFileSync(HISTORY_SPEC_PATH, 'utf8') !== text) {
		throw new Error(`the spec changed while the fixture was regenerated; re-run ${STAMP_COMMAND}`);
	}
	writeFileSync(HISTORY_SPEC_PATH, next);
	return computed;
}
