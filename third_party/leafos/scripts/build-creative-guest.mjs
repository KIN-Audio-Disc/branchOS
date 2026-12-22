// build-creative-guest.mjs — build the v4 creative GUEST module,
// dist/leafos-creative.wasm, with the repository's one asc definition.
//
// ── TWO ARTEFACTS SHIP FROM THIS REPOSITORY, AND THIS FILE BUILDS THE SECOND ─
// The CORE is not built here: it is the pinned published artefact
// dist/leafos-core.wasm, built by the AS World (the retired C rebuild lane was
// scripts/build-leafos-wasm.mjs). Consumers drop it into a WAMR host that
// supplies nothing. This builds the GUEST: the AssemblyScript creative template
// (src/entry.ts) a device instantiates ALONGSIDE that core and drives through
// the adopted doors. They are different artefact classes with different rules,
// and the only thing they share is the release that carries them
// (scripts/release.mjs) and the derivation that describes them
// (scripts/publish-pin.mjs). The core must stay import-free; the guest must
// import EXACTLY the door table (tools/sketch-api.json) and nothing else.
//
// ── THE ONE COMPILER DEFINITION ───────────────────────────────────────────
// asc is not invoked here with a hand-typed argv. The compiler path and the base
// flags come from `ASC` / `ASC_BASE_ARGS` in tools/sketch-host.mjs — the same
// pair every host gate that compiles `src/entry.ts` uses — so the guest a test
// proves and the guest that ships cannot be two different compilations. This
// script appends exactly one thing to that definition: the fixed memory below.
//
// ── WHY THE LINEAR MEMORY IS FIXED, AND WHY THAT IS THE POINT ─────────────
// `--initialMemory N --maximumMemory N` emits a memory section whose min EQUALS
// its max. That makes `memory.grow` illegal in the module: the guest's linear
// memory is allocated once, at instantiation, and no instruction can move it.
//
// That is a CONTRACT, not a size tune. Every crossing in this seam is a POINTER
// INTO THE GUEST'S memory: the host copies the core's state record to
// state_ptr() and the whole closed-segment frame stream to ops_ptr() (both
// host→guest writes at addresses the guest handed out), and the guest's door
// calls hand the host (ptr, len) for its own buffers. WAMR is free to RELOCATE a
// module's linear memory when it grows — a growing guest would silently
// invalidate every pointer a host had retained from the previous crossing, and
// the failure would be a scribbled frame, not a trap. A module that cannot grow
// cannot be moved, so an offset stays valid for the module's whole lifetime.
//
// THE PAGE COUNT IS MEASURED, NOT CHOSEN. The default (growable) build starts at
// one 64 KiB page and GROWS TO EXACTLY TWO at instantiation (measured: 131,072 B
// after `lk_wasm_init`-equivalent module init) and never grows again — 41
// presentations plus all six pages of tests/leafos-as-pages.test.mjs and
// tests/leafos-as-world.test.mjs leave it at 131,072 B. Two pages is therefore
// the size the guest actually takes, and fixing it there costs nothing: the
// static buffers (src/entry.ts: 64 KiB input, 8 KiB frame, 256 B state) plus the
// 32 KiB stack already need it. One page does not instantiate (asc's stack
// guard traps), three pages is 64 KiB of RAM nobody uses. A change that needs
// more must state the new number here with its own measurement, exactly like
// the core's published page budget, which the AS World owns.
//
// ── WHAT IT REFUSES ───────────────────────────────────────────────────────
// A dirty tree WRITING THE RELEASE ARTEFACT (dist/), because those bytes are
// committed together with the pin that hashes them and the tag names that commit
// — the same rule scripts/publish-pin.mjs and scripts/release.mjs state, with the
// same five tolerated paths (the release's own derived files). It also refuses a
// module whose emitted memory section is not min == max == GUEST_MEMORY_PAGES: a
// flag accepted but not applied is exactly the class of defect this repository
// keeps paying for, so the produced BYTES are read back and judged, not trusted.
//
// `--out <dir>` elsewhere is a SCRATCH build and is allowed from a working tree,
// for the two things that legitimately need it — the release's own determinism
// row (two builds, compared) and tests/leafos-release.test.mjs, which must be
// runnable before the artefact is committed. It prints that it is scratch: a
// build nobody pins cannot be mistaken for the release: this script prints
// SCRATCH for it, so an unpinned module is never mistaken for release bytes.
//
// Usage: node scripts/build-creative-guest.mjs [--out <dir>]
//        node scripts/build-creative-guest.mjs --help
// Exit: 0 built (or helped) · 1 refused or build failure · 2 usage error.
import { execFileSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { existsSync, mkdirSync, readFileSync, renameSync, rmSync, writeFileSync, writeSync } from 'node:fs';
import { join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const root = fileURLToPath(new URL('..', import.meta.url));

const GUEST_NAME = 'leafos-creative.wasm';
const GUEST_WASM_REL = `dist/${GUEST_NAME}`;
const SOURCE_REL = 'src/entry.ts';

/* THE FIXED MEMORY SIZE — see the header. Two 64 KiB pages, because the
 * growable build grows from one to exactly two at init and never past it. */
export const GUEST_MEMORY_PAGES = 2;

const PAGE_BYTES = 65536;

/* The release's own files, tolerated by the tree rule below (and by
 * scripts/publish-pin.mjs and scripts/release.mjs, which state the same set).
 * They are DERIVED: every one of them is rewritten by the release that commits
 * them, so any other dirty path is work nobody reviewed riding into a tag. Each
 * copy of the set is driven by its own test, which is why a drift is a red row
 * rather than a silent difference. */
const TOLERATED = new Set([
	'dist/leafos-core.wasm',
	'dist/leafos-core.pin.json',
	'dist/leafos-host.pin.json',
	GUEST_WASM_REL,
	'dist/leafos-creative.pin.json'
]);

const CMD = 'node scripts/build-creative-guest.mjs';
const USAGE_LINE = `usage: ${CMD} [--out <dir>]`;

function usageError(message, hint) {
	console.error(`build-creative-guest: ${message}`);
	if (hint) console.error(`  ${hint}`);
	console.error(`${USAGE_LINE} — \`${CMD} --help\` prints the interface`);
	process.exit(2);
}

// Strict argv, no second acceptance path: `--help`/`-h`, a flag with a value
// (`--out <dir>` or `--out=<dir>`), or exit 2 naming the token.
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
		if (name !== '--out') {
			usageError(`unknown flag: ${token}`, 'the flags are --out <dir>, plus --help');
		}
		const value = eq !== -1 ? token.slice(eq + 1) : argv[i + 1];
		if (value === undefined || value === '' || (eq === -1 && value.startsWith('-'))) {
			usageError('--out needs a value: <dir>', 'write `--out <dir>` or `--out=<dir>`');
		}
		if (eq === -1) i += 1;
		given.set(name, value);
	}
	return { given, help };
}

