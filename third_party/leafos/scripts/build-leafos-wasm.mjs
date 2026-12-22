// build-leafos-wasm.mjs — RETIRED / HISTORICAL (Phase 4, AS cutover).
//
// The product C wasm sources are gone: CMakeLists.txt now FATAL_ERRORs on
// LEAFOS_CORE_WASM=ON, so the build below cannot run. No npm script, workflow,
// rehearsal or gate invokes this file — the AS World is the build authority and
// dist/leafos-core.wasm is the pinned release artefact. The strict argument
// parser is kept only so historical --help/argv probes still describe the
// interface they used to check; an actual build REFUSES below, loudly.
//
// Pins the flags and emits dist/leafos-core.wasm plus a size report. The
// compiler MUST target wasm32 (the emscripten-bundled clang 24 does; Apple
// clang 17 cannot — docs/archive/evidence-2026-10-09/leafos-s3-smoke.log).
// There is NO baked-in /opt/homebrew path: the compiler comes from --clang,
// LEAFOS_WASM_CLANG, or `wasm32-clang` on PATH, and is capability-probed below.
// The toolchain file keeps raw `clang` as its default, so this script passes
// the override explicitly (see <kin-engines>/gyrfalcon/cmake/wasm32-toolchain.cmake).
//
// Usage: `node scripts/build-leafos-wasm.mjs [flags]`, and `--help` prints the
// flags. They are the FLAGS table below, which the PARSER reads and the help is
// generated FROM — one definition, so the help cannot advertise a flag the
// parser refuses or hide one it takes. `--help` exits 0 and builds NOTHING: it
// must not need a compiler or the kin-engines checkout, and it must never write
// <out>. That is a fixed defect, not a nicety — a tool probing this script with
// `--help` was IGNORED and ran a full build, rewriting the shipped
// dist/leafos-core.wasm (measured: 145000 -> 144386 B), and a typo like
// `--otu=/tmp` exited 0 with the artefact in a directory nobody asked for.
// So argv is strict: an unknown flag, a flag without its value or a positional
// argument exits 2 and names the token, before anything is compiled.
// Exit codes: 0 built (or helped), 1 build failure, 2 usage error.
//
// Emits <out>/leafos-core.wasm and prints its sha256 — the value the
// consumer pins (the website keeps the artefact and checks this hash). The
// module is stamped with a `producers` custom section naming the clang that
// actually built it: two clang builds can print the same 24.0.0git banner yet
// differ on whether they emit that section, and publish-pin must derive the
// toolchain from the bytes rather than from a constant here.
// Env: LEAFOS_WASM_CLANG names the compiler (the --clang fallback, then PATH);
//      LEAFOS_KIN_ENGINES_DIR does the same for --kin-engines (the tests use
//      the flag, a shell uses whichever is convenient).
//
// ── WHICH ENGINES THIS BUILDS AGAINST ────────────────────────────────────
// The DEFAULT is the pin: the five family submodules under third_party/, with
// third_party/kin-engines as a compatibility directory of tracked symlinks
// into them. Each is at a commit whose family gate is green (never a branch
// tip). That is the only source a PUBLISHED module may come from — the
// consumer pins the bytes, so the source has to be the pin, not a working tree.
//
// --kin-engines <path> (or LEAFOS_KIN_ENGINES_DIR) points the same build at
// any checkout instead, by passing -DLEAFOS_KIN_ENGINES_DIR=<path>, and takes
// the toolchain file from THAT tree ($KIN/gyrfalcon/cmake/wasm32-toolchain.cmake)
// so flags and compiler stay one pair. A non-default path builds an UNPINNED
// module: local integration only, for bringing a change in a family repo (e.g.
// kin-motion's nautilus/nt_wheel) into the core before it is tagged. Do NOT publish those
// bytes — the manifest in dist/leafos-core.pin.json records a tag and a sha,
// and an unpinned module matches neither.
import { execFileSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { accessSync, constants as fsConstants, existsSync, mkdirSync, readFileSync, statSync, writeFileSync, writeSync } from 'node:fs';
import { mkdtempSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const root = fileURLToPath(new URL('..', import.meta.url));
// In THIS repo the core is the root and the renderer is a PINNED set of family
// checkouts under third_party/ — the website builds nothing, it pins what this
// repo publishes.
const leafosDir = root;

// One compiler resolution rule for every lane. An absolute homebrew path here
// made local and CI builds disagree about which compiler produced the bytes.
function findCompiler(explicit) {
	if (explicit) return resolve(explicit);
	for (const dir of (process.env.PATH ?? '').split(':')) {
		if (!dir) continue;
		const candidate = join(dir, 'wasm32-clang');
		try {
			accessSync(candidate, fsConstants.X_OK);
			return candidate;
		} catch {
			// Not on PATH in this directory; try the next one.
		}
	}
	console.error('build-leafos-wasm: no compiler: pass --clang <path> or set LEAFOS_WASM_CLANG');
	console.error('  `wasm32-clang` was not found on PATH; a compiler that cannot target wasm32 is refused below.');
	process.exit(1);
}

// ── THE INTERFACE, IN ONE PLACE ───────────────────────────────────────────
// Every flag takes a value, because a flag that takes none is the shape that
// was silently ignored: `--otu=/tmp` looked accepted and the build ran with
// defaults. `flag` is what the parser matches and what the help prints.
const FLAGS = [
	{ flag: '--clang', value: '<path>', doc: 'the wasm32-capable clang to build with' },
	{ flag: '--out', value: '<dir>', doc: 'where leafos-core.wasm lands (default: dist/)' },
	{ flag: '--kin-engines', value: '<path>', doc: 'build against this checkout instead of the pin' }
];

const CMD = 'node scripts/build-leafos-wasm.mjs';
const USAGE_LINE = `usage: ${CMD} [flags]`;

function usageError(message, hint) {
	console.error(`build-leafos-wasm: ${message}`);
	if (hint) console.error(`  ${hint}`);
	console.error(`${USAGE_LINE} — \`${CMD} --help\` prints the interface`);
	process.exit(2);
}

// Strict argv, and no second acceptance path: a token is either `--help`/`-h`,
// a flag from FLAGS with a value (`--out <dir>` or `--out=<dir>`), or an error.
function parseArgs(argv) {
	const given = new Map();
	let help = false;
	for (let i = 0; i < argv.length; i += 1) {
		const token = argv[i];
		if (token === '--help' || token === '-h') {
			help = true;
			continue;
		}
		if (!token.startsWith('-')) {
			usageError(`unexpected argument: ${token}`, 'every argument is a flag, and a value belongs to the flag before it');
		}
		const eq = token.indexOf('=');
		const name = eq === -1 ? token : token.slice(0, eq);
		const spec = FLAGS.find((f) => f.flag === name);
		if (spec === undefined) {
			usageError(`unknown flag: ${token}`, `the flags are ${FLAGS.map((f) => f.flag).join(', ')}, plus --help`);
		}
		const value = eq !== -1 ? token.slice(eq + 1) : argv[i + 1];
		if (value === undefined || value === '' || (eq === -1 && value.startsWith('-'))) {
			usageError(`${spec.flag} needs a value: ${spec.value}`, `write \`${spec.flag} ${spec.value}\` or \`${spec.flag}=${spec.value}\``);
		}
		if (eq === -1) i += 1;
		given.set(spec.flag, value);
	}
	return { given, help };
}

// The help is GENERATED from FLAGS: a hand-written copy is the drift this
// script is being fixed for, one level up.
function helpText() {
	const row = (left, doc) => `  ${left}`.padEnd(28) + doc;
	return [
		'build-leafos-wasm — RETIRED: the C core build lane is gone; this is its historical interface.',
		'No build runs. The AS World is the build authority; dist/leafos-core.wasm is the pinned artefact.',
		'',
		USAGE_LINE,
		'',
		'flags:',
		...FLAGS.map((f) => row(`${f.flag} ${f.value}`, f.doc)),
		row('--help, -h', 'print this help and exit; builds nothing, writes nothing, needs no toolchain'),
		'',
		'A value follows its flag: `--out <dir>` or `--out=<dir>`. With no flags, the build',
		'runs on the defaults above. A non-default --kin-engines builds an UNPINNED module:',
		'local integration only, not for publishing.',
		'',
		'env:',
		'  LEAFOS_WASM_CLANG        the compiler path --clang falls back to (else wasm32-clang on PATH)',
		'  LEAFOS_KIN_ENGINES_DIR   the checkout --kin-engines falls back to',
		'',
		'exit: 0 built (or helped), 1 build failure, 2 usage error'
	].join('\n');
}

const { given, help } = parseArgs(process.argv.slice(2));
// Help BEFORE anything reads the filesystem: this path must not need a compiler
// or the kin-engines checkout, and must not create <out>. writeSync keeps the
// exit from truncating the block on a pipe.
if (help) {
	writeSync(1, `${helpText()}\n`);
	process.exit(0);
}

// A retired lane must fail LOUDLY, not quietly rebuild something nobody ships.
console.error('build-leafos-wasm: RETIRED — the C core was retired in the AS cutover.');
console.error('  CMakeLists.txt refuses LEAFOS_CORE_WASM=ON, and no release, rehearsal, npm script or gate calls this file.');
console.error('  The AS World is the build authority; dist/leafos-core.wasm is the pinned published artefact.');
process.exit(1);

const pinnedKinEngines = join(root, 'third_party', 'kin-engines');
const kinArg = given.get('--kin-engines') ?? process.env.LEAFOS_KIN_ENGINES_DIR;
const kinEnginesDir = kinArg ? resolve(kinArg) : pinnedKinEngines;
const unpinned = kinEnginesDir !== resolve(pinnedKinEngines);
const toolchain = join(kinEnginesDir, 'gyrfalcon', 'cmake', 'wasm32-toolchain.cmake');

const clang = findCompiler(given.get('--clang') ?? process.env.LEAFOS_WASM_CLANG);
const outDir = resolve(given.get('--out') ?? join(root, 'dist'));

function sh(cmd, args, opts = {}) {
	execFileSync(cmd, args, { stdio: 'inherit', ...opts });
}

function captured(cmd, args) {
	return execFileSync(cmd, args, { encoding: 'utf8' });
}

// 1. Pin the compiler: it must exist and PROVE it can target wasm32.
//
// A `Target: wasm32` version-string check was a bad proxy: it only matches a
// compiler whose DEFAULT target is wasm32 (the emscripten-bundled clang). A
// multi-target clang — Ubuntu's, for instance — reports its host default
// (`Target: x86_64-pc-linux-gnu`) and still compiles wasm32 correctly via
// `--target=wasm32`. So probe the capability rather than reading it off the
// banner: compile one trivial translation unit for wasm32 and check the exit
// status. Apple clang 17 fails this probe with `unable to create target`,
// which is the rejection this check exists for (see
// docs/archive/evidence-2026-10-09/leafos-s3-smoke.log).
if (!existsSync(clang)) {
	console.error(`build-leafos-wasm: compiler not found: ${clang}`);
	console.error(`  A clang with the wasm32 target is required: emscripten's`);
	console.error(`  wasm32-clang locally, or any multi-target clang + lld (wasm-ld).`);
	console.error(`  Apple clang cannot target wasm32 (see docs/archive/evidence-2026-10-09/leafos-s3-smoke.log).`);
	process.exit(1);
}
let version = '';
try {
	version = captured(clang, ['--version']);
} catch {
	console.error(`build-leafos-wasm: cannot run compiler: ${clang}`);
	process.exit(1);
}
const probeDir = mkdtempSync(join(tmpdir(), 'leafos-wasm-probe-'));
const probeSrc = join(probeDir, 'probe.c');
writeFileSync(probeSrc, 'int lk_probe(void) { return 1; }\n');
try {
	captured(clang, [
		'--target=wasm32',
		'-nostdlib',
		'-ffreestanding',
		'-c',
		probeSrc,
		'-o',
		join(probeDir, 'probe.o')
	]);
} catch {
	console.error(`build-leafos-wasm: refusing compiler that cannot target wasm32: ${clang}`);
	console.error(version.split('\n').slice(0, 3).join('\n') || '(no version banner)');
	process.exit(1);
}
console.log(`build-leafos-wasm: compiler ${clang} (${version.split('\n')[0].trim()})`);
// Say out loud which kin-engines the bytes will come from: an unpinned module
// must never be mistaken for the published one.
if (unpinned) {
	console.log(`build-leafos-wasm: kin-engines ${kinEnginesDir} (UNPINNED — local integration only, not for publishing)`);
} else {
	console.log(`build-leafos-wasm: kin-engines ${kinEnginesDir} (the pin)`);
}
if (!existsSync(toolchain)) {
	console.error(`build-leafos-wasm: toolchain missing: ${toolchain}`);
	console.error('  That path comes from the SAME tree as the sources; point --kin-engines at a checkout that has gyrfalcon/cmake/wasm32-toolchain.cmake.');
	process.exit(1);
}

// 2. Configure the leafos root under the committed toolchain (flags stay
// in the toolchain file: -nostdlib -ffreestanding -fno-builtin
// -fvisibility=hidden -mbulk-memory, STATIC_LIBRARY try-compile).
const buildDir = mkdtempSync(join(tmpdir(), 'leafos-wasm-'));
console.log(`build-leafos-wasm: build dir ${buildDir}`);
sh('cmake', [
	'-S',
	leafosDir,
	'-B',
	buildDir,
	`-DCMAKE_TOOLCHAIN_FILE=${toolchain}`,
	'-DLEAFOS_CORE_WASM=ON',
	'-DGYRFALCON_WASM=ON',
	`-DLEAFOS_KIN_ENGINES_DIR=${kinEnginesDir}`,
	`-DCMAKE_C_COMPILER=${clang}`,
	`-DLEAFOS_WASM_OUT=${outDir}`,
	'-DCMAKE_BUILD_TYPE=Release'
]);

// 3. Build the module target (the driver invokes wasm-ld --no-entry with
// the minimal export list from LEAFOS_WASM_EXPORTS in this repo's
// CMakeLists.txt — wasm-ld dead-strips anything missing from it).
sh('cmake', ['--build', buildDir, '--target', 'leafos-core-wasm', '-j']);

// 3a. Provenance from the compiler that actually ran, not a typed constant.
// Replace any producers section the compiler emitted with one carrying the
// version captured from THIS invocation, so local and CI builds both carry
// exactly one and publish-pin can always derive the toolchain from the bytes.
const uleb = (value) => {
	const out = [];
	let n = value;
	do {
		let b = n & 0x7f;
		n >>>= 7;
		if (n) b |= 0x80;
		out.push(b);
	} while (n);
	return Buffer.from(out);
};
const lebAt = (data, cur) => {
	let value = 0, shift = 0;
	for (;;) {
		if (cur.i >= data.length) throw new Error('truncated LEB128');
		const b = data[cur.i++];
		value += (b & 0x7f) * 2 ** shift;
		if ((b & 0x80) === 0) return value;
		shift += 7;
		if (shift > 35) throw new Error('LEB128 too long');
	}
};
const strAt = (data, cur) => {
	const n = lebAt(data, cur);
	if (n > data.length - cur.i) throw new Error('truncated string');
	const s = data.subarray(cur.i, cur.i + n).toString('utf8');
	cur.i += n;
	return s;
};
const stripProducers = (data) => {
	if (data.subarray(0, 4).toString('hex') !== '0061736d')
		throw new Error('not a wasm module');
	const parts = [data.subarray(0, 8)];
	const cur = { i: 8 };
	while (cur.i < data.length) {
		const start = cur.i;
		const id = data[cur.i++];
		const size = lebAt(data, cur);
		const end = cur.i + size;
		if (end > data.length) throw new Error('truncated section');
		let producer = false;
		if (id === 0) {
			const inner = { i: cur.i };
			try { producer = strAt(data, inner) === 'producers'; } catch { /* not this custom section */ }
		}
		if (!producer) parts.push(data.subarray(start, end));
		cur.i = end;
	}
	return Buffer.concat(parts);
};
const stampProducers = (path, banner) => {
	const version = /clang version\s+([0-9A-Za-z.+-]+)/.exec(banner.split('\n')[0])?.[1];
	if (!version) {
		console.error('build-leafos-wasm: cannot read the clang version from the compiler banner');
		console.error('  No version is invented here: publish-pin derives provenance from the artefact.');
		process.exit(1);
	}
	const name = Buffer.from('producers');
	const field = Buffer.from('processed-by');
	const tool = Buffer.from('clang');
	const value = Buffer.from(version);
	const payload = Buffer.concat([
		uleb(name.length), name, uleb(1),
		uleb(field.length), field, uleb(1),
		uleb(tool.length), tool, uleb(value.length), value
	]);
	const section = Buffer.concat([Buffer.from([0]), uleb(payload.length), payload]);
	const stamped = Buffer.concat([stripProducers(readFileSync(path)), section]);
	writeFileSync(path, stamped);
	console.log(`build-leafos-wasm: provenance stamped from this compiler: wasm32-clang ${version}`);
};

// 4. Size report.
mkdirSync(outDir, { recursive: true });
const wasmPath = join(outDir, 'leafos-core.wasm');
if (!existsSync(wasmPath)) {
	console.error(`build-leafos-wasm: module missing after build: ${wasmPath}`);
	process.exit(1);
}
stampProducers(wasmPath, version);
const bytes = statSync(wasmPath).size;
const sha256 = createHash('sha256').update(readFileSync(wasmPath)).digest('hex');
const kib = (bytes / 1024).toFixed(1);
const pages = Math.ceil(bytes / 65536);
const FRAME = 57600;
// THE DECLARED BUDGET IS THREE 64 KiB PAGES, and it was two until the text
// wire landed. History, so the next reader does not re-litigate it: one page
// held the whole v0.x line until the mounted catalog (70,004 B, 106.8%), and
// two pages held everything after it — the KDP resource store, the six
// whole-frame `draw()` ports and the legacy deletion — down to 130,236 B
// (99.4%). The text seam (one TEXT op per upright run, plus the engine's
// text_angle table) took the fresh build to 131,760 B: 688 B OVER two pages,
// and that was measured, not feared. Three pages is the next wasm memory
// boundary and 196,608 B is still under 20% of the 1.1 MiB app partition, so
// the owner raised it deliberately (2026-11-16) instead of letting a size
// target fail a release after all the work was green.
//
// THE REAL WAY BACK DOWN is already measured and queued
// (leafos.module-size-survey): 8,189 B of the data section is ONE string-literal
// segment — the op names plus every refusal's multi-sentence prose, compiled
// into the shipped artefact. Trimming each reason to its name plus one clause,
// with the essays in docs, is the size win. Do not raise this number again
// without a measurement and a reason at the constant, in this style.
const PAGE = 65536;
const PAGE_BUDGET = 3 * PAGE;
console.log('build-leafos-wasm: size report');
console.log(`  module   ${wasmPath}`);
console.log(`  bytes    ${bytes} (${kib} KiB, ${pages} wasm page(s))`);
console.log(`  frame    ${FRAME} B RGB222 — module is ${(bytes / FRAME).toFixed(2)}x one frame`);
console.log(`  sha256   ${sha256}`);
console.log(
	`  budget   ${bytes <= PAGE_BUDGET ? 'FITS' : 'OVER'} the declared ${PAGE_BUDGET} B (3 x 64 KiB pages): ${bytes} / ${PAGE_BUDGET} bytes, ${(bytes / PAGE_BUDGET * 100).toFixed(1)}% — and ${(bytes / PAGE * 100).toFixed(1)}% of ONE page`
);
console.log('build-leafos-wasm: OK');
