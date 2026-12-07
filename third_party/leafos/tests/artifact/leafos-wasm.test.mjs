// tests/artifact/leafos-wasm.test.mjs — source ↔ published artefact.
//
// Two checks, neither about the picture:
//
//   1. byte drift — with the pinned compiler, a fresh build must equal the
//      committed dist/leafos-core.wasm byte for byte;
//   2. ABI surface — with any other wasm toolchain, bytes differ by design but
//      the exported symbol set must be identical, or a host call will fail at
//      runtime on a module that loads fine;
//   3. zero imports — the WAMR host supplies nothing, so a libm/allocator
//      import is a design change, not a build fix. Static, no compiler needed.
//
// This is a PATH-FILTERED push lane (.github/workflows/wasm-artifact.yml), not
// the dev suite and not the release job. It runs only when an input to the
// published bytes changes: src/, include/, CMakeLists.txt, the pinned
// submodule, the build script or dist/. Change a page and commit its rebuilt
// wasm in the same push → green. Change a page and forget the rebuild → red.
// It lives outside tests/*.test.mjs so a UI edit does not pay emsdk.
//
// Running it in release.yml would compare the artefact that release just
// rebuilt against a second build of the same source: tautological. Byte drift
// only has teeth against the artefact already committed on the branch.
import assert from 'node:assert/strict';
import test from 'node:test';
import { execFileSync } from 'node:child_process';
import { existsSync, mkdtempSync, readFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';

const root = fileURLToPath(new URL('../..', import.meta.url));
const committedWasm = join(root, 'dist', 'leafos-core.wasm');
const PINNED_CLANG = '/opt/homebrew/bin/wasm32-clang';
const WASM_CLANG = process.env.LEAFOS_WASM_CLANG ?? PINNED_CLANG;
const isCI = /^(1|true|yes|on)$/i.test(process.env.CI ?? '');

function freshBuild() {
	if (!existsSync(WASM_CLANG)) {
		const reason =
			`wasm compiler absent (${WASM_CLANG}) — byte drift NOT verified here; run ` +
			'`npm run wasm` where the compiler exists';
		if (isCI) {
			assert.fail(`${reason} — under CI=true this gate must fail, never skip (LEAFOS §8 F16)`);
		}
		return null; // local skip, reported by the callers below
	}
	const outDir = mkdtempSync(join(tmpdir(), 'leafos-wasm-artifact-'));
	execFileSync('node', [join(root, 'scripts', 'build-leafos-wasm.mjs'), '--out', outDir], {
		stdio: 'inherit'
	});
	return join(outDir, 'leafos-core.wasm');
}

const exportsOf = (p) =>
	WebAssembly.Module.exports(new WebAssembly.Module(readFileSync(p)))
		.map((e) => e.name)
		.sort();

test('the published module has ZERO imports (freestanding WAMR host)', () => {
	const mod = new WebAssembly.Module(readFileSync(committedWasm));
	assert.deepEqual(
		WebAssembly.Module.imports(mod),
		[],
		`the published wasm imports ${JSON.stringify(WebAssembly.Module.imports(mod))} — the WAMR host supplies nothing; a new import is a design change`
	);
});

if (!existsSync(WASM_CLANG) && !isCI) {
	const reason = `wasm compiler absent (${WASM_CLANG}) — artefact NOT verified locally`;
	test(`source matches the published artefact (skipped: ${reason})`, { skip: reason }, () => {});
} else if (WASM_CLANG === PINNED_CLANG) {
	test('committed wasm matches a fresh build (byte-drift gate)', () => {
		const fresh = freshBuild();
		assert.ok(fresh, 'a fresh module is required');
		const a = readFileSync(fresh);
		const b = readFileSync(committedWasm);
		assert.ok(
			Buffer.from(a).equals(Buffer.from(b)),
			`stale wasm artifact: fresh build is ${a.length} B but committed ${committedWasm} is ${b.length} B — with the pinned compiler the build is byte-deterministic, so any drift means the artifact was not rebuilt; run \`npm run wasm\``
		);
	});
} else {
	// A different (working) toolchain: bytes differ by design, exports may not.
	test('a fresh build exports the same ABI surface as the committed artifact', () => {
		const fresh = freshBuild();
		assert.ok(fresh, 'a fresh module is required');
		assert.deepEqual(
			exportsOf(fresh),
			exportsOf(committedWasm),
			`fresh build from ${WASM_CLANG} exports a different ABI surface than the committed artifact — a consumer would call an export that is not there`
		);
	});
}