function helpText() {
	return [
		'build-creative-guest — build the v4 creative guest (dist/leafos-creative.wasm).',
		'',
		USAGE_LINE,
		'',
		'flags:',
		'  --out <dir>     where leafos-creative.wasm lands (default: dist/)',
		'  --help, -h      print this help and exit; builds nothing, needs no asc,',
		'                  no submodule and no clean tree',
		'',
		'The compiler and its base flags are tools/sketch-host.mjs ASC/ASC_BASE_ARGS',
		'— the same definition every host gate compiles src/entry.ts with. This',
		`script appends --initialMemory ${GUEST_MEMORY_PAGES} --maximumMemory ${GUEST_MEMORY_PAGES}: the`,
		'guest\'s linear memory is FIXED, so memory.grow is illegal and no host-held',
		'offset into guest memory can be invalidated by a relocation.',
		'',
		'A dirty tree is refused: the bytes are committed with the pin that hashes',
		'them, in the one commit the release tag names.',
		'',
		'exit: 0 built (or helped), 1 refused or build failure, 2 usage error'
	].join('\n');
}

const { given, help } = parseArgs(process.argv.slice(2));
// Help BEFORE the asc definition is loaded: tools/sketch-host.mjs reads the
// pinned submodule and tools/sketch-api.json on import, and `--help` must work
// on a tree that has neither.
if (help) {
	writeSync(1, `${helpText()}\n`);
	process.exit(0);
}

