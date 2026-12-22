// history-fixture-cache.test.mjs — NEGATIVE CONTROLS for the history-fixture
// memoizer in scripts/history-fixture-cache.mjs.
//
// A cache that can HIT on changed bytes is worse than no cache: it reports a
// proof it did not run. These rows copy the real inputs into a temp scratch
// tree, populate a memo there, then mutate ONE input at a time and prove the
// check refuses (MISS -> full generator -> failure) instead of printing HIT.
// They also prove an unchanged second check is a HIT that does not invoke the
// generator, and that a damaged cached result fails even with a matching key.
//
// The generator is INJECTED as a fast stand-in here. It is a test double for
// the real 108,000-tick run, not a new proof surface: the ctest `history-fixture`
// row still drives tools/make-history-fixture.mjs itself, and checkWithCache is
// the exact function the stamper calls (only its two callbacks differ). No env
// variable selects the double; the stamper has no env switch at all.
import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { spawnSync } from 'node:child_process';
import {
	copyFileSync,
	existsSync,
	mkdirSync,
	mkdtempSync,
	readFileSync,
	rmSync,
	writeFileSync
} from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import test from 'node:test';

import {
	cacheKey,
	cachePaths,
	checkWithCache,
	readCacheInputs,
	readCacheRecord
} from '../scripts/history-fixture-cache.mjs';
import { root } from './harness.mjs';

const STAMP_COMMAND = 'node scripts/stamp-history-fixture.mjs --write';
const sha256 = (bytes) => createHash('sha256').update(bytes).digest('hex');
const refuse = (lines) => {
	throw new Error(Array.isArray(lines) ? lines.join('\n') : String(lines));
};

// A byte-exact scratch copy of every input the key reads. The pack is placed
// under scratch/third_party/... regardless of any inherited override, so the
// controls here can never touch the real fixture or the real cache.
function scratchTree() {
	const scratch = mkdtempSync(join(tmpdir(), 'leafos-history-cache-'));
	const paths = {
		...cachePaths(scratch),
		packPath: join(scratch, 'third_party', 'kin-engines', 'pica', 'fixtures', 'catalog.seed.pack')
	};
	const copies = [
		[join(root, 'tests', 'fixtures', 'history.synthetic.json'), paths.specPath],
		[join(root, 'tests', 'fixtures', 'history.synthetic.bin'), paths.imagePath],
		[join(root, 'tools', 'make-history-fixture.mjs'), paths.generatorPath],
		[join(root, 'dist', 'leafos-core.wasm'), paths.wasmPath],
		[join(root, 'third_party', 'kin-engines', 'pica', 'fixtures', 'catalog.seed.pack'), paths.packPath],
		[join(root, 'tests', 'history_fixture.mjs'), paths.verifierPath],
		[join(root, 'scripts', 'stamp-history-fixture.mjs'), paths.stamperPath],
		[join(root, 'scripts', 'history-fixture-cache.mjs'), join(scratch, 'scripts', 'history-fixture-cache.mjs')]
	];
	for (const [from, to] of copies) {
		mkdirSync(join(to, '..'), { recursive: true });
		copyFileSync(from, to);
	}
	return { scratch, paths };
}

// The double reports the bytes the real generator --check would have proved.
// It never writes; invocation is recorded so "HIT without generator" is an
// asserted fact, not an inference from the elapsed time.
function generatorDouble(paths, calls, status = 0) {
	return (args) => {
		calls.push(args.join(' '));
		if (status !== 0) return { status, stdout: 'simulated generator refusal', stderr: '' };
		const spec = JSON.parse(readFileSync(paths.specPath, 'utf8'));
		const image = readFileSync(paths.imagePath);
		return {
			status: 0,
			stdout:
				`history fixture: ${spec.sessions.length} sessions, ${image.length} B, sha256 ${sha256(image)}\n` +
				'  driven: the real generator in the ctest row\n',
			stderr: ''
		};
	};
}

function checker(paths, runGenerator) {
	return () => checkWithCache({
		paths,
		runGenerator,
		// The real stamper's fail() appends this guidance; the double does too,
		// so a control can assert the exact refusal a reader would see.
		fail: (lines) => refuse([...lines, `fix: ${STAMP_COMMAND}`])
	});
}

