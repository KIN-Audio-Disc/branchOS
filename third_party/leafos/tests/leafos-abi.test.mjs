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
// The release-only wasm gate compares rendered FRAMES and cannot see this
// class of drift — hence this gate, which parses declarations and the CMake
// link list as plain text and asserts consistency in both directions. Needs
// only node (no C toolchain: CI has no pinned wasm clang).
//
// WHY THE COMMITTED ARTEFACT MAY LACK A NEW DOOR. `dist/leafos-core.wasm` is
// the last RELEASE's bytes: between a source change and the release that
// publishes it, a declared door cannot be in that artefact (AGENTS.md §7).
// Rebuilding dist here would fabricate a manifest the pin does not describe.
// So this row reads the artefact for the surface it DOES publish, and reads
// CMake for every PENDING door: a header export absent from both is exactly a
// wasm-ld dead-strip defect, and an export the artefact has but the header no
// longer declares is the other direction. The path-filtered release lane
// (tests/artifact/leafos-wasm.test.mjs) still compares fresh bytes to the
// committed artefact on the push that rebuilds it — this row is not a skip.
import assert from 'node:assert/strict';
import test from 'node:test';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { root } from './harness.mjs';

const headerPath = join(root, 'include', 'leafos', 'leafos_wasm.h');
const cmakePath = join(root, 'CMakeLists.txt');
const committedWasm = join(root, 'dist', 'leafos-core.wasm');

// A broken parser that matches nothing must NEVER read as a pass: every
// parse below must find more than this many symbols (the surface is ~30
// today — 20 leaves headroom for future removals while still catching
// "found zero because the regex broke").
const MIN_PLAUSIBLE_SYMBOLS = 20;

/* A host-callable additive C door is NOT a guest door: naming it in
 * tools/sketch-api.json would bump the handshake for no guest import. This is
 * the one named exception to the pending-export rule below, and the second
 * test asserts its declaration, definition, link entry and unchanged ABI. */
const HOST_ONLY_ADDITIVE_EXPORTS = ['lk_wasm_alb_ms_to_s'];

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

