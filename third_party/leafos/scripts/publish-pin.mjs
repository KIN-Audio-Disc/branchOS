// publish-pin.mjs — write BOTH pins: dist/leafos-core.pin.json and the host
// pin derived from it, dist/leafos-host.pin.json.
//
// The pin is the cross-repo contract: the consumer (the website) keeps the
// artefact and this manifest, and checks the two against each other. It
// never builds this repository. Everything in the manifest is DERIVED here
// — the goldens come from the reference implementation's own runner, the
// hash from the artefact bytes, the exports from the module itself. Nothing
// is hand-written, so the manifest cannot drift from what this repo builds.
//
// Usage: node scripts/publish-pin.mjs [--tag <tag>]
//
// ONE CALL WRITES BOTH FILES. The host pin inherits the tag from the core pin,
// so a second command run after this one is the drift this repository kept
// paying for: the core pin moved, the host pin still named the previous
// release, and the next reader was a consumer checking a tag that never cut
// those bytes. The derivation is the one in scripts/gen-host-pin.mjs — imported
// and run here, not reimplemented — and if it fails this command exits non-zero
// and puts BOTH files back as it found them, so a tree can never hold a core pin
// whose host pin is missing or stale.
//
// `node scripts/gen-host-pin.mjs` still works alone (and its `--check` mode is
// what tests/leafos-host-pin.test.mjs reads), but nothing in the release needs
// it beside this command.
import { execFileSync } from 'node:child_process';
import { existsSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { createHash } from 'node:crypto';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';

import { derive as deriveHostPin, OUT_REL as HOST_PIN_REL } from './gen-host-pin.mjs';

const root = fileURLToPath(new URL('..', import.meta.url));
const wasmPath = join(root, 'dist', 'leafos-core.wasm');
// The colour runner is a target of the PINNED renderer, so CMake puts it in
// the sub-build tree (build/gfx-build/…), not at the top of build/. The
// target is `gyrfalcon-color-tests` (it was `leafos-gfx-tests-color` before
// gyrfalcon 0.2.0 renamed the engine).
const colorRunner = [
	join(root, 'build', 'gyrfalcon-color-tests'),
	join(root, 'build', 'gfx-build', 'gyrfalcon-color-tests')
].find((p) => existsSync(p));

const arg = (name) => {
	const i = process.argv.indexOf(name);
	return i === -1 ? undefined : process.argv[i + 1];
};

function sh(cmd, args, opts = {}) {
	return execFileSync(cmd, args, { encoding: 'utf8', ...opts });
}

// The reference implementation's own colour runner prints the golden frame
// hash per scene: `CSCENE <name> frame=0x… dirty_lines=… gfx_ops=… touched_pixels=…`.
// The consumer asserts the WASM module reproduces these — and this repo's
// parity test proves wasm == native byte-for-byte.
function collectGoldens() {
	if (!colorRunner) {
		console.error('publish-pin: native colour runner missing under build/');
		console.error('  Build it first: cmake -S . -B build && cmake --build build -j');
		process.exit(1);
	}
	const out = sh(colorRunner);
	const goldens = {};
	for (const line of out.split('\n')) {
		const m = line.match(/^CSCENE (\S+) frame=(0x[0-9a-f]+) /);
		if (m) goldens[m[1]] = m[2];
	}
	if (Object.keys(goldens).length === 0) {
		console.error('publish-pin: no CSCENE lines parsed from the native runner');
		process.exit(1);
	}
	return goldens;
}

if (!existsSync(wasmPath)) {
	console.error(`publish-pin: artefact missing: ${wasmPath}`);
	console.error('  Build it first: node scripts/build-leafos-wasm.mjs');
	process.exit(1);
}

// ── THE TREE MUST BE THE COMMIT THE PIN WILL NAME ─────────────────────────
// The pin states (tag, wasmSha256, wasmBytes); the commit is DERIVED from the
// tag by whoever verifies (scripts/pin-identity.mjs), so this command no longer
// stamps `git rev-parse HEAD` and no longer needs a second commit to make that
// stamp true. What it still needs is the guarantee that the bytes it hashes are
// the bytes that will be in the tagged commit — which is why a dirty tree is
// refused: the pin and the artefact are committed TOGETHER, in one commit, and
// that commit is what the tag names.
//
// THREE ENTRIES ARE TOLERATED because they are the release's own files:
// dist/leafos-core.pin.json (this command writes it), dist/leafos-core.wasm (step
// 1 of the release just rebuilt it) and dist/leafos-host.pin.json (this command
// derives it too, from the core pin it just wrote). Anything else dirty means the
// tagged tree would hold work nobody reviewed.
//
// `--source-commit` still exists for one purpose: re-deriving the manifest for
// an ALREADY TAGGED legacy release, where history is fixed and the field must
// keep pointing at the commit that introduced the bytes.
//
// scripts/release.mjs states the same three-entry rule a second time (it also
// allows an unpopulated kin-engines gitlink), and cannot import it from here
// because this module executes on import. Each copy is driven by its own test —
// tests/leafos-pin.test.mjs and tests/leafos-release.test.mjs — so a drift
// between them is a red row, not a silent difference.
const PIN_REL = 'dist/leafos-core.pin.json';

// `git status --porcelain -z`: NUL-separated, root-relative paths. A rename or
// copy entry is followed by its ORIGINAL path in the next field — the other
// half of the same change, not a second change.
function treeEntries() {
	const out = sh('git', ['status', '--porcelain', '-z', '--untracked-files=normal'], { cwd: root });
	const fields = out.split('\0');
	const entries = [];
	for (let i = 0; i < fields.length; i++) {
		const field = fields[i];
		if (!field) continue;
		const code = field.slice(0, 2);
		entries.push({ code, file: field.slice(3) });
		if (code[0] === 'R' || code[0] === 'C') i++;
	}
	return entries;
}

let treeStatus;
try {
	treeStatus = treeEntries();
} catch (e) {
	console.error('publish-pin: `git status --porcelain` failed, so the tree cannot be shown to be');
	console.error('  the commit this pin will name.');
	console.error(`  ${String(e.stderr ?? e.message).trim()}`);
	console.error('  fix: run this from a git checkout of leafos — the release tag is read from git');
	process.exit(1);
}

const TOLERATED = new Set([PIN_REL, 'dist/leafos-core.wasm', 'dist/leafos-host.pin.json']);
const offending = treeStatus.filter((entry) => !TOLERATED.has(entry.file));
if (offending.length > 0) {
	console.error('publish-pin: REFUSING to stamp a pin from a tree that is not the commit it names.');
	console.error(`  ${offending.length} path(s) differ from HEAD:`);
	for (const entry of offending) console.error(`    ${entry.code} ${entry.file}`);
	console.error('');
	console.error('  The pin is committed TOGETHER with the artefact, and the tag names that one');
	console.error('  commit, so anything else dirty would ride into a release nobody reviewed.');
	console.error(`  Tolerated: ${[...TOLERATED].join(', ')} — the release's own files.`);
	console.error('  fix: commit or discard those paths, then re-run: node scripts/publish-pin.mjs --tag vX.Y.Z');
	process.exit(1);
}

const bytes = readFileSync(wasmPath);
const exports = WebAssembly.Module.exports(new WebAssembly.Module(bytes))
	.map((e) => e.name)
	.sort();

// Pin to THIS checkout: `tag` is a fact about the tree `dist/` belongs to, not
// about whatever directory the command was typed in.
const git = (args) => {
	try {
		return sh('git', args, { cwd: root }).trim();
	} catch {
		return null;
	}
};

// The host contract: what a CONSUMER needs to drive the effect — every
// parameter with its fixed-point format, the preset ids the device answers
// to, and the LOD levels. It is copied from the effect spec
// (docs/effects/cd-effect.json), which is this repo's machine-readable
// contract, so the consumer never has to hand-copy a bit layout or a
// preset id: the pin carries them and the consumer reads them.
function collectHostContract() {
	const specPath = join(root, 'docs', 'effects', 'cd-effect.json');
	if (!existsSync(specPath)) return null;
	const spec = JSON.parse(readFileSync(specPath, 'utf8'));
	return {
		effect: spec.spec,
		version: spec.version,
		params: spec.params,
		presets: spec.presets,
		lod: spec.lod
	};
}

// The panel geometry, from the style table — the authority the C header is
// generated from. A consumer (the website's device.ts) used to retype these from
// a prose comment in radial.h and had drifted to hub=46 against the real 88, with
// nothing to catch it because the pin carried no geometry. Now it does.
const styles = JSON.parse(readFileSync(join(root, 'styles', 'leafos.styles.json'), 'utf8'));
const bands = {
	medallion: styles.metrics['medallion-r'],
	sliceIn: styles.metrics['slice-band-in'],
	sliceOut: styles.metrics['slice-band-out'],
	aperture: styles.metrics['aperture-r']
};

const manifest = {
	repo: 'two1zero3/leafos',
	tag: arg('--tag') ?? git(['describe', '--tags', '--always']),
	// OMITTED by default: the tag is an immutable name for the commit, and
	// `git rev-parse <tag>^{commit}` is the same answer computed later by
	// whoever needs it (scripts/pin-identity.mjs). Stamping it here is what
	// forced the artefact commit, the pin commit and the tag move.
	...(arg('--source-commit') ? { sourceCommit: git(['rev-parse', 'HEAD']) } : {}),
	wasmSha256: createHash('sha256').update(bytes).digest('hex'),
	wasmBytes: bytes.length,
	toolchain: 'emscripten 6.0.9 wasm32-clang',
	exports,
	goldens: collectGoldens(),
	bands,
	host: collectHostContract()
};

const outPath = join(root, 'dist', 'leafos-core.pin.json');
const hostPath = join(root, HOST_PIN_REL);

// Both files are captured BEFORE either is written so a failed host derivation
// can put the pair back exactly as it was. A tree that keeps a NEW core pin
// beside an OLD host pin is the defect this command exists to close, and it is
// indistinguishable from a good tree to everything downstream.
const previous = {
	core: existsSync(outPath) ? readFileSync(outPath) : null,
	host: existsSync(hostPath) ? readFileSync(hostPath) : null
};

function restore(pathname, bytes) {
	if (bytes === null) {
		rmSync(pathname, { force: true });
		return;
	}
	writeFileSync(pathname, bytes);
}

writeFileSync(outPath, `${JSON.stringify(manifest, null, '\t')}\n`);
console.log(`publish-pin: wrote ${outPath}`);
console.log(`  tag      ${manifest.tag}`);
console.log(`  commit   ${manifest.sourceCommit ?? `(derived from ${manifest.tag})`}`);
console.log(`  sha256   ${manifest.wasmSha256}`);
console.log(`  goldens  ${Object.keys(manifest.goldens).length} scenes`);
console.log(`  host     ${manifest.host ? `${manifest.host.presets.length} presets, ${manifest.host.params.length} params` : 'none'}`);

// ── THE HOST PIN, DERIVED FROM THE ONE JUST WRITTEN ───────────────────────
// Order matters: the derivation reads the core pin FROM DISK and inherits its
// tag, so it runs after the write above and before this command claims success.
let hostPin;
try {
	hostPin = deriveHostPin(root);
	if (hostPin.tag !== manifest.tag) {
		throw new Error(`host pin tag ${JSON.stringify(hostPin.tag)} did not inherit the core pin's ${JSON.stringify(manifest.tag)}`);
	}
	writeFileSync(hostPath, `${JSON.stringify(hostPin, null, '\t')}\n`);
} catch (error) {
	restore(outPath, previous.core);
	restore(hostPath, previous.host);
	console.error('publish-pin: the HOST pin could not be derived, so NEITHER pin was written.');
	console.error(`  ${String(error.message ?? error).trim()}`);
	console.error(`  the core pin was restored to what it was; ${HOST_PIN_REL} is unchanged`);
	console.error('  fix: node scripts/gen-host-pin.mjs --check   # names the first field that cannot be derived');
	process.exit(1);
}
console.log(`publish-pin: wrote ${hostPath}`);
console.log(`  tag      ${hostPin.tag} (inherited from the core pin)`);
console.log(`  contract ${hostPin.contractVersion} · ${hostPin.state.core.fields.length}+${hostPin.state.host.fields.length} state fields · ${hostPin.font.face}`);