/* The one toolchain definition, imported rather than retyped. A second copy of
 * this argv is how a shipped guest and a proven guest become two modules. The
 * memory-section reader is imported for the same reason: scripts/gen-guest-pin.mjs
 * uses it to state the limits in the pin, and this script uses it to refuse the
 * module those limits describe. One reader, one meaning. */
const { ASC, ASC_BASE_ARGS } = await import('../tools/sketch-host.mjs');
const { memoryLimits } = await import('./gen-guest-pin.mjs');

const outDir = resolve(given.get('--out') ?? join(root, 'dist'));
const sourcePath = join(root, SOURCE_REL);
const outPath = join(outDir, GUEST_NAME);

// ── THE TREE RULE ─────────────────────────────────────────────────────────
// `git status --porcelain -z`: NUL-separated, root-relative paths. A rename or
// copy entry is followed by its ORIGINAL path in the next field — the other half
// of the same change, not a second change.
function treeEntries() {
	const out = execFileSync('git', ['status', '--porcelain', '-z', '--untracked-files=normal'], {
		cwd: root,
		encoding: 'utf8',
		stdio: ['ignore', 'pipe', 'pipe'],
		maxBuffer: 64 * 1024 * 1024
	});
	const fields = out.split('\0');
	const entries = [];
	for (let i = 0; i < fields.length; i += 1) {
		const field = fields[i];
		if (!field) continue;
		const code = field.slice(0, 2);
		entries.push({ code, file: field.slice(3) });
		if (code[0] === 'R' || code[0] === 'C') i += 1;
	}
	return entries;
}

// dist/ IS the release artefact: those bytes are committed and pinned. Anything
// else is a scratch build with nothing pinned to it.
const releaseBuild = outDir === resolve(join(root, 'dist'));

let entries;
try {
	entries = treeEntries();
} catch (e) {
	console.error('build-creative-guest: `git status --porcelain` failed, so the tree cannot be');
	console.error('  shown to be the commit these bytes will be committed with.');
	console.error(`  ${String(e.stderr ?? e.message).trim()}`);
	console.error('  fix: run this from a git checkout of leafos — the release pin names a tag');
	process.exit(1);
}
// An UNPOPULATED submodule is not a change (git reports the kin-graphics
// gitlink as deleted in a fresh clone and in CI before `git submodule update`),
// which is the same carve-out scripts/release.mjs makes for the same reason.
const GITLINK_REL = 'third_party/kin-graphics';
const offending = entries.filter(
	(entry) => !TOLERATED.has(entry.file) && !(entry.file === GITLINK_REL && entry.code === ' D')
);
if (offending.length > 0 && releaseBuild) {
	console.error('build-creative-guest: REFUSING to build an artefact from a tree that is not the');
	console.error('  commit its pin will name.');
	console.error(`  ${offending.length} path(s) differ from HEAD:`);
	for (const entry of offending) console.error(`    ${entry.code} ${entry.file}`);
	console.error('');
	console.error('  The guest, its pin and the core pair are ONE commit, and the tag names that');
	console.error('  commit, so anything else dirty would ride into a release nobody reviewed.');
	console.error(`  Tolerated: ${[...TOLERATED].join(', ')} — the release's own files.`);
	console.error('  fix: commit or discard those paths, then re-run this command unchanged');
	process.exit(1);
}
if (!releaseBuild) {
	console.log(`build-creative-guest: SCRATCH build to ${outDir}`);
	console.log('  nothing is pinned to these bytes: the release artefact is dist/, which the tree');
	console.log('  rule above guards. A scratch build is for determinism rows and for the tests that');
	console.log('  must run before the artefact ships.');
}

if (!existsSync(sourcePath)) {
	console.error(`build-creative-guest: source missing: ${sourcePath}`);
	console.error('  src/entry.ts is the guest\'s only entry point (docs/GRAPHICS_API.md §0)');
	process.exit(1);
}
if (!existsSync(ASC)) {
	console.error(`build-creative-guest: asc not found: ${ASC}`);
	console.error('  assemblyscript is this repo\'s only npm dependency: run `npm ci`');
	process.exit(1);
}

