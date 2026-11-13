// publish-pin.mjs — write dist/leafos-core.pin.json.
//
// The pin is the cross-repo contract: the consumer (the website) keeps the
// artefact and this manifest, and checks the two against each other. It
// never builds this repository. Everything in the manifest is DERIVED here
// — the goldens come from the reference implementation's own runner, the
// hash from the artefact bytes, the exports from the module itself. Nothing
// is hand-written, so the manifest cannot drift from what this repo builds.
//
// Usage: node scripts/publish-pin.mjs [--tag <tag>]
import { execFileSync } from 'node:child_process';
import { existsSync, readFileSync, writeFileSync } from 'node:fs';
import { createHash } from 'node:crypto';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';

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
// `sourceCommit` below is `git rev-parse HEAD`, and the pin's whole value is
// that `<sourceCommit>:dist/leafos-core.wasm` re-derives `wasmSha256` and
// `wasmBytes` on the consumer's side — tests/leafos-pin.test.mjs does that
// dereference here, and the website does it there. Stamped from a DIRTY tree,
// the pin describes bytes no commit contains, and nothing on this side notices:
// every test loads whatever is on disk, so the manifest and the artefact keep
// agreeing with each other while both disagree with history. The first evidence
// was the v0.2.0 pin (sha256 a2d50568… / 30674 B), which read as verified.
//
// ONE ENTRY IS TOLERATED: dist/leafos-core.pin.json, the file this command
// writes. The commit that follows a run is the pin and nothing else, so the
// tree is legitimately dirty with it from the moment the previous release ran;
// and the pin-only commit is exactly what a re-derivation at an existing
// sourceCommit looks like.
//
// scripts/release.mjs states this rule a second time, one file wider (it has
// just rebuilt the artefact), and cannot import it from here because this
// module executes on import. Each copy is driven by its own test —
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
	console.error('  fix: run this from a git checkout of leafos — sourceCommit is read from git');
	process.exit(1);
}

const offending = treeStatus.filter((entry) => entry.file !== PIN_REL);
if (offending.length > 0) {
	console.error('publish-pin: REFUSING to stamp a pin from a tree that is not the commit it names.');
	console.error(`  ${offending.length} path(s) differ from HEAD:`);
	for (const entry of offending) console.error(`    ${entry.code} ${entry.file}`);
	console.error('');
	console.error('  The pin records sourceCommit = `git rev-parse HEAD`, so the bytes it hashes must');
	console.error('  be the bytes THAT commit holds. Otherwise it describes a module no commit');
	console.error('  contains, and the consumer — which dereferences <sourceCommit>:dist/leafos-core.wasm');
	console.error('  and nothing else — is the first place that shows.');
	console.error(`  Only ${PIN_REL} is tolerated: this command writes it.`);
	console.error('  fix: commit or discard those paths, then re-run: node scripts/publish-pin.mjs --tag vX.Y.Z');
	process.exit(1);
}

const bytes = readFileSync(wasmPath);
const exports = WebAssembly.Module.exports(new WebAssembly.Module(bytes))
	.map((e) => e.name)
	.sort();

// Pin to THIS checkout: `sourceCommit` and `tag` are facts about the tree
// `dist/` belongs to, not about whatever directory the command was typed in.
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
	// The commit whose TREE produced the artefact. It is one commit behind
	// the manifest's own commit by construction (the manifest is written
	// after the build) — the same one-commit lag as docs/STATE.md's
	// generated block.
	sourceCommit: git(['rev-parse', 'HEAD']),
	wasmSha256: createHash('sha256').update(bytes).digest('hex'),
	wasmBytes: bytes.length,
	toolchain: 'emscripten 6.0.9 wasm32-clang',
	exports,
	goldens: collectGoldens(),
	bands,
	host: collectHostContract()
};

const outPath = join(root, 'dist', 'leafos-core.pin.json');
writeFileSync(outPath, `${JSON.stringify(manifest, null, '\t')}\n`);
console.log(`publish-pin: wrote ${outPath}`);
console.log(`  tag      ${manifest.tag}`);
console.log(`  commit   ${manifest.sourceCommit}`);
console.log(`  sha256   ${manifest.wasmSha256}`);
console.log(`  goldens  ${Object.keys(manifest.goldens).length} scenes`);
console.log(`  host     ${manifest.host ? `${manifest.host.presets.length} presets, ${manifest.host.params.length} params` : 'none'}`);
