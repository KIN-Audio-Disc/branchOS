// leafos ABI-surface gate.
//
// The hole this closes: `CMakeLists.txt` keeps an
// `LEAFOS_WASM_EXPORTS` list that must mirror
// `include/leafos/leafos_wasm.h`, and wasm-ld DEAD-STRIPS any
// symbol missing from that list — the module still builds and every
// frame-parity test still passes (a new state-only setter changes no
// frame), while the symbol is simply absent. The committed artifact
// `dist/leafos-core.wasm` is what this repo PUBLISHES (the consumer pins
// it by sha256), so a stale module breaks consumers at runtime when the
// host calls the missing function.
// tests/leafos-wasm-parity.test.mjs compares rendered FRAMES and cannot
// see this class of drift — hence this gate, which parses declarations
// as plain text, compiles the committed artifact, and asserts
// consistency in both directions. Needs only node (no C toolchain:
// CI has no pinned wasm clang).
import assert from 'node:assert/strict';
import test from 'node:test';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';

const root = fileURLToPath(new URL('..', import.meta.url));
const headerPath = join(root, 'include', 'leafos', 'leafos_wasm.h');
const cmakePath = join(root, 'CMakeLists.txt');
const committedWasm = join(root, 'dist', 'leafos-core.wasm');

// A broken parser that matches nothing must NEVER read as a pass: every
// parse below must find more than this many symbols (the surface is ~30
// today — 20 leaves headroom for future removals while still catching
// "found zero because the regex broke").
const MIN_PLAUSIBLE_SYMBOLS = 20;

// Every symbol declared `LK_WASM_EXPORT` in leafos_wasm.h, sorted.
// Multiline declarations (the token setters wrap their parameter lists)
// are matched: the return-type span crosses newlines.
function headerExports(src) {
	const names = [];
	const re = /LK_WASM_EXPORT\s+[A-Za-z_][\w\s*]*?\b(lk_wasm_\w+)\s*\(/g;
	let m;
	while ((m = re.exec(src)) !== null) names.push(m[1]);
	return [...new Set(names)].sort();
}

// Every export of a compiled wasm module, sorted.
function moduleExports(wasmPath) {
	const bytes = readFileSync(wasmPath);
	const mod = new WebAssembly.Module(bytes);
	return WebAssembly.Module.exports(mod)
		.map((e) => e.name)
		.sort();
}

test('wasm ABI surface: every LK_WASM_EXPORT in leafos_wasm.h exists on the committed module (dead-strip gate)', () => {
	const declared = headerExports(readFileSync(headerPath, 'utf8'));
	assert.ok(
		declared.length > MIN_PLAUSIBLE_SYMBOLS,
		`header parse found only ${declared.length} symbols in ${headerPath} — the parser is broken, refusing a vacuous pass`
	);
	const exported = new Set(moduleExports(committedWasm));
	const missing = declared.filter((s) => !exported.has(s));
	assert.deepEqual(
		missing,
		[],
		`committed ${committedWasm} is missing ${missing.length} header-declared export(s): ${missing.join(', ')} — wasm-ld dead-strips symbols absent from the LEAFOS_WASM_EXPORTS list in ${cmakePath}; add them there and run \`npm run wasm\``
	);
});