let compilerVersion = '';
try {
	compilerVersion = execFileSync(ASC, ['--version'], { encoding: 'utf8' }).trim();
} catch {
	console.error(`build-creative-guest: cannot run asc: ${ASC}`);
	process.exit(1);
}
console.log(`build-creative-guest: compiler ${ASC} (${compilerVersion})`);
console.log(`build-creative-guest: source ${SOURCE_REL}`);
console.log(`build-creative-guest: flags ${[...ASC_BASE_ARGS, '--initialMemory', String(GUEST_MEMORY_PAGES), '--maximumMemory', String(GUEST_MEMORY_PAGES)].join(' ')}`);

// The module is compiled beside its destination and RENAMED into place, so a
// failed compile can never leave a truncated artefact where a pin would hash it.
mkdirSync(outDir, { recursive: true });
const scratch = `${outPath}.tmp-${process.pid}`;
rmSync(scratch, { force: true });
try {
	execFileSync(ASC, [
		SOURCE_REL,
		'--outFile',
		scratch,
		...ASC_BASE_ARGS,
		'--initialMemory',
		String(GUEST_MEMORY_PAGES),
		'--maximumMemory',
		String(GUEST_MEMORY_PAGES)
	], { cwd: root, stdio: 'inherit' });
} catch (e) {
	rmSync(scratch, { force: true });
	console.error(`build-creative-guest: asc exited ${e.status ?? '?'} — the guest was NOT built`);
	console.error(`  the artefact on disk is untouched: ${outPath}`);
	process.exit(1);
}
if (!existsSync(scratch)) {
	console.error(`build-creative-guest: asc exited 0 but wrote no module at ${scratch}`);
	process.exit(1);
}
const bytes = readFileSync(scratch);

// ── THE BYTES ARE READ BACK AND JUDGED ────────────────────────────────────
// A flag that was accepted and not applied is the defect class this repository
// keeps paying for, so the memory section of the PRODUCED module is parsed (by
// scripts/gen-guest-pin.mjs's reader, the one that also states the limits in the
// pin) and must say min == max == the pages this script asked for.
const limits = memoryLimits(bytes);
if (limits === null || limits.length !== 1) {
	rmSync(scratch, { force: true });
	console.error('build-creative-guest: the produced module has no readable memory section,');
	console.error('  so the fixed-memory contract cannot be shown to hold. Refusing to write it.');
	process.exit(1);
}
const [memory] = limits;
if (memory.max === null || memory.min !== memory.max) {
	rmSync(scratch, { force: true });
	console.error('build-creative-guest: REFUSING a growable guest.');
	console.error(`  memory section: min ${memory.min} page(s), max ${memory.max ?? '(unbounded)'}`);
	console.error('  A module that can grow can be RELOCATED, and a host holding an offset into');
	console.error('  guest memory from the previous crossing would write to the old address.');
	console.error(`  fix: pass --initialMemory ${GUEST_MEMORY_PAGES} --maximumMemory ${GUEST_MEMORY_PAGES} (this script does)`);
	process.exit(1);
}
if (memory.min !== GUEST_MEMORY_PAGES) {
	rmSync(scratch, { force: true });
	console.error(`build-creative-guest: the module declares ${memory.min} page(s), not the measured ${GUEST_MEMORY_PAGES}`);
	console.error('  a size change needs its own measurement beside GUEST_MEMORY_PAGES, not a silent move');
	process.exit(1);
}

renameSync(scratch, outPath);

const sha256 = createHash('sha256').update(bytes).digest('hex');
const module = new WebAssembly.Module(bytes);
const imports = WebAssembly.Module.imports(module);
const exports = WebAssembly.Module.exports(module);

console.log('build-creative-guest: size report');
console.log(`  module   ${outPath}`);
console.log(`  bytes    ${bytes.length} (${(bytes.length / 1024).toFixed(1)} KiB, ${Math.ceil(bytes.length / PAGE_BYTES)} wasm page(s) of CODE+DATA)`);
console.log(`  sha256   ${sha256}`);
console.log(`  memory   ${memory.min}/${memory.max} page(s) = ${memory.min * PAGE_BYTES} B, FIXED: min == max, memory.grow is illegal`);
console.log(`  imports  ${imports.length} (${imports.filter((i) => i.module === 'leafos').length} door-table doors + ` +
            `${imports.filter((i) => i.module === 'albatross').length} Albatross doors)`);
console.log(`  exports  ${exports.length}`);
console.log(`build-creative-guest: OK — ${outPath} is ${bytes.length} B / sha256 ${sha256}`);
