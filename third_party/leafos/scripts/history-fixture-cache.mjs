// history-fixture-cache.mjs — MEMOIZATION of the synthetic history fixture's
// full generator proof. A cache entry is a replayable result, never a skip.
//
// WHAT IS MEMOIZED. `tools/make-history-fixture.mjs --check` drives the pinned
// wasm through 108,000 ticks (~62 s here) and proves the committed image is
// byte-for-byte what those exact INPUTS produce. That result is a deterministic
// function of the bytes below, so a second check over the same bytes may read
// the recorded proof instead of paying the ticks again. NOTHING here accepts a
// cached result unless the committed spec, its stamp, its image pin and the
// image bytes still agree with it (see `verifyCommitted` / `checkWithCache`).
//
// THE KEY IS OVER BYTES, NEVER MTIMES. Every file the generator reads is in it:
// the spec, the generator's own source, dist/leafos-core.wasm, and the pinned
// catalogue pack it mounts. In --check the generator also reads the committed
// image, so that is in the key too. The two programs that DEFINE and VERIFY the
// proof (tests/history_fixture.mjs, scripts/stamp-history-fixture.mjs) and this
// module are in it as well: an edit to the verifier or the memoizer must make
// every old entry a MISS, not silently inherit a result proved under other
// rules. Missing any of these files is a refusal that still runs the full
// generator (so the failure is the generator's own, as before), never a HIT.
//
// WHAT IS NOT IN THE KEY: a generated header or table, because the generator
// consumes none — its GAP_TICKS/SECONDS and screen constants are literals in
// its own source, which IS in the key. If it ever starts reading a generated
// file, add it to `readCacheInputs` in the same change: a cache that omits an
// input is a cache that can HIT on a changed proof.
//
// The key is content-addressed under build/history-fixture-cache/ (gitignored).
// `--write` deletes that directory before it re-baselines; no gate rewrites a
// tracked file and no environment variable turns a check into a write.
import { createHash } from 'node:crypto';
import { existsSync, mkdirSync, readFileSync, renameSync, rmSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';

import { contentStamp, movedInputs, STAMP_COMMAND } from '../tests/history_fixture.mjs';

export const CACHE_VERSION = 'leafos-history-fixture-memo-v1';
export const CACHE_DIR_REL = join('build', 'history-fixture-cache');
const GENERATOR_REL = 'tools/make-history-fixture.mjs';

const sha256 = (bytes) => createHash('sha256').update(bytes).digest('hex');
const firstLine = (text) => String(text ?? '').trim().split('\n')[0] ?? '';

// The order is part of the key's pre-image; it is fixed, not directory order.
const INPUT_LABELS = ['spec', 'generator', 'wasm', 'pack', 'image', 'verifier', 'stamper', 'cache-module'];

export function cachePaths(root) {
	const engines = process.env.LEAFOS_KIN_ENGINES_DIR ?? join(root, 'third_party', 'kin-engines');
	return {
		specPath: join(root, 'tests', 'fixtures', 'history.synthetic.json'),
		imagePath: join(root, 'tests', 'fixtures', 'history.synthetic.bin'),
		generatorPath: join(root, GENERATOR_REL),
		wasmPath: join(root, 'dist', 'leafos-core.wasm'),
		// The same override the generator and tests/history_fixture.mjs honour.
		packPath: join(engines, 'pica', 'fixtures', 'catalog.seed.pack'),
		verifierPath: join(root, 'tests', 'history_fixture.mjs'),
		stamperPath: join(root, 'scripts', 'stamp-history-fixture.mjs'),
		cacheDir: join(root, CACHE_DIR_REL)
	};
}

// Read every input ONCE per check; a writer racing the check cannot make the
// key describe bytes other than the ones verified. A missing input throws and
// the caller falls through to the full generator instead of reading the cache.
export function readCacheInputs(paths) {
	const files = {
		spec: paths.specPath,
		generator: paths.generatorPath,
		wasm: paths.wasmPath,
		pack: paths.packPath,
		image: paths.imagePath,
		verifier: paths.verifierPath,
		stamper: paths.stamperPath
	};
	const inputs = {};
	for (const [label, path] of Object.entries(files)) {
		if (!existsSync(path)) throw new Error(`a cache input is missing: ${path}`);
		inputs[label] = readFileSync(path);
	}
	inputs['cache-module'] = readFileSync(fileURLToPath(import.meta.url));
	return inputs;
}

// SHA256 over version + (label, byte length, byte digest) for every input.
// Length-prefixing keeps two adjacent inputs from aliasing; nothing here reads
// a timestamp, a git ref or the cache directory's own contents.
export function cacheKey(inputs) {
	const hash = createHash('sha256');
	hash.update(`${CACHE_VERSION}\n`, 'utf8');
	for (const label of INPUT_LABELS) {
		const bytes = inputs[label];
		if (!Buffer.isBuffer(bytes)) throw new Error(`cache input ${label} was not read as bytes`);
		hash.update(`${label} ${bytes.length} ${sha256(bytes)}\n`, 'utf8');
	}
	return hash.digest('hex');
}

// The committed side of the proof. This is the SAME content key the node suite
// checks (tests/history_fixture.mjs: contentStamp/checkHistoryFixture) — reused
// rather than re-implemented, so the HIT path cannot drift from the cheap path.
// A HIT is printed only after this passes AND the cached result matches it.
export function verifyCommitted(inputs) {
	const specText = inputs.spec.toString('utf8');
	const spec = JSON.parse(specText);
	const computed = contentStamp({
		specText,
		generatorBytes: inputs.generator,
		wasmBytes: inputs.wasm,
		packBytes: inputs.pack
	});
	const recorded = spec.determinism ?? null;
	const pinSha = spec.image?.sha256 ?? null;
	const committedSha = sha256(inputs.image);

	if (!pinSha || committedSha !== pinSha) {
		throw new Error(
			`the committed fixture (${committedSha}) is not the sha256 the spec pins (${pinSha}) — ` +
				'somebody edited one of the two by hand\n' +
				`  re-baseline deliberately with ${STAMP_COMMAND}; this check wrote nothing`
		);
	}
	if (!Number.isInteger(spec.image?.bytes) || spec.image.bytes !== inputs.image.length) {
		throw new Error(
			`the committed fixture is ${inputs.image.length} B, the spec pins ${spec.image?.bytes} B\n` +
				`  re-baseline deliberately with ${STAMP_COMMAND}; this check wrote nothing`
		);
	}
	if (!recorded || recorded.stamp !== computed.stamp) {
		const reason = movedInputs(recorded, computed).join(', ');
		throw new Error(
			`the history fixture stamp is a MISS (${reason}); the spec records ${recorded?.stamp ?? '(no stamp recorded)'}, ` +
				`these bytes compute ${computed.stamp}\n` +
				`  regenerate and stamp with ${STAMP_COMMAND}\n` +
				'  this is a check only: no gate rewrites the fixture'
		);
	}
	return { computed, recorded, committedSha, pinSha };
}

export function cacheRecordPath(paths, key) {
	return join(paths.cacheDir, `${key}.json`);
}

// A damaged or foreign entry is treated as a MISS: the full generator runs and
// replaces it. It is never treated as a HIT. The key is checked twice — by the
// filename we look up and by the record we read — so a copied file cannot prove
// another input set.
export function readCacheRecord(paths, key) {
	const path = cacheRecordPath(paths, key);
	if (!existsSync(path)) return null;
	try {
		const record = JSON.parse(readFileSync(path, 'utf8'));
		if (record?.cache_version !== CACHE_VERSION || record?.key !== key) return null;
		if (typeof record.image?.sha256 !== 'string' || !Number.isInteger(record.image?.bytes)) return null;
		if (typeof record.stamp !== 'string' || typeof record.stamp_version !== 'string') return null;
		if (typeof record.generator_output !== 'string' || typeof record.generator_line !== 'string') return null;
		return record;
	} catch {
		return null;
	}
}

export function writeCacheRecord(paths, key, record) {
	mkdirSync(paths.cacheDir, { recursive: true });
	const target = cacheRecordPath(paths, key);
	const temp = `${target}.tmp-${process.pid}`;
	writeFileSync(temp, `${JSON.stringify(record, null, 2)}\n`);
	renameSync(temp, target);
}

// --write is the only re-baseliner: it invalidates every memo before changing
// any input, so a later check must re-prove the new bytes with the generator.
export function clearHistoryCache(paths) {
	rmSync(paths.cacheDir, { recursive: true, force: true });
}

function generatorSaid(result) {
	return String(result.stderr ?? '').trim() || String(result.stdout ?? '').trim() || '(no output)';
}

function generatorRefusal(intro, runGenerator, detail) {
	const proof = runGenerator(['--check']);
	return [
		intro,
		detail,
		proof.status === 0
			? `the generator still reproduces the committed image: ${firstLine(proof.stdout)}`
			: `node ${GENERATOR_REL} --check exited ${proof.status ?? '?'}: ${generatorSaid(proof)}`,
		'this check wrote no files'
	];
}

// THE ONE CHECK PATH. `runGenerator` and `fail` are injected so a focused node
// test can drive the same decisions in a scratch tree without paying 62 s per
// control; the stamper passes the real generator and its exiting fail(). The
// injection is a JS parameter, never an environment variable — no env can turn
// this check into a write or into a HIT.
export function checkWithCache({ paths, runGenerator, fail }) {
	const refuse = (lines) => {
		fail(lines);
		// A fail() that only logs must not fall through into a hit.
		throw new Error('the history-fixture check refused but did not stop');
	};

	let inputs;
	let key;
	try {
		inputs = readCacheInputs(paths);
		key = cacheKey(inputs);
	} catch (err) {
		// A missing listed input means there is NO cache. Run the full generator
		// so the refusal says exactly what the old check said.
		const proof = runGenerator(['--check']);
		return refuse([
			`the history-fixture cache cannot be used: ${String(err.message ?? err)}`,
			`node ${GENERATOR_REL} --check exited ${proof.status ?? '?'}: ${generatorSaid(proof)}`,
			'no cached result was read and no file was written'
		]);
	}

	const record = readCacheRecord(paths, key);
	let report;
	try {
		report = verifyCommitted(inputs);
	} catch (err) {
		return refuse(generatorRefusal('the committed fixture disagrees with the cached inputs', runGenerator, String(err.message ?? err)));
	}

	if (record) {
		// HIT gate. The key matched; these are the extra checks that stop a
		// stale/corrupt entry from being printed as a proof.
		const inputHashes = Object.fromEntries(INPUT_LABELS.map((label) => [label, sha256(inputs[label])]));
		const inputsAgree = INPUT_LABELS.every((label) => record.inputs?.[label] === inputHashes[label]);
		if (
			record.stamp !== report.computed.stamp ||
			record.stamp_version !== report.computed.stamp_version ||
			record.image.sha256 !== report.committedSha ||
			record.image.bytes !== inputs.image.length ||
			record.spec_image_pin !== report.pinSha ||
			!inputsAgree ||
			record.generator_output.length === 0 ||
			firstLine(record.generator_output) !== record.generator_line
		) {
			return refuse([
				'the cached history-fixture result does not match the committed fixture it claims to prove',
				`cache stamp ${record.stamp} vs ${report.computed.stamp}; cache image ${record.image.sha256}/${record.image.bytes} B vs ${report.committedSha}/${inputs.image.length} B`,
				`re-baseline with ${STAMP_COMMAND}; no gate writes the fixture`
			]);
		}
		return { status: 'hit', report, said: record.generator_line, key, record };
	}

	// MISS. The full generator is the authority: it re-drives all 108,000 ticks,
	// compares in memory, and writes nothing. Only its success memoizes a result.
	const proof = runGenerator(['--check']);
	if (proof.status !== 0) {
		return refuse([
			`${GENERATOR_REL} --check exited ${proof.status ?? '?'}:`,
			generatorSaid(proof)
		]);
	}
	const said = firstLine(proof.stdout);
	const produced = /^history fixture: \d+ sessions, (\d+) B, sha256 ([0-9a-f]{64})/.exec(said);
	if (!produced || Number(produced[1]) !== inputs.image.length || produced[2] !== report.committedSha) {
		return refuse([
			'the generator succeeded but did not prove the committed image:',
			said || '(no output)'
		]);
	}
	const recordToWrite = {
		cache_version: CACHE_VERSION,
		key,
		inputs: Object.fromEntries(INPUT_LABELS.map((label) => [label, sha256(inputs[label])])),
		image: { sha256: report.committedSha, bytes: inputs.image.length },
		spec_image_pin: report.pinSha,
		stamp: report.computed.stamp,
		stamp_version: report.computed.stamp_version,
		generator_output: String(proof.stdout ?? ''),
		generator_line: said
	};
	writeCacheRecord(paths, key, recordToWrite);
	return { status: 'miss', report, said, key, record: recordToWrite };
}
