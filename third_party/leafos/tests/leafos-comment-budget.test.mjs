// leafos comment-budget gate.
//
// The rule (AGENTS.md §8): a source comment says what a READER AT THAT LINE
// needs — the invariant it must not break, the hazard it must avoid, why this
// order and not another. History, migration narration and `file:line`
// provenance belong in the doc that owns the subject and in the commit
// message. That is a division of labour, not a limit on writing; the number
// below is only how a drift in the division becomes visible.
//
// WHY A CHECK AND NOT A CLEANUP. This has been scrubbed before and regrew
// (the queue item `leafos.page.c-readability` asked for the same thing for the
// screen files and the ratio there is still 1.7–8.6:1), so a one-off pass
// would be the fourth. The mechanism is the deliverable; the deletions are its
// evidence, and they happen in their own commits.
//
// WHAT THIS ROW DOES, in order:
//
//   1. MEASURES every source file under src/ and include/ and PRINTS the
//      ratio, always — a number that is only visible when it turns red is a
//      surprise, not a budget. comment = a line whose first non-space is
//      `/*`, `*` or `//`; code = a non-blank, non-comment line; ratio =
//      comment / code.
//   2. FAILS, naming the file, the ratio and the budget, when a file is over
//      its extension's budget and is not in the allowlist.
//   3. REPORTS a stale allowlist entry as a NOTE, never a red: an entry whose
//      file has come back under budget (or is no longer in the tree) is work
//      that got done elsewhere. The screen files are being trimmed by another
//      lane, and their entries going stale is the SUCCESS case — a gate that
//      went red on improvement would be a gate that punishes its own purpose.
//   4. REPORTS a drifted entry ratio as a NOTE too. The ratio an entry records
//      is the evidence at the moment it was allowlisted, not an assertion:
//      a file that improves but stays over budget must not redden this row.
//
// The allowlist is `tests/comment-budget-allowlist.json` — the same mechanism
// `tests/style-allowlist.json` already uses — and every entry carries a
// REASON, because "it is allowed" is not one. The budget itself lives here, in
// one place, and AGENTS.md §8 states it in prose rather than re-listing files.
//
// The allowlist can be pointed elsewhere with LEAFOS_COMMENT_BUDGET_ALLOWLIST,
// which is how the stale path is demonstrated without editing the tree:
//
//   node --test tests/leafos-comment-budget.test.mjs
//   LEAFOS_COMMENT_BUDGET_ALLOWLIST=/tmp/synthetic.json node --test tests/leafos-comment-budget.test.mjs
//
// Toolchain-free: node stdlib only (node:test, assert, fs, path, url), so this
// gate runs wherever `npm test` runs.
import assert from 'node:assert/strict';
import test from 'node:test';
import { readdirSync, readFileSync } from 'node:fs';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';

const root = fileURLToPath(new URL('..', import.meta.url));

// The budget, by extension: comment lines per code line.
//
// .c 1.0 — a body is mostly code, and one comment line per code line is
//          already generous by any normal standard.
// .h 2.0 — a declaration is ONE line and a numeric or lifetime contract
//          cannot be stated in a comment shorter than the declaration it
//          governs, so headers are allowed twice the ratio of bodies.
const BUDGET = { c: 1.0, h: 2.0 };

// How far an entry's recorded ratio may wander before the run says so. A note
// only; see the header.
const DRIFT = 0.05;

const SOURCE_DIRS = ['src', 'include'];
const SOURCE_EXT = ['c', 'h'];

const allowlistPath =
	process.env.LEAFOS_COMMENT_BUDGET_ALLOWLIST ?? join(root, 'tests', 'comment-budget-allowlist.json');

const extOf = (file) => file.slice(file.lastIndexOf('.') + 1);
const budgetOf = (file) => BUDGET[extOf(file)] ?? null;
const fmt = (ratio) => (Number.isFinite(ratio) ? ratio.toFixed(2) : 'inf');