// The explicit wasm-ld link list, with comments removed so prose cannot
// satisfy a check about a linked symbol.
function linkedExports(src) {
	const start = src.indexOf('set(LEAFOS_WASM_EXPORTS');
	const end = src.indexOf('set(LEAFOS_WASM_EXPORT_FLAGS');
	assert.ok(start >= 0 && end > start, `${cmakePath} has no LEAFOS_WASM_EXPORTS block`);
	const block = src.slice(start, end).replace(/#[^\n]*/g, ' ');
	const names = [...new Set(block.match(/\blk_wasm_[a-z0-9_]+\b/g) ?? [])].sort();
	assert.ok(names.length > MIN_PLAUSIBLE_SYMBOLS,
		`CMake link list parsed only ${names.length} symbols — the parser is broken`);
	return new Set(names);
}

test('wasm ABI surface: every LK_WASM_EXPORT is linked, published or pending (dead-strip gate)', () => {
	const declared = headerExports(readFileSync(headerPath, 'utf8'));
	assert.ok(
		declared.length > MIN_PLAUSIBLE_SYMBOLS,
		`header parse found only ${declared.length} symbols in ${headerPath} — the parser is broken, refusing a vacuous pass`
	);
	const exported = new Set(moduleExports(committedWasm));
	const linked = linkedExports(readFileSync(cmakePath, 'utf8'));
	const unlinked = declared.filter((s) => !linked.has(s));
	assert.deepEqual(unlinked, [],
		`${unlinked.length} header export(s) are absent from LEAFOS_WASM_EXPORTS in ${cmakePath}: ${unlinked.join(', ')} — wasm-ld would dead-strip them`);
	const pending = declared.filter((s) => !exported.has(s));
	/* A pending door must be a DELIBERATE table change, not a stray header
	 * declaration: the mapping table names it as an import, a host helper or a
	 * refused export (the last kind is linked but never offered to a guest). */
	const api = JSON.parse(readFileSync(join(root, 'tools', 'sketch-api.json'), 'utf8'));
	const offered = new Set([...api.imports, ...api.hostImports].map((e) => e.export));
	const unknown = pending.filter(
		(s) => !offered.has(s) && !api.refusedDoors.includes(s) && !HOST_ONLY_ADDITIVE_EXPORTS.includes(s)
	);
	assert.deepEqual(unknown, [],
		`pending export(s) not named by tools/sketch-api.json or the named host-only exception: ${unknown.join(', ')}`);
	/* The reverse is NOT asserted: retired doors and `memory` stay on the
	 * published module for ABI stability after their declarations are removed. */
	assert.ok(exported.size > MIN_PLAUSIBLE_SYMBOLS,
		`committed module parse found only ${exported.size} exports — the parser is broken`);
	console.log(`ABI_SURFACE declared=${declared.length} published=${exported.size} pending=${pending.length} (${pending.join(',') || 'none'})`);
});

test('Albatross ms→s door: header, definition and CMake agree without a door-table bump', () => {
	const header = readFileSync(headerPath, 'utf8');
	const cmake = readFileSync(cmakePath, 'utf8');
	const bridge = readFileSync(join(root, 'src', 'wasm_bridge.c'), 'utf8');
	const api = JSON.parse(readFileSync(join(root, 'tools', 'sketch-api.json'), 'utf8'));
	const door = 'lk_wasm_alb_ms_to_s';

	assert.ok(headerExports(header).includes(door), `${door} is not an LK_WASM_EXPORT in ${headerPath}`);
	assert.match(header, /LK_WASM_EXPORT int32_t lk_wasm_alb_ms_to_s\(int32_t ms\);/,
		`${door} has no int32_t declaration`);
	assert.match(bridge,
		/LK_WASM_EXPORT int32_t lk_wasm_alb_ms_to_s\(int32_t ms\) \{\s*return lk_alb_ms_to_s\(ms\);\s*\}/,
		`${door} is not a direct forward to src/playback.c`);
	assert.ok(linkedExports(cmake).has(door), `${door} is absent from LEAFOS_WASM_EXPORTS`);
	assert.equal(moduleExports(committedWasm).includes(door), true,
		'the released artefact must carry the host-only ms-to-s door this tree declares');

	for (const [kind, list] of [['imports', api.imports], ['hostImports', api.hostImports],
		['refusedDoors', api.refusedDoors]]) {
		assert.equal(list.includes(door), false,
			`${door} must not become a ${kind}: it is a host-callable core export`);
	}
	assert.equal(api.abi, 524373, 'the two setting doors moved the handshake to 0x80055');
	assert.match(readFileSync(join(root, 'src', 'generated', 'abi.generated.ts'), 'utf8'), /export const ABI: i32 = 524373;/);
	assert.match(readFileSync(join(root, 'include', 'leafos', 'leafos_abi.generated.h'), 'utf8'),
		/#define LK_WASM_ABI 524373/);
});

test('lane-read host helper: declared once, defined once, never a core export', () => {
	const uncomment = (text) => text.replace(/\/\*[\s\S]*?\*\//g, ' ').replace(/\/\/[^\n]*/g, ' ');
	const header = uncomment(readFileSync(headerPath, 'utf8'));
	const bridge = uncomment(readFileSync(join(root, 'src', 'wasm_bridge.c'), 'utf8'));
	const cmake = readFileSync(cmakePath, 'utf8');
	const api = JSON.parse(readFileSync(join(root, 'tools', 'sketch-api.json'), 'utf8'));

	assert.match(header, /int32_t lk_wasm_state_read_lane\(uint32_t ptr, int32_t cap, int32_t lane_mask\);/,
		'leafos_wasm.h has no lane helper declaration');
	assert.match(bridge, /int32_t lk_wasm_state_read_lane\(uint32_t ptr, int32_t cap, int32_t lane_mask\) \{/,
		'wasm_bridge.c does not define the lane helper');
	assert.doesNotMatch(header, /LK_WASM_EXPORT\s+int32_t lk_wasm_state_read_lane/,
		'a host helper must not become a core wasm export');
	assert.equal(cmake.includes('lk_wasm_state_read_lane'), false,
		'the lane helper must stay out of LEAFOS_WASM_EXPORTS');

	const door = api.hostImports.find((e) => e.export === 'lk_wasm_state_read_lane');
	assert.ok(door, 'the door table has no lane helper');
	assert.equal(door.as, 'stateReadLane');
	assert.equal(api.imports.some((e) => e.export === 'lk_wasm_state_read_lane'), false,
		'the helper is not a core import');
	assert.match(readFileSync(join(root, 'src', 'generated', 'sketch.generated.ts'), 'utf8'),
		/declare function raw_stateReadLane\(ptr: i32, cap: i32, laneMask: i32\): i32;/,
		'the generated facade does not emit the three-argument import');
	assert.equal(api.abi, 524373, 'the two generic setting doors moved the door count to 85');
	assert.match(readFileSync(join(root, 'src', 'generated', 'abi.generated.ts'), 'utf8'),
		/export const ABI: i32 = 524373;/);
	assert.match(readFileSync(join(root, 'include', 'leafos', 'leafos_abi.generated.h'), 'utf8'),
		/#define LK_WASM_ABI 524373/);
});
