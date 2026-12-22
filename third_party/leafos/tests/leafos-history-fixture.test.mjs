import assert from 'node:assert/strict';
import test from 'node:test';
import { execFileSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { missingTool, root } from './harness.mjs';
import { buildDir, PACK_FIXTURE, PACK_RELEASES, rasterBin, runnerBin, wasmArtifact } from './leafos_env.mjs';

import { DESIGN_SKIP } from './expect_table.mjs';
import {
  checkHistoryFixture,
  contentStamp,
  ensureHistoryFixture,
  historyInputs,
  STAMP_COMMAND
} from './history_fixture.mjs';

// ── The SYNTHETIC HISTORY fixture (tests/fixtures/history.synthetic.*) ────
// A user image with SEVEN FABRICATED listening sessions in its history ring, so
// the HISTORY screen has rows to draw in the emulator and in a test without
// anyone sitting still for half an hour. The rows are fiction; the BYTES are
// not — tools/make-history-fixture.mjs drives `dist/leafos-core.wasm` through
// `tests/fixtures/history.synthetic.json` (mount the pinned pack, set the host
// clock, advance playback, let the session gap close each session) and writes
// what `lk_wasm_user_save` returns. Nothing here re-derives the image: no CRC,
// no offsets, no layout — that is the core's (AGENTS.md §2).
//
// COST, AND WHY THE NODE HALF DOES NOT PAY IT. One generator run is ~13 s (one
// 108,000-tick gap). The determinism row is CONTENT-KEYED
// (tests/history_fixture.mjs) and CHECK-ONLY: while the stamp over the spec,
// the generator, the core and the pack matches, the generator is NOT re-run —
// same inputs, same bytes by construction. A stamp MISS FAILS with
// `node scripts/stamp-history-fixture.mjs --write` and writes nothing; a gate
// may never re-baseline the tree it is measuring. ctest's `history-fixture` row
// memoizes that generator --check proof under build/ by input BYTES: the first
// check (or any input change) drives the generator, a repeat re-verifies the
// committed fixture against the cached result and skips only the ticks.
//
// WHAT IT DOES NOT PROVE. It does not close GROUNDWORK §11. Every session in the
// fixture is CLOSED through the real gap before the save, so an IN-PROGRESS
// session is still absent from `lk_wasm_history_count` and a device still needs
// half an hour of stillness (or a host reading 1800 s past the last advance)
// before its first row appears. A populated HISTORY screen here says the data
// model can hold history, NOT that the experience is fixed. docs/RADIAL_OS.md §14
// says the same where a reader meets it.
const HISTORY_DIR = join(root, 'tests', 'fixtures');
const HISTORY_SPEC_PATH = join(HISTORY_DIR, 'history.synthetic.json');
const HISTORY_IMAGE_PATH = join(HISTORY_DIR, 'history.synthetic.bin');
const historySpec = JSON.parse(readFileSync(HISTORY_SPEC_PATH, 'utf8'));
// `lk_wasm_history_field(idx, 0..6)`; the field order is the screen's NEWEST-FIRST HISTORY order.
const HISTORY_FIELDS = [
	'start_s',
	'end_s',
	'first_release_id',
	'first_track_no',
	'last_release_id',
	'last_track_no',
	'untimed'
];
// The negative LK_USER_ERR_* codes the reader refuses with (leafos_user.h:180-190).
const USER_ERR = { MAGIC: -7, VERSION: -8, CRC: -9, LENGTH: -10 };

// Load a candidate image through the PUBLIC wire on a FRESH instance, then read
// every recorded session back field by field (and the screen's own stamp strings,
// newest first). A fresh instance is the point: the rows are read out of the
// bytes, not out of the model that wrote them.
function readHistoryImage(blob) {
	const wasm = new WebAssembly.Instance(new WebAssembly.Module(readFileSync(wasmArtifact)), {}).exports;
	assert.equal(wasm.lk_wasm_init(), 1, 'wasm init carves the static arena');
	new Uint8Array(wasm.memory.buffer).set(blob, wasm.lk_wasm_user_blob());
	const rc = wasm.lk_wasm_user_load(blob.length);
	const rows = [];
	const stamps = [];
	const count = wasm.lk_wasm_history_count();
	for (let i = 0; i < count; i++) {
		const row = { idx: i };
		for (let f = 0; f < HISTORY_FIELDS.length; f++) {
			row[HISTORY_FIELDS[f]] = wasm.lk_wasm_history_field(i, f);
		}
		rows.push(row);
	}
	// The screen's order is NEWEST FIRST and its stamp is bytes in the list
	// scratch, not a struct (leafos_wasm.h "HISTORY, in the screen's NEWEST-FIRST
	// order").
	for (let i = 0; i < count; i++) {
		const n = wasm.lk_wasm_history_stamp(i);
		stamps.push(
			n < 0 ? null : Buffer.from(new Uint8Array(wasm.memory.buffer, wasm.lk_wasm_list_text(), n)).toString('latin1')
		);
	}
	return { wasm, rc, count, rows, stamps };
}

test('history fixture: the committed image loads and every field matches the spec', () => {
	const blob = readFileSync(HISTORY_IMAGE_PATH);
	assert.equal(blob.length, historySpec.image.bytes, 'the committed image is the size the core reports');
	// MAGIC, VERSION, LENGTH and CRC all pass — lk_wasm_user_load only answers 0
	// after every check (src/user.c lk_user_load: "EVERY CHECK BEFORE THE FIRST
	// WRITE").
	const { wasm, rc, count, rows, stamps } = readHistoryImage(blob);
	assert.equal(rc, 0, 'lk_wasm_user_load accepts the fixture (0 = MAGIC/VERSION/LENGTH/CRC valid)');
	assert.equal(count, historySpec.sessions.length, 'the image holds exactly the sessions the spec describes');
	assert.equal(wasm.lk_wasm_history_rows(), count, 'and the HISTORY screen lists the same number of rows');

	// Field by field, for EVERY session, oldest first — the spec is the expected
	// value, not a number copied out of this run.
	for (const [i, want] of historySpec.sessions.entries()) {
		const got = rows[i];
		for (const k of HISTORY_FIELDS) {
			assert.equal(got[k], want.expect[k], `session ${want.id} field ${k}`);
		}
		// Newest-first index for the screen's own stamp string.
		assert.equal(stamps[count - 1 - i], want.expect.stamp, `session ${want.id} stamp`);
	}

	// Past the end is a refusal, never a zero row: the count is the whole list.
	assert.equal(wasm.lk_wasm_history_field(count, 0), -1, 'reading past the list answers -1');
	assert.equal(wasm.lk_wasm_history_field(0, 7), -1, 'an unknown field answers -1');
});

test('history fixture: the rows have the SHAPE of real history, not one repeated row', () => {
	const { rows, stamps } = readHistoryImage(readFileSync(HISTORY_IMAGE_PATH));
	const shape = historySpec.shape;
	const timed = rows.filter((r) => r.untimed === 0);
	const untimed = rows.filter((r) => r.untimed === 1);

	// At least six sessions, and the spec's own count.
	assert.ok(rows.length >= 6, `at least six sessions (${rows.length})`);
	assert.equal(rows.length, shape.sessions, 'the spec says how many');

	// Several distinct releases from the shipped TEN, and more than one.
	const releases = [...new Set(rows.flatMap((r) => [r.first_release_id, r.last_release_id]))].sort((a, b) => a - b);
	assert.ok(releases.length >= 4, `several distinct releases (${releases.join(',')})`);
	for (const id of releases) {
		assert.ok(historySpec.pack.release_ids.includes(id), `release ${id} is one of the shipped ten`);
	}
	assert.deepEqual(releases, [...shape.distinct_releases].sort((a, b) => a - b), 'the spec lists them');

	// A session that MOVED: first and last release differ. Without one, a bug that
	// recorded only the opening entry would pass every other assertion here.
	const moved = rows.filter((r) => r.first_release_id !== r.last_release_id);
	assert.ok(moved.length > 0, 'at least one session moved between releases');
	assert.deepEqual(
		moved.map((r) => historySpec.sessions[r.idx].id),
		shape.moved_sessions,
		'the spec names the sessions that moved'
	);

	// A track_no other than 0 — the pack's releases ship different track numbers,
	// so a fixture of 0/0 hand-built rows would be visibly synthetic.
	const nonzero = rows.filter((r) => r.first_track_no !== 0 || r.last_track_no !== 0);
	assert.equal(nonzero.length, rows.length, 'every row carries the pack track number, not a 0 placeholder');
	assert.deepEqual(
		nonzero.map((r) => historySpec.sessions[r.idx].id),
		shape.nonzero_track_sessions,
		'the spec names them'
	);

	// EXACTLY ONE untimed session, mixed with timed ones: the 0/0 + flag pair the
	// screen draws as UNTIMED (never 00:00).
	assert.equal(untimed.length, shape.untimed_sessions.length, 'the spec says how many untimed sessions');
	assert.equal(untimed.length, 1, 'one untimed session');
	assert.ok(timed.length >= 5, 'mixed with timed ones');
	for (const r of untimed) {
		assert.equal(r.start_s, 0, 'an untimed session carries no start epoch');
		assert.equal(r.end_s, 0, 'and no end epoch');
	}
	assert.ok(stamps.includes('UNTIMED'), 'and the screen draws the word, not a midnight stamp');
	for (const r of timed) {
		assert.ok(r.start_s > 0 && r.end_s > r.start_s, `session ${r.idx} is timed and ends after it starts`);
		assert.equal(r.end_s - r.start_s >= 1800, true, `session ${r.idx} is at least the 1800 s rule long`);
	}

	// Stamps spread across DAYS, not minutes: a fixture of seven rows in one
	// evening would not exercise the stamp at all.
	const starts = timed.map((r) => r.start_s);
	const spanned = Math.floor((Math.max(...starts) - Math.min(...starts)) / 86400);
	assert.ok(spanned >= 4, `the timed stamps span ${spanned} days`);
	assert.equal(spanned, shape.timed_days_spanned, 'the spec says how many days');
});

test('history fixture: a WRONG image is still refused (the reader is not accepting anything)', () => {
	const good = readFileSync(HISTORY_IMAGE_PATH);
	const { wasm, count } = readHistoryImage(good);
	const before = [];
	for (let i = 0; i < count; i++) {
		before.push(HISTORY_FIELDS.map((_, f) => wasm.lk_wasm_history_field(i, f)));
	}
	// Each mutation goes through the same scratch, and each refusal must leave the
	// core EXACTLY as the accepted load left it ("a REFUSED load writes not one
	// byte of core state", leafos_wasm.h lk_wasm_user_load).
	const attempt = (mutate, len, expect, what) => {
		const bad = Buffer.from(good);
		mutate(bad);
		new Uint8Array(wasm.memory.buffer).set(bad, wasm.lk_wasm_user_blob());
		assert.equal(wasm.lk_wasm_user_load(len ?? bad.length), expect, what);
		assert.equal(wasm.lk_wasm_history_count(), count, `${what}: the count did not move`);
		for (let i = 0; i < count; i++) {
			assert.deepEqual(
				HISTORY_FIELDS.map((_, f) => wasm.lk_wasm_history_field(i, f)),
				before[i],
				`${what}: row ${i} did not move`
			);
		}
	};
	// One byte in the CRC (the trailer, offset 4810..4813) => LK_USER_ERR_CRC.
	attempt((b) => (b[b.length - 1] ^= 0xff), null, USER_ERR.CRC, 'a flipped CRC byte');
	// A flipped MAGIC => LK_USER_ERR_MAGIC; a NEWER VERSION => LK_USER_ERR_VERSION.
	attempt((b) => (b[0] = 0x58), null, USER_ERR.MAGIC, 'a bad magic');
	attempt((b) => (b[4] = 0x02), null, USER_ERR.VERSION, 'an unknown image version');
	// The header's payload LENGTH and a short buffer => LK_USER_ERR_LENGTH.
	attempt((b) => (b[6] = (b[6] + 1) & 0xff), null, USER_ERR.LENGTH, 'a payload length that disagrees');
	attempt((b) => {}, good.length - 1, USER_ERR.LENGTH, 'a truncated image');

	// The accepted image still loads after every refusal: the refusals were
	// refusals, not a corrupting parse.
	new Uint8Array(wasm.memory.buffer).set(good, wasm.lk_wasm_user_blob());
	assert.equal(wasm.lk_wasm_user_load(good.length), 0, 'the fixture still loads clean');
	assert.equal(wasm.lk_wasm_history_count(), count, 'with every session intact');
});

test('history fixture: the committed image is the locked sha256', { skip: DESIGN_SKIP }, () => {
	const committed = readFileSync(HISTORY_IMAGE_PATH);
	assert.equal(committed.length, historySpec.image.bytes, 'the committed image is the spec size');
	const committedSha = createHash('sha256').update(committed).digest('hex');
	// DESIGN golden (switchable): the committed IMAGE is a pin, so a redesign
	// re-baselines it deliberately (tools/make-history-fixture.mjs writes the new
	// bytes, the spec records the new sha256). NOTE: ctest's own `history-fixture`
	// row (CMakeLists.txt, scripts/stamp-history-fixture.mjs --check) compares the
	// same image through the generator and is NOT switchable from here.
	assert.equal(committedSha, historySpec.image.sha256, 'the committed bytes are the locked sha256');
});

test('history fixture: the generator is deterministic (content key, CHECK-ONLY)', (t) => {
	const result = ensureHistoryFixture();
	const key = `${result.computed.stamp.slice(0, 16)}…`;
	t.diagnostic(`history fixture: HIT — stamp ${key} over spec+generator+wasm+pack; this row ran no generator and wrote no file`);

	// A hit is still a determinism proof: the stamp is a sha256 over the exact
	// bytes of the spec, the generator, the core and the pack, so a matching
	// stamp says these ARE the inputs a real run produced this image from — same
	// inputs, same bytes, by construction. The pin below says WHICH bytes, and
	// nothing here can excuse it. ctest's `history-fixture` row drives the
	// generator with --check on a cold/missed cache and memoizes that proof by
	// input bytes; this row is the cheap node opinion.
	assert.equal(result.status, 'hit', 'a gate may not repair a stale stamp');
	assert.equal(result.ran, false, 'the node half does not run the generator');
	assert.equal(result.restamped, false, 'and it writes nothing');
	assert.equal(result.reason.length, 0, 'a hit names no moved input');
	assert.equal(historySpec.image.bytes, readFileSync(HISTORY_IMAGE_PATH).length, 'the committed image is the spec size');
	assert.equal(result.committedSha, result.pinSha, 'the committed bytes are the sha256 the spec pins');
});

test('history fixture: a stamp MISS or an image-sha MISS refuses by name and writes nothing', () => {
	const inputs = historyInputs();
	const before = readFileSync(HISTORY_SPEC_PATH, 'utf8');

	// The v0.36.0 shape: only the artefact's bytes moved. The old check ran the
	// generator and re-stamped the spec inside the gate; now the check refuses
	// and names the one command allowed to write.
	const wasm = Buffer.from(inputs.wasmBytes);
	wasm[wasm.length >> 1] ^= 0x01;
	assert.throws(
		() => checkHistoryFixture({ ...inputs, wasmBytes: wasm }),
		(err) => {
			assert.match(err.message, /stamp is a MISS/);
			assert.match(err.message, /wasm/);
			assert.ok(err.message.includes(STAMP_COMMAND), 'the refusal must name the stamping command');
			return true;
		}
	);

	// A moved image is a different refusal: the sha pin is checked before the
	// stamp, and neither branch is allowed to touch the spec.
	const image = Buffer.from(readFileSync(HISTORY_IMAGE_PATH));
	image[0] ^= 0xff;
	assert.throws(
		() => checkHistoryFixture(inputs, image),
		(err) => {
			assert.match(err.message, /is not the sha256 the spec pins/);
			assert.ok(err.message.includes(STAMP_COMMAND), 'the refusal must name the re-baselining command');
			return true;
		}
	);
	assert.equal(readFileSync(HISTORY_SPEC_PATH, 'utf8'), before, 'no check rewrote the fixture spec');
});

test('history fixture: the stamp is a CONTENT key — one byte of any input is a MISS', () => {
	const inputs = historyInputs();
	const base = contentStamp(inputs);

	// The spec: ONE byte, a letter inside a session id. Not whitespace — a
	// canonical-JSON key would normalise that away, and this hashes the TEXT of the
	// spec with only the stamp block excised (the block is the one part a run
	// writes, so it cannot be in the pre-image).
	const at = inputs.specText.indexOf('s7-one-song');
	assert.ok(at > 0, 'the spec still names s7-one-song');
	const oneByte = `${inputs.specText.slice(0, at + 3)}${inputs.specText[at + 3] === 'o' ? '0' : 'o'}${inputs.specText.slice(at + 4)}`;
	assert.equal(oneByte.length, inputs.specText.length, 'the edit is one byte, not a re-write');
	assert.notEqual(oneByte, inputs.specText, 'and it did move that byte');
	assert.notEqual(
		contentStamp({ ...inputs, specText: oneByte }).stamp,
		base.stamp,
		'one byte of the spec is a MISS (not a hit with a stale fixture)'
	);

	// The generator, the core and the pack: same rule, one byte each, taken in the
	// middle so the edit is inside the artefact rather than its header or newline.
	for (const name of ['generator', 'wasm', 'pack']) {
		const bytes = Buffer.from(inputs[`${name}Bytes`]);
		bytes[bytes.length >> 1] ^= 0x01;
		assert.notEqual(
			contentStamp({ ...inputs, [`${name}Bytes`]: bytes }).stamp,
			base.stamp,
			`one byte of the ${name} is a MISS`
		);
	}

	// And the same bytes recompute to the same stamp: the key is CONTENT, so two
	// runs over an unchanged tree agree and the second one is a hit — which is the
	// whole saving, and why nothing about it is time-based.
	assert.equal(contentStamp(historyInputs()).stamp, base.stamp, 'the stamp is a function of the bytes, not of when it was taken');
});

test('history fixture: the synthetic marker is where a reader meets it', () => {
	// The spec must SAY what the rows are: fabricated sessions written by a
	// generator, not captured from a device or a person.
	assert.equal(historySpec.synthetic, true, 'the spec carries "synthetic": true');
	assert.match(historySpec.note, /FABRICATED/i, 'and says the sessions are fabricated');
	assert.match(historySpec.note, /NOT captured from a device/i, 'and not captured from a device');
	// And the doc must say the same where a reader of the screen will look — plus
	// the sentence that keeps the fixture from being read as the §11 fix.
	const doc = readFileSync(join(root, 'docs', 'RADIAL_OS.md'), 'utf8');
	assert.match(doc, /history\.synthetic/, 'RADIAL_OS.md names the fixture');
	assert.match(doc, /does NOT change[\s\S]{0,40}§11/, 'RADIAL_OS.md says it does not change §11');
	assert.match(doc, /in-progress\s+session\s+is\s+still\s+absent/i, 'and says an in-progress session is still absent');
});