// Every tracked-ish source file under SOURCE_DIRS, posix-separated and sorted
// so a run's output is comparable to the last one's.
function sourceFiles(dir = '.', out = []) {
	for (const entry of readdirSync(join(root, dir), { withFileTypes: true })) {
		const path = dir === '.' ? entry.name : `${dir}/${entry.name}`;
		if (entry.isDirectory()) {
			if (dir === '.' && !SOURCE_DIRS.includes(entry.name)) continue;
			sourceFiles(path, out);
		} else if (SOURCE_EXT.includes(extOf(entry.name))) {
			out.push(path);
		}
	}
	return dir === '.' ? out.sort() : out;
}

// The measurement, stated once. Exported so the stale path below is the same
// arithmetic as the tree's, not a second implementation of it.
export function measure(text) {
	let comments = 0;
	let code = 0;
	for (const line of text.split('\n')) {
		const trimmed = line.trim();
		if (trimmed === '') continue;
		if (trimmed.startsWith('/*') || trimmed.startsWith('*') || trimmed.startsWith('//')) comments += 1;
		else code += 1;
	}
	return { comments, code, ratio: code === 0 ? (comments === 0 ? 0 : Infinity) : comments / code };
}

// Pure: sources in, findings out. No fs, no console — so the assertions below
// (and the synthetic case) ask questions of a function rather than of a run.
export function analyse({ sources, entries }) {
	const measured = sources.map(({ file, text }) => ({
		file,
		...measure(text),
		budget: budgetOf(file),
	}));
	const byFile = new Map(measured.map((row) => [row.file, row]));
	const listed = new Map(entries.map((entry) => [entry.file, entry]));

	const overBudget = [];
	const allowlisted = [];
	for (const row of measured) {
		if (row.ratio <= row.budget) continue;
		(listed.has(row.file) ? allowlisted : overBudget).push(row);
	}

	const stale = [];
	const drift = [];
	for (const entry of entries) {
		const row = byFile.get(entry.file);
		if (!row) {
			stale.push({ entry, why: 'the file is not in the tree' });
			continue;
		}
		if (row.ratio <= row.budget) {
			stale.push({ entry, why: `now ${fmt(row.ratio)}:1, at or under its ${row.budget}:1 budget` });
			continue;
		}
		if (Math.abs(row.ratio - entry.ratio) > DRIFT) drift.push({ entry, row });
	}

	// The print is stable run to run: worst ratio first, then path.
	measured.sort((a, b) => b.ratio - a.ratio || (a.file < b.file ? -1 : 1));
	return { measured, overBudget, allowlisted, stale, drift };
}

function readAllowlist(path) {
	const text = readFileSync(path, 'utf8');
	let parsed;
	try {
		parsed = JSON.parse(text);
	} catch (error) {
		assert.fail(`${path.replace(root, '')} is not JSON: ${error.message}`);
	}
	assert.ok(Array.isArray(parsed.entries), `${path.replace(root, '')} must carry an entries array`);
	return parsed;
}

