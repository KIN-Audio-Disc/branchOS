/* leafos-build-cli.test.mjs — the build script's command line must be honest.
 *
 * WHY THIS ROW EXISTS. `scripts/build-leafos-wasm.mjs` used to parse argv with
 * nothing but `arg(name)` = `process.argv.indexOf(name)` and take the next
 * element. Nothing was validated, so:
 *
 *   · `--help` was IGNORED and RAN A FULL BUILD. A tool that probed the
 *     interface rewrote the shipped `dist/leafos-core.wasm` — measured, 145000
 *     -> 144386 B — which is why a doc-checking row in a sibling repository
 *     reads commands and never executes them.
 *   · a typo (`--otu=/tmp`) was silently ignored, the build ran on the
 *     defaults, and the user got exit 0 and an artefact somewhere else.
 *
 * So the interface is now strict and its own text is one definition: the parser
 * reads a FLAGS table and `--help` is generated from that same table. What this
 * row proves, in a scratch directory that can never be `dist/`:
 *
 *   1. `--help` exits 0, prints the interface, and writes NOTHING — not its
 *      `--out`, not the committed artefact, and it needs no toolchain;
 *   2. an unknown flag exits 2 and names the token;
 *   3. a known flag without its value exits 2 (the shape a caller gets wrong);
 *   4. a positional argument exits 2;
 *   5. the flags the help prints are exactly the flags the parser reads from its
 *      table — a flag in one and not the other is the same drift, one level up.
 *
 * EVERY run points `LEAFOS_WASM_CLANG` and `LEAFOS_KIN_ENGINES_DIR` at paths
 * that do not exist, and passes `--out` into the scratch directory FIRST. A
 * regression that builds anyway therefore fails at the compiler check instead of
 * compiling, and cannot land in `dist/` — a red row here must never be able to
 * reproduce the incident it guards.
 */
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { existsSync, mkdtempSync, readFileSync, rmSync, statSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { after, test } from 'node:test';

const root = fileURLToPath(new URL('..', import.meta.url));
const script = join(root, 'scripts', 'build-leafos-wasm.mjs');
const source = readFileSync(script, 'utf8');
const committed = join(root, 'dist', 'leafos-core.wasm');

// No toolchain: a path that still builds is a path that ignored the argument
// under test, and it must fail at the compiler probe rather than at cmake.
const NO_TOOLCHAIN = {
	LEAFOS_WASM_CLANG: join(tmpdir(), 'leafos-build-cli-no-such-clang'),
	LEAFOS_KIN_ENGINES_DIR: join(tmpdir(), 'leafos-build-cli-no-such-kin-engines')
};

const scratchDirs = [];
after(() => {
	for (const dir of scratchDirs) rmSync(dir, { recursive: true, force: true });
});

function scratch() {
	const dir = mkdtempSync(join(tmpdir(), 'leafos-build-cli-'));
	scratchDirs.push(dir);
	return dir;
}

function run(args) {
	const result = spawnSync(process.execPath, [script, ...args], {
		encoding: 'utf8',
		env: { ...process.env, ...NO_TOOLCHAIN },
		timeout: 120000
	});
	assert.equal(result.error, undefined, `could not run the build script: ${result.error}`);
	return result;
}

// The accepted set, read from the ONE table the parser parses with. A rename of
// that table is a hard failure here on purpose: this row cannot check an
// interface it cannot find.
function parserFlags() {
	const start = source.indexOf('const FLAGS = [');
	assert.notEqual(start, -1, 'scripts/build-leafos-wasm.mjs has no FLAGS table to read the interface from');
	const end = source.indexOf('\n];', start);
	assert.notEqual(end, -1, 'the FLAGS table in scripts/build-leafos-wasm.mjs is not closed');
	const found = [...source.slice(start, end).matchAll(/flag:\s*'(--[a-z][a-z0-9-]*)'/g)].map((m) => m[1]);
	assert.ok(found.length > 0, 'the FLAGS table declares no flag');
	return found.sort();
}

function distSnapshot() {
	if (!existsSync(committed)) return null;
	const bytes = readFileSync(committed);
	return {
		bytes: bytes.length,
		mtimeMs: statSync(committed).mtimeMs,
		sha256: createHash('sha256').update(bytes).digest('hex')
	};
}

test('--help prints the interface, exits 0, and builds nothing', () => {
	const outDir = join(scratch(), 'out');
	const before = distSnapshot();
	const help = run(['--help', '--out', outDir]);

	assert.equal(help.status, 0, `--help exited ${help.status}: ${help.stderr}`);
	assert.match(help.stdout, /^usage: /m, '--help does not print a usage line');
	for (const flag of parserFlags()) {
		assert.ok(help.stdout.includes(flag), `--help omits ${flag}, which the parser accepts`);
	}

	// THE REGRESSION: a --help probe rebuilt the shipped artefact, 145000 ->
	// 144386 B. Nothing may be created and nothing may change.
	assert.equal(existsSync(outDir), false, '--help created its --out directory, so it BUILT');
	assert.deepEqual(distSnapshot(), before, '--help changed dist/leafos-core.wasm, so it BUILT');

	// -h is the same door, and the env above is why this also proves help needs
	// no compiler and no kin-engines checkout.
	const short = run(['-h']);
	assert.equal(short.status, 0, `-h exited ${short.status}: ${short.stderr}`);
	assert.equal(short.stdout, help.stdout, '-h and --help print different interfaces');
});

test('an unknown flag exits 2 and names the offending token', () => {
	const outDir = join(scratch(), 'out');
	const result = run(['--out', outDir, '--otu=/tmp/elsewhere']);

	assert.equal(result.status, 2, `an unknown flag exited ${result.status}, not 2: ${result.stderr}`);
	assert.ok(result.stderr.includes('--otu=/tmp/elsewhere'), 'stderr does not name the offending token');
	assert.match(result.stderr, /^usage: /m, 'a usage error does not print a usage line');
	assert.equal(existsSync(outDir), false, 'an unknown flag still ran a build');
});

test('a known flag without its value exits 2', () => {
	for (const flag of parserFlags()) {
		const outDir = join(scratch(), 'out');
		const result = run(['--out', outDir, flag]);

		assert.equal(result.status, 2, `${flag} with no value exited ${result.status}, not 2: ${result.stderr}`);
		assert.ok(result.stderr.includes(flag), `stderr does not name ${flag}`);
		assert.match(result.stderr, /needs a value/, `${flag} with no value does not say so: ${result.stderr}`);
		assert.equal(existsSync(outDir), false, `${flag} with no value still ran a build`);
	}
});

test('a positional argument exits 2', () => {
	const outDir = join(scratch(), 'out');
	const result = run(['--out', outDir, 'dist/']);

	assert.equal(result.status, 2, `a positional argument exited ${result.status}, not 2: ${result.stderr}`);
	assert.ok(result.stderr.includes('dist/'), 'stderr does not name the offending token');
	assert.equal(existsSync(outDir), false, 'a positional argument still ran a build');
});

test('the help names exactly the flags the parser accepts', () => {
	const help = run(['--help']);
	assert.equal(help.status, 0, `--help exited ${help.status}: ${help.stderr}`);

	const shown = [...help.stdout.matchAll(/(?<![\w-])--[a-z][a-z0-9-]*/g)].map((m) => m[0]);
	assert.ok(shown.includes('--help'), 'the help does not advertise --help');

	// Sorted set equality both ways: a flag the parser accepts and the help
	// omits, and a flag the help promises and the parser refuses, are the same
	// defect this file exists to catch.
	const documented = [...new Set(shown)].filter((f) => f !== '--help').sort();
	const accepted = parserFlags();
	assert.deepEqual(
		documented,
		accepted,
		`the help and the parser disagree: help prints [${documented.join(' ')}], the parser takes [${accepted.join(' ')}]`
	);

	// ONE acceptance path. `process.argv.indexOf` is the helper that swallowed
	// every typo; it must not come back beside the table.
	assert.doesNotMatch(source, /process\.argv\.indexOf/, 'argv is read by indexOf again, which ignores an unknown flag');
});