test('history cache: identical inputs HIT, and the second check never invokes the generator', () => {
	const { scratch, paths } = scratchTree();
	try {
		const calls = [];
		const check = checker(paths, generatorDouble(paths, calls));

		const first = check();
		assert.equal(first.status, 'miss', 'the first check has no memo and drives the generator');
		assert.deepEqual(calls, ['--check'], 'the full generator --check ran exactly once');
		const record = readCacheRecord(paths, first.key);
		assert.ok(record, 'the successful check wrote a memo under the input key');
		assert.equal(record.key, first.key);
		assert.equal(record.image.sha256, first.report.committedSha, 'the memo records the produced image sha');
		assert.equal(record.image.bytes, readFileSync(paths.imagePath).length, 'and its length');
		assert.equal(record.stamp, first.report.computed.stamp, 'and the deterministic stamp');
		assert.match(record.generator_output, /^history fixture:/, 'and the generator success output');

		const second = check();
		assert.equal(second.status, 'hit', 'the unchanged second check is a HIT');
		assert.deepEqual(calls, ['--check'], 'HIT did not invoke the generator');
		assert.equal(second.report.committedSha, first.report.committedSha);
	} finally {
		rmSync(scratch, { recursive: true, force: true });
	}
});

test('history cache: spec, wasm, generator and image mutations each MISS and refuse', () => {
	const { scratch, paths } = scratchTree();
	try {
		const calls = [];
		const check = checker(paths, generatorDouble(paths, calls));
		const seeded = check();
		assert.equal(seeded.status, 'miss');
		assert.ok(readCacheRecord(paths, seeded.key), 'the clean memo exists before any control');

		const controls = [
			{
				name: 'spec bytes',
				path: paths.specPath,
				mutate: (bytes) => {
					const text = bytes.toString('utf8');
					const at = text.indexOf('s7-one-song');
					assert.ok(at > 0, 'the spec still names s7-one-song');
					return Buffer.from(`${text.slice(0, at + 3)}0${text.slice(at + 4)}`, 'utf8');
				}
			},
			{
				name: 'wasm bytes',
				path: paths.wasmPath,
				mutate: (bytes) => {
					const out = Buffer.from(bytes);
					out[out.length >> 1] ^= 0x01;
					return out;
				}
			},
			{
				name: 'generator source bytes',
				path: paths.generatorPath,
				mutate: (bytes) => Buffer.concat([bytes, Buffer.from('\n// negative control\n', 'utf8')])
			},
			{
				name: 'committed image bytes',
				path: paths.imagePath,
				mutate: (bytes) => {
					const out = Buffer.from(bytes);
					out[0] ^= 0xff;
					return out;
				}
			}
		];

		for (const control of controls) {
			const original = readFileSync(control.path);
			const mutated = control.mutate(original);
			assert.notDeepEqual(mutated, original, `${control.name}: the control really changed a byte`);
			writeFileSync(control.path, mutated);
			const before = calls.length;
			let outcome = null;
			let error = null;
			try {
				outcome = check();
			} catch (err) {
				error = err;
			}
			assert.ok(error, `${control.name}: no refusal; the check returned ${outcome?.status}`);
			assert.match(error.message, /stamp is a MISS|is not the sha256 the spec pins|exited 1/);
			assert.ok(error.message.includes(STAMP_COMMAND), `${control.name}: refusal must name --write`);
			assert.ok(calls.length > before, `${control.name}: a cache MISS drives the generator`);
			const mutatedKey = cacheKey(readCacheInputs(paths));
			assert.notEqual(mutatedKey, seeded.key, `${control.name}: the input key moved`);
			assert.equal(readCacheRecord(paths, mutatedKey), null, `${control.name}: no memo was written on failure`);

			writeFileSync(control.path, original);
			assert.equal(check().status, 'hit', `${control.name}: restoring the byte restores the HIT`);
		}
		assert.equal(readFileSync(paths.specPath, 'utf8'), readFileSync(join(root, 'tests', 'fixtures', 'history.synthetic.json'), 'utf8'));
	} finally {
		rmSync(scratch, { recursive: true, force: true });
	}
});

test('history cache: a key HIT still verifies the cached result against the committed fixture', () => {
	const { scratch, paths } = scratchTree();
	try {
		const calls = [];
		const check = checker(paths, generatorDouble(paths, calls));
		const seeded = check();
		assert.equal(seeded.status, 'miss');
		const path = join(paths.cacheDir, `${seeded.key}.json`);
		const clean = JSON.parse(readFileSync(path, 'utf8'));

		// Same key, wrong cached stamp: a matching filename is not a HIT.
		writeFileSync(path, JSON.stringify({ ...clean, stamp: `0${clean.stamp.slice(1)}` }));
		assert.throws(check, (err) => {
			assert.match(err.message, /cached history-fixture result does not match/);
			assert.ok(err.message.includes(STAMP_COMMAND));
			return true;
		}, 'a tampered cached stamp is refused');
		assert.throws(check, /cached history-fixture result does not match/, 'and is refused again, never printed as a HIT');
		rmSync(path); // an owner deleting the damaged memo is the recovery path
		const afterStamp = calls.length;
		assert.equal(checker(paths, generatorDouble(paths, calls))().status, 'miss', 'a missing memo is re-proved');
		assert.ok(calls.length > afterStamp, 'and the full generator runs again');

		// Same key, wrong cached image pin: also refused, never printed as HIT.
		const refreshed = JSON.parse(readFileSync(path, 'utf8'));
		writeFileSync(path, JSON.stringify({
			...refreshed,
			image: { ...refreshed.image, sha256: `0${refreshed.image.sha256.slice(1)}` }
		}));
		assert.throws(checker(paths, generatorDouble(paths, calls)), (err) => {
			assert.match(err.message, /cached history-fixture result does not match/);
			assert.ok(err.message.includes(STAMP_COMMAND));
			return true;
		}, 'a tampered cached image is refused');
	} finally {
		rmSync(scratch, { recursive: true, force: true });
	}
});