test('comment budget: every source file is measured, and only the allowlist may exceed it', () => {
	const files = sourceFiles();
	assert.ok(files.length > 0, 'no source files found under src/ or include/ — the walk is broken, not the tree clean');

	const allowlist = readAllowlist(allowlistPath);

	// The mechanism is only a mechanism if its entries stay legible: a duplicate,
	// a missing reason or a budget-less extension all make the allowlist a place
	// where a file can hide.
	const seen = new Set();
	for (const entry of allowlist.entries) {
		assert.equal(typeof entry.file, 'string', `allowlist entry without a file: ${JSON.stringify(entry)}`);
		assert.ok(!seen.has(entry.file), `duplicate allowlist entry: ${entry.file}`);
		seen.add(entry.file);
		assert.ok(
			budgetOf(entry.file) !== null,
			`allowlist entry ${entry.file} has no budget for its extension — this check cannot judge it`,
		);
		assert.equal(
			typeof entry.ratio,
			'number',
			`allowlist entry ${entry.file} must record the ratio it was allowlisted at`,
		);
		assert.ok(
			typeof entry.reason === 'string' && entry.reason.trim().length >= 20,
			`allowlist entry ${entry.file} needs a reason a reviewer can weigh, not a placeholder`,
		);
	}

	const result = analyse({
		sources: files.map((file) => ({ file, text: readFileSync(join(root, file), 'utf8') })),
		entries: allowlist.entries,
	});

	// 1. PRINT, ALWAYS. Every file's ratio, worst first, with the budget it is
	// judged against and the verdict — this is the number before it is a red.
	const listed = new Set(allowlist.entries.map((entry) => entry.file));
	for (const row of result.measured) {
		const verdict = row.ratio <= row.budget ? 'ok' : listed.has(row.file) ? 'ALLOWLISTED' : 'OVER BUDGET';
		console.log(
			`${fmt(row.ratio).padStart(6)}:1  ${String(row.comments).padStart(4)}/${String(row.code).padEnd(4)}  ` +
				`budget ${row.budget.toFixed(1)}  ${verdict.padEnd(11)} ${row.file}`,
		);
	}
	const totalComments = result.measured.reduce((sum, row) => sum + row.comments, 0);
	const totalCode = result.measured.reduce((sum, row) => sum + row.code, 0);
	console.log(
		`TREE   ${fmt(totalComments / totalCode)}:1  ${totalComments}/${totalCode}  ` +
			`${result.measured.length} files, ${result.allowlisted.length} allowlisted, ${result.overBudget.length} over budget and unlisted`,
	);

	// 3. STALE IS A NOTE. Not an assertion, on purpose: the files this
	// allowlist mostly covers are being trimmed elsewhere, and their entries
	// going stale is the change landing, not the change breaking.
	for (const { entry, why } of result.stale) {
		console.log(`STALE  ${entry.file} — ${why}; delete the entry (it is debt that is paid)`);
	}
	// 4. DRIFT IS A NOTE TOO: an entry records the ratio at allowlisting time.
	for (const { entry, row } of result.drift) {
		console.log(
			`DRIFT  ${entry.file} — recorded ${fmt(entry.ratio)}:1, measured ${fmt(row.ratio)}:1 ` +
				`(over its ${row.budget}:1 budget, so the entry still applies)`,
		);
	}

	// 2. THE FAILURE: over budget and unlisted. This is the only red, and it
	// names the file, the measurement and the budget.
	if (result.overBudget.length > 0) {
		assert.fail(
			`over the comment budget and not in tests/comment-budget-allowlist.json:\n` +
				result.overBudget
					.map(
						(row) =>
							`  ${row.file} — ${row.comments} comment / ${row.code} code = ${fmt(row.ratio)}:1, ` +
							`budget ${row.budget.toFixed(1)}:1`,
					)
					.join('\n') +
				`\n\nSay less at the line (the invariant, the hazard, why this order — the history and the\n` +
				`file:line provenance belong in the doc that owns the subject), or add an entry with a\n` +
				`REASON and the ratio you are leaving it at. Both are legitimate ways to be green;\n` +
				`an unlisted file over budget is not.`,
		);
	}

	// The stale path, proven inside this row rather than only by a second run
	// with a hand-edited file: a file at 0:1 with a 2.0:1 allowlist entry is
	// reported stale and is NOT a failure.
	const synthetic = analyse({
		sources: [{ file: 'src/toy.c', text: 'int lk_toy(void) { return 0; }\n' }],
		entries: [
			{
				file: 'src/toy.c',
				ratio: 2,
				reason: 'synthetic under-budget entry: proves a stale entry is a note, never a red',
			},
		],
	});
	assert.equal(synthetic.overBudget.length, 0, 'an allowlisted file is never an over-budget failure');
	assert.equal(synthetic.allowlisted.length, 0, 'a file under budget is not allowlisted, it is under budget');
	assert.equal(synthetic.stale.length, 1, 'an entry whose file came back under budget must be reported stale');
	assert.match(synthetic.stale[0].why, /at or under/, 'the stale note says why the entry no longer applies');
});
