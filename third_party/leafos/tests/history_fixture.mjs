// tests/history_fixture.mjs — the CONTENT KEY for the synthetic history fixture.
//
// WHY THIS FILE EXISTS. tools/make-history-fixture.mjs drives the real core
// through one 108,000-tick session gap, which is ~13 s in node. `npm test` used
// to pay that on EVERY run, inside `history fixture: the generator is
// deterministic`, which re-ran the generator into a temp path to prove the
// committed bytes are reproducible. A generator that is a pure function of its
// inputs does not need to be re-run to prove that: if the input bytes are the
// ones a real run recorded, the output is the same bytes BY CONSTRUCTION.
//
// WHAT THE KEY IS OVER — content, never time. `stamp` is a sha256 over:
//   * the spec text, with this file's own `determinism` block EXCISED (a stamp
//     cannot hash itself, and it is the only part of the spec a run writes),
//   * the generator's own bytes,
//   * dist/leafos-core.wasm — the artefact the generator drives,
//   * the pinned catalog pack's bytes — the catalogue every row names.
// One byte anywhere in those four is a MISS, and a miss runs the generator for
// real and re-stamps. Nothing here reads an mtime, and there is no flag that
// skips the check: a hit is a proof about bytes, not a policy about runs.
//
// NOTHING IS WEAKENED, because the node half was never the only witness. ctest's
// `history-fixture` row (CMakeLists.txt:1218) still runs
// `tools/make-history-fixture.mjs --check` on every gate: it drives the core,
// compares the committed bytes and has no key at all. This module is the node
// half's second opinion, and the committed image's sha256 pin
// (tests/fixtures/history.synthetic.json image.sha256) is asserted on BOTH paths
// below — a hit cannot excuse a byte that moved.
//
// USAGE
//   const { status, ran, restamped } = ensureHistoryFixture();  // 'hit' | 'miss'
// The spec's `determinism` line is written by this module and by nothing else;
// it is not hand-maintained, so it cannot drift the way a copied number does.
import { execFileSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { existsSync, mkdtempSync, readFileSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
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
	'CONTENT KEY, written by tests/history_fixture.mjs and never by hand. It is a sha256 over this ' +
	'spec (this block excised), tools/make-history-fixture.mjs, dist/leafos-core.wasm and the pinned ' +
	'pack. While it matches, `history fixture: the generator is deterministic` does not re-run the ' +
	'13 s generator: the output is the committed bytes by construction, and image.sha256 below still ' +
	'pins them. One byte in any input is a miss, which runs the generator and re-stamps. ctest\'s ' +
	'history-fixture row (--check) regenerates on every gate regardless of this stamp.';

const sha256 = (bytes) => createHash('sha256').update(bytes).digest('hex');

// The spec with this file's own block replaced by an empty object: the bytes the
// stamp hashes. Without a recorded block the text is hashed as-is, so a spec that
// lost its stamp is a miss rather than a crash.
export function exciseStamp(text) {
	return text.replace(STAMP_LINE, '');
}

// The four inputs, as bytes. Read once per call: the generator run in between
// must not be fed different bytes than the ones the stamp was computed over.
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

// Rewrite ONLY the determinism line, and prove the rewrite kept the content
// hash it was written for: a stamp that invalidates itself would make every run
// a 13 s miss, which is the bug this module exists to avoid.
function writeStamp(text, computed) {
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
	// The generator run between the read and this write is 13 s of window: stamp
	// the text we hashed, never a spec somebody edited under us.
	if (readFileSync(HISTORY_SPEC_PATH, 'utf8') !== text) {
		throw new Error(`the spec changed while the generator ran; re-run (the stamp is for ${HISTORY_SPEC_PATH} as read)`);
	}
	writeFileSync(HISTORY_SPEC_PATH, next);
}

// The whole decision, in one place. Returns a report; throws only when the tree
// is in a state no cache may paper over (a missing or unpinned committed image,
// a generator that refuses the spec, or a miss that produces DIFFERENT bytes —
// that last one means the fixture must be re-baselined in a deliberate commit).
export function ensureHistoryFixture() {
	const specText = readFileSync(HISTORY_SPEC_PATH, 'utf8');
	const spec = JSON.parse(specText);
	const inputs = historyInputs();
	const computed = contentStamp(inputs);
	const recorded = spec.determinism ?? null;
	const pinSha = spec.image?.sha256 ?? null;

	if (!existsSync(HISTORY_IMAGE_PATH)) {
		throw new Error(`the committed fixture is missing: ${HISTORY_IMAGE_PATH}`);
	}
	const committed = readFileSync(HISTORY_IMAGE_PATH);
	const committedSha = sha256(committed);
	if (pinSha && committedSha !== pinSha) {
		throw new Error(
			`the committed fixture (${committedSha}) is not the sha256 the spec pins (${pinSha}) — ` +
				'somebody edited one of the two by hand'
		);
	}

	const report = {
		status: 'miss',
		ran: false,
		restamped: false,
		recorded,
		computed,
		committedSha,
		pinSha,
		reason: movedInputs(recorded, computed)
	};

	if (recorded && recorded.stamp === computed.stamp) {
		report.status = 'hit';
		return report;
	}

	report.ran = true;
	const why = recorded ? `${report.reason.join(', ')} changed` : 'no stamp was recorded yet';
	const dir = mkdtempSync(join(tmpdir(), 'leafos-history-'));
	const out = join(dir, 'history.synthetic.bin');
	try {
		execFileSync(process.execPath, [HISTORY_GENERATOR_PATH, '--out', out], {
			cwd: root,
			stdio: 'pipe',
			timeout: 300000
		});
	} catch (err) {
		const said = String(err.stderr ?? '').trim() || String(err.message ?? err).trim();
		throw new Error(
			`the history generator REFUSED this spec (${why}):\n` +
				`${said}\n` +
				'  If the change to the spec is deliberate, re-baseline with `node tools/make-history-fixture.mjs`\n' +
				'  (which also updates image.sha256) and commit the spec, the image and this stamp together.'
		);
	}
	const produced = readFileSync(out);
	report.producedSha = sha256(produced);
	if (!produced.equals(committed)) {
		throw new Error(
			`the generator ran and produced DIFFERENT bytes (${report.producedSha}) than the committed ` +
				`fixture (${committedSha}) — ${why}\n` +
				'  The image is a LOCKED artefact: re-baseline it deliberately with\n' +
				'  `node tools/make-history-fixture.mjs` and commit the image, image.sha256 and this stamp together.'
		);
	}
	// The generator reproduced the committed bytes, so the recorded inputs are
	// now known-productive: stamp them and the next run is a hit.
	writeStamp(specText, computed);
	report.restamped = true;
	return report;
}