test('history cache: a missing input cannot HIT and the generator refuses as before', () => {
	const { scratch, paths } = scratchTree();
	try {
		const calls = [];
		const failing = generatorDouble(paths, calls, 1);
		assert.ok(existsSync(paths.packPath));
		rmSync(paths.packPath);
		assert.throws(
			checker(paths, failing),
			(err) => {
				assert.match(err.message, /cache input is missing/);
				assert.match(err.message, /--check exited 1/);
				return true;
			},
			'a missing listed input falls through to the real generator refusal'
		);
		assert.deepEqual(calls, ['--check'], 'the generator was actually invoked, not skipped');
	} finally {
		rmSync(scratch, { recursive: true, force: true });
	}
});

test('history cache: a real scratch --write clears the memo and the next check re-proves', () => {
	const { scratch, paths } = scratchTree();
	try {
		const logPath = join(scratch, 'generator-invocations.log');
		const calls = [];
		// Seed with the REAL generator bytes, so the stamp in the scratch spec is
		// the shipped one before the deliberate re-baseline below.
		assert.equal(checker(paths, generatorDouble(paths, calls))().status, 'miss');
		assert.ok(existsSync(paths.cacheDir), 'the memo exists before --write');

		// A test double for the 62 s generator, invoked by the REAL stamper in a
		// scratch tree. It writes only its own invocation log, never a fixture.
		writeFileSync(paths.generatorPath, `#!/usr/bin/env node
import { appendFileSync, readFileSync } from 'node:fs';
import { createHash } from 'node:crypto';
appendFileSync(${JSON.stringify(logPath)}, '--check\\n');
const image = readFileSync(${JSON.stringify(paths.imagePath)});
const sha = createHash('sha256').update(image).digest('hex');
process.stdout.write('history fixture: 7 sessions, ' + image.length + ' B, sha256 ' + sha + '\\n');
`);

		const written = spawnSync(process.execPath, [paths.stamperPath, '--write'], {
			cwd: scratch, encoding: 'utf8', maxBuffer: 4 * 1024 * 1024
		});
		assert.equal(written.status, 0, `scratch --write failed: ${written.stderr}\n${written.stdout}`);
		assert.match(written.stdout, /stamped tests\/fixtures\/history\.synthetic\.json/);
		assert.equal(existsSync(paths.cacheDir), false, '--write invalidated every memo');

		const checked = spawnSync(process.execPath, [paths.stamperPath, '--check'], {
			cwd: scratch, encoding: 'utf8', maxBuffer: 4 * 1024 * 1024
		});
		assert.equal(checked.status, 0, `scratch --check failed: ${checked.stderr}\n${checked.stdout}`);
		assert.match(checked.stdout, /MISS/, 'the first check after --write is a MISS');
		assert.match(readFileSync(logPath, 'utf8'), /--check/, 'and the full generator was invoked');
		assert.ok(existsSync(paths.cacheDir), 'the new result was memoized again');
	} finally {
		rmSync(scratch, { recursive: true, force: true });
	}
});

test('history cache: --write is the only re-baseliner and no env switch can check-write', () => {
	const stamper = readFileSync(join(root, 'scripts', 'stamp-history-fixture.mjs'), 'utf8');
	const memoizer = readFileSync(join(root, 'scripts', 'history-fixture-cache.mjs'), 'utf8');
	assert.match(stamper, /args\.length === 1 && args\[0\] === '--write'/, 'only the --write argument re-baselines');
	assert.match(stamper, /clearHistoryCache\(cachePaths\(root\)\)/, '--write invalidates every memo');
	assert.match(stamper, /writeHistoryStamp\(\)/, 'the spec is written only through the one writer');
	assert.doesNotMatch(stamper, /process\.env/, 'the stamper has no environment switch');
	assert.doesNotMatch(memoizer, /writeFileSync\([^)]*SPEC/, 'the memoizer never writes a tracked input');
	assert.match(memoizer, /build\/history-fixture-cache/, 'the memo lives under gitignored build/');
});
