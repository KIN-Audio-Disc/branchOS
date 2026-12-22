#!/usr/bin/env node
// stamp-history-fixture.mjs — the ONLY command allowed to re-baseline the
// synthetic history fixture's CONTENT KEY (and, when the generator's bytes
// moved, its image.sha256/bytes pin).
//
// The common gate does not stamp anything. `tests/history_fixture.mjs` checks
// the key; this script's --check mode adds the generator's own in-memory
// regeneration proof and fails with the --write command on a miss, leaving the
// tree untouched. The proof is MEMOIZED by scripts/history-fixture-cache.mjs
// under build/: a repeat check over identical input BYTES re-verifies the
// committed fixture against the cached result and skips only the 108,000 ticks,
// never a verification. --write is the explicit owner/tool act: it clears the
// memo, runs the generator for real, updates the image pin if the bytes
// deliberately changed, then writes the determinism line through the one
// writer in tests/history_fixture.mjs.
//
// USAGE
//   node scripts/stamp-history-fixture.mjs --check   # read-only; the ctest row
//   node scripts/stamp-history-fixture.mjs --write   # regenerate + stamp
//   node scripts/stamp-history-fixture.mjs --help
import { spawnSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { readFileSync, writeFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';

import {
	checkHistoryFixture,
	HISTORY_IMAGE_PATH,
	HISTORY_SPEC_PATH,
	STAMP_COMMAND,
	writeHistoryStamp
} from '../tests/history_fixture.mjs';
import {
	cachePaths,
	checkWithCache,
	CACHE_DIR_REL,
	clearHistoryCache
} from './history-fixture-cache.mjs';

const root = fileURLToPath(new URL('..', import.meta.url));
const GENERATOR_REL = 'tools/make-history-fixture.mjs';
const SPEC_REL = 'tests/fixtures/history.synthetic.json';
const sha256 = (bytes) => createHash('sha256').update(bytes).digest('hex');

function usage() {
	console.log(`stamp-history-fixture.mjs — check or re-stamp the synthetic history fixture.

  --check   read-only: verify the content key and image sha256, then prove it
            with the generator in --check mode (regenerate, compare, write
            nothing). The result is memoized under build/ by input BYTES; a
            repeat over unchanged inputs re-verifies the committed fixture and
            prints HIT without driving the 108,000 ticks again. A miss fails
            and names the --write command. This is the ctest row.
  --write   explicit re-baseline: regenerate tests/fixtures/history.synthetic.bin,
            update image.sha256/bytes if the bytes deliberately moved, and write
            the determinism line. Commit the spec (and the image, if it moved)
            together with the artefact that produced them.

No gate calls --write. It is the owner/tool act, not an implicit cache repair.`);
}

function fail(lines) {
	console.error('\nstamp-history-fixture: FAILED');
	for (const line of lines) console.error(`  ${line}`);
	console.error(`  fix: ${STAMP_COMMAND}`);
	process.exit(1);
}

function runGenerator(args) {
	return spawnSync(process.execPath, [GENERATOR_REL, ...args], {
		cwd: root,
		encoding: 'utf8',
		maxBuffer: 32 * 1024 * 1024
	});
}

function generatorSaid(result) {
	return String(result.stderr ?? '').trim() || String(result.stdout ?? '').trim() || '(no output)';
}

// CHECK. The content key is checked FIRST: a stale key is a refusal even when
// the generator would reproduce the committed image (that is the v0.36.0 case
// exactly — the wasm moved, the image did not). checkWithCache drives the full
// generator --check on a miss and only then memoizes its result; on a key hit
// it re-verifies the committed spec/stamp/image against that result before
// saying HIT. It writes nothing tracked in either outcome.
function check() {
	const outcome = checkWithCache({
		paths: cachePaths(root),
		runGenerator,
		fail
	});
	console.log(`stamp-history-fixture: ${outcome.status.toUpperCase()} — stamp ${outcome.report.computed.stamp.slice(0, 16)}…`);
	console.log(`  image ${outcome.report.committedSha.slice(0, 16)}… · ${outcome.said}`);
	if (outcome.status === 'hit') {
		console.log('  read-only: no file was written');
	} else {
		console.log(`  memoized under ${CACHE_DIR_REL}/ after the full generator --check; no tracked file changed`);
	}
}

// One targeted edit per pin, anchored to the image object's own layout. The
// spec is a hand-readable file; rewriting it wholesale would churn every line
// and hide the one fact that changed.
function updateImagePin(text, sha, bytes) {
	const shaLine = /^(\t\t"sha256": ")[0-9a-f]{64}(",\n)/m;
	const bytesLine = /^(\t\t"bytes": )\d+(,\n\t\t"sha256": ")/m;
	if ((text.match(shaLine) ?? []).length !== 1 || (text.match(bytesLine) ?? []).length !== 1) {
		fail([`cannot update ${SPEC_REL}: the image pin lines are not unique`]);
	}
	const withSha = text.replace(shaLine, (_m, prefix, suffix) => `${prefix}${sha}${suffix}`);
	return withSha.replace(bytesLine, (_m, prefix, suffix) => `${prefix}${bytes}${suffix}`);
}

// WRITE. A generator whose produced sha differs from the spec pin writes the
// new blob and then refuses (tools/make-history-fixture.mjs says exactly that).
// That refusal is the deliberate re-baseline path: read the bytes it just wrote,
// record them in the spec, prove the generator agrees with the new pin, then
// stamp the spec. Any OTHER generator failure is not papered over.
function write() {
	// --write is the only re-baseliner: drop every memo BEFORE any input can
	// move, so the next --check must re-prove the new bytes with the generator.
	clearHistoryCache(cachePaths(root));
	const before = readFileSync(HISTORY_SPEC_PATH, 'utf8');
	const generated = runGenerator([]);
	let text = readFileSync(HISTORY_SPEC_PATH, 'utf8');

	if (generated.status !== 0) {
		const mismatch = /the spec's image\.sha256 is [0-9a-f]+, this run produced ([0-9a-f]+)/.exec(
			generatorSaid(generated)
		);
		if (!mismatch) {
			fail([
				`node ${GENERATOR_REL} exited ${generated.status ?? '?'}, and not with an image-pin mismatch:`,
				generatorSaid(generated),
				'the fixture may have been rewritten; inspect git status before re-running'
			]);
		}
		const blob = readFileSync(HISTORY_IMAGE_PATH);
		if (sha256(blob) !== mismatch[1]) {
			fail([
				`the generator reported sha ${mismatch[1]} but ${HISTORY_IMAGE_PATH} hashes to ${sha256(blob)}`,
				'refusing to record a pin for bytes it did not write'
			]);
		}
		text = updateImagePin(text, mismatch[1], blob.length);
		writeFileSync(HISTORY_SPEC_PATH, text);
		const proof = runGenerator(['--check']);
		if (proof.status !== 0) {
			fail([`the new image pin does not reproduce: ${generatorSaid(proof)}`]);
		}
		console.log(`stamp-history-fixture: image re-baselined — ${blob.length} B / sha256 ${mismatch[1]}`);
	} else {
		console.log(`stamp-history-fixture: image regenerated — ${generatorSaid(generated).split('\n')[0]}`);
	}

	if (readFileSync(HISTORY_SPEC_PATH, 'utf8') !== text) {
		fail(['the spec changed under the stamper; re-run the command']);
	}
	const computed = writeHistoryStamp();
	try {
		const report = checkHistoryFixture();
		console.log(`stamp-history-fixture: stamped ${SPEC_REL} — ${computed.stamp}`);
		console.log(`  stamp key: spec ${computed.spec_sha256.slice(0, 16)}… · generator ${computed.generator_sha256.slice(0, 16)}…`);
		console.log(`             wasm ${computed.wasm_sha256.slice(0, 16)}… · pack ${computed.pack_sha256.slice(0, 16)}…`);
		console.log(`  check after write: HIT (image ${report.committedSha.slice(0, 16)}…)`);
	} catch (err) {
		fail([`the stamp was written but the check still misses: ${String(err.message ?? err)}`]);
	}
	if (readFileSync(HISTORY_SPEC_PATH, 'utf8') === before) {
		console.log('  no spec bytes changed — the recorded key was already current');
	}
}

const args = process.argv.slice(2);
if (args.length === 1 && (args[0] === '--help' || args[0] === '-h')) {
	usage();
} else if (args.length === 0 || (args.length === 1 && args[0] === '--check')) {
	check();
} else if (args.length === 1 && args[0] === '--write') {
	write();
} else {
	console.error(`stamp-history-fixture: unknown argument(s): ${args.join(' ')}`);
	console.error('  usage: node scripts/stamp-history-fixture.mjs [--check | --write | --help]');
	process.exit(2);
}
