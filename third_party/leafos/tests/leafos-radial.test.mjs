// radial wasm parity gate (docs/RADIAL_OS.md §8, radial-frame-determinism).
//
// The NATIVE half is tests/test_radial.c (`--gate radial-frame-determinism`):
// it runs one state sequence twice from two fresh cores and prints the five
// frame hashes. This file runs the SAME sequence against a wasm module built
// from the same sources and asserts the two agree BYTE-FOR-BYTE ON THE FRAME —
// not on the run array, not on a summary of the geometry.
//
// WHY A SECOND MODULE (`leafos-radial.wasm`) and not dist/leafos-core.wasm:
// the shipped artefact is PINNED by sha256 in dist/leafos-core.pin.json and
// checked against a fresh build (tests/leafos-wasm-parity.test.mjs, byte-drift).
// The radial skeleton is not wired into lk_draw, so publishing new bytes for it
// would be a release decision. It therefore links into its own module (see
// src/radial_wasm.c), which is built here into a scratch directory and never
// lands in dist/.
//
// The module must also keep ZERO IMPORTS: it is freestanding (-nostdlib) with
// no libm, no heap and no RNG, and an import appearing would mean a float
// builtin or an allocator crept into the pixel path. Asserted below, and the
// claim is about the FRAME CODE, which is the same code the host runs.
//
// Local vs CI (LEAFOS §8 F16 — no silent skips): toolchain missing + CI => FAIL;
// toolchain missing + local => skip with the reason.
import assert from 'node:assert/strict';
import test from 'node:test';
import { execFileSync } from 'node:child_process';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';

const root = fileURLToPath(new URL('..', import.meta.url));
const isCI = Boolean(process.env.CI);
// The two scratch build trees. Inside build/ (git-ignored) so a second run is
// cheap, and separate from tests/leafos.test.mjs's ./build so the two gates
// never race on one ninja graph.
const nativeBuild = join(root, 'build', 'radial-gate');
const wasmBuild = join(root, 'build', 'radial-gate-wasm');
const wasmPath = join(wasmBuild, 'radial', 'leafos-radial.wasm');
const PINNED_CLANG = '/opt/homebrew/bin/wasm32-clang';
const WASM_CLANG = process.env.LEAFOS_WASM_CLANG ?? PINNED_CLANG;
const KIN_ENGINES_DIR =
	process.env.LEAFOS_KIN_ENGINES_DIR ?? join(root, 'third_party', 'kin-engines');

function have(cmd, args = ['--version']) {
	try {
		execFileSync(cmd, args, { stdio: 'ignore' });
		return true;
	} catch {
		return false;
	}
}

const nativeToolchain = have('cmake') && have('clang');
const wasmToolchain = nativeToolchain && have(WASM_CLANG);
const SKIP_NATIVE = `no cmake/clang — the radial determinism gate cannot build the native runner`;
const SKIP_WASM = `no wasm compiler (${WASM_CLANG}) — wasm/native frame parity NOT verified here`;

function kinArg() {
	return `-DLEAFOS_KIN_ENGINES_DIR=${KIN_ENGINES_DIR}`;
}

let nativeHashes = null;

function nativeFrames() {
	if (nativeHashes !== null) return nativeHashes;
	execFileSync(
		'cmake',
		[
			'-S',
			root,
			'-B',
			nativeBuild,
			'-DCMAKE_BUILD_TYPE=Release',
			kinArg()
		],
		{ stdio: 'inherit' }
	);
	execFileSync('cmake', ['--build', nativeBuild, '--target', 'leafos-radial-tests', '-j'], {
		stdio: 'inherit'
	});
	const out = execFileSync(join(nativeBuild, 'leafos-radial-tests'), ['--gate', 'radial-frame-determinism'], {
		encoding: 'utf8'
	});
	assert.match(out, /radial-frame-determinism: PASS/, 'the native half must pass on its own');
	const hashes = [];
	for (const line of out.split('\n')) {
		const m = line.match(/^RDLDET f(\d)=(0x[0-9a-f]{16})$/);
		if (m) hashes[Number(m[1])] = m[2];
	}
	assert.equal(hashes.length, 5, 'the native gate prints five frame hashes');
	assert.ok(new Set(hashes).size >= 4, 'the five frames are not all the same frame');
	nativeHashes = hashes;
	return hashes;
}

function buildWasm() {
	execFileSync(
		'cmake',
		[
			'-S',
			root,
			'-B',
			wasmBuild,
			'-DCMAKE_BUILD_TYPE=Release',
			'-DLEAFOS_CORE_WASM=ON',
			'-DGYRFALCON_WASM=ON',
			`-DCMAKE_TOOLCHAIN_FILE=${join(KIN_ENGINES_DIR, 'gyrfalcon', 'cmake', 'wasm32-toolchain.cmake')}`,
			`-DCMAKE_C_COMPILER=${WASM_CLANG}`,
			`-DLEAFOS_WASM_OUT=${join(wasmBuild, 'unused')}`,
			kinArg()
		],
		{ stdio: 'inherit' }
	);
	execFileSync('cmake', ['--build', wasmBuild, '--target', 'leafos-radial-wasm', '-j'], {
		stdio: 'inherit'
	});
	return readFileSync(wasmPath);
}

// ── the synthetic face of tests/test_radial.c, byte for byte ──────────────
// 64x64 MSDF-ish plane from one formula, four 32x32 cells shared by 16 glyphs,
// 500 fu advances at upm 1000. The frame hash depends on every one of these
// numbers, which is the point: a gate that renders a different font on each
// side would fail for the wrong reason.
const ATLAS_W = 64;
const ATLAS_H = 64;
const GLYPH_BYTES = 16;
const LABELS = ['AAAA', 'BBBB', 'CCCC', 'DDDD', 'EEEE', 'FFFF', 'GGGG', 'HHHH', 'IIII', 'JJJJ', 'KKKK', 'LLLL', 'MMMM', 'NNNN', 'OOOO', 'PPPP'];
const CELLS = [
	[0, 0],
	[32, 0],
	[0, 32],
	[32, 32]
];
const FACE = { upm: 1000, ascender: 700, descender: -200, linegap: 0, pxrange_q8: 1024, bake_px: 32 };

function synValue(x, y) {
	return (x * 16 + y * 3 + 7) & 0xff;
}

function bindFace(wasm) {
	// The linker's __heap_base: `work + work_len` is the framebuffer, and a
	// font written there is quantised away on the next frame (the labels would
	// silently go blank — this gate caught exactly that).
	let base = wasm.lk_radial_wasm_heap_base();
	const atlasBytes = ATLAS_W * ATLAS_H * 3;
	const glyphBytes = 17 * GLYPH_BYTES;
	const strings = LABELS.map((s) => Buffer.from(s, 'utf8'));
	const stringBytes = strings.reduce((n, s) => n + s.length + 1, 0);
	const need = base + atlasBytes + glyphBytes + stringBytes + 256;
	if (need > wasm.memory.buffer.byteLength) {
		wasm.memory.grow(Math.ceil((need - wasm.memory.buffer.byteLength) / 65536));
	}
	const dv = new DataView(wasm.memory.buffer);
	const bytes = new Uint8Array(wasm.memory.buffer);

	for (let y = 0; y < ATLAS_H; y++) {
		for (let x = 0; x < ATLAS_W; x++) {
			const p = base + (y * ATLAS_W + x) * 3;
			const v = synValue(x, y);
			bytes[p] = v;
			bytes[p + 1] = v;
			bytes[p + 2] = 255;
		}
	}
	const atlasPtr = base;
	const glyphPtr = base + atlasBytes;

	// slot 0: the space (no ink); slots 1..16: 'A'..'P'.
	const put = (i, cp, adv, bearX, bearY, ax, ay, w, h, idx, flags) => {
		const p = glyphPtr + i * GLYPH_BYTES;
		dv.setUint16(p + 0, cp, true);
		dv.setInt16(p + 2, adv, true);
		dv.setInt16(p + 4, bearX, true);
		dv.setInt16(p + 6, bearY, true);
		dv.setUint8(p + 8, ax);
		dv.setUint8(p + 9, ay);
		dv.setUint8(p + 10, w);
		dv.setUint8(p + 11, h);
		dv.setUint16(p + 12, idx, true);
		dv.setUint8(p + 14, flags);
		dv.setUint8(p + 15, 0);
	};
	put(0, 0x20, 500, 0, 0, 0, 0, 0, 0, 0, 0);
	for (let i = 1; i <= 16; i++) {
		const c = CELLS[i & 3];
		put(i, 0x40 + i, 500, 0, -700, c[0], c[1], 32, 32, i, 1);
	}

	assert.equal(
		wasm.lk_radial_wasm_text_bind(
			glyphPtr,
			17,
			0,
			0,
			FACE.upm,
			FACE.ascender,
			FACE.descender,
			FACE.pxrange_q8,
			FACE.bake_px,
			FACE.linegap
		),
		0,
		'the synthetic table binds'
	);
	assert.equal(wasm.lk_radial_wasm_atlas_bind(atlasPtr, ATLAS_W, ATLAS_H), 0, 'the 64x64 plane binds');

	let strPtr = glyphPtr + glyphBytes;
	LABELS.forEach((_, i) => {
		bytes.set(strings[i], strPtr);
		bytes[strPtr + strings[i].length] = 0;
		wasm.lk_radial_wasm_label(i, strPtr);
		strPtr += strings[i].length + 1;
	});
}

function hashOf(wasm) {
	const lo = BigInt(wasm.lk_radial_wasm_hash_lo() >>> 0);
	const hi = BigInt(wasm.lk_radial_wasm_hash_hi() >>> 0);
	return '0x' + ((hi << 32n) | lo).toString(16).padStart(16, '0');
}

function settle(wasm) {
	for (let i = 0; i < 4096; i++) if (wasm.lk_radial_wasm_tick() !== 0) return;
	assert.fail('the ring never settled');
}

test('the radial module has ZERO imports (freestanding: no libm, no heap, no RNG)', { skip: !wasmToolchain && SKIP_WASM }, () => {
	const bytes = buildWasm();
	const mod = new WebAssembly.Module(bytes);
	const imports = WebAssembly.Module.imports(mod);
	assert.deepEqual(imports, [], `the radial module imports ${JSON.stringify(imports)} — the integer-only claim is broken`);
	// A module that exported nothing could not fail; say what it promises.
	const names = WebAssembly.Module.exports(mod).map((e) => e.name).sort();
	for (const want of ['lk_radial_wasm_init', 'lk_radial_wasm_draw', 'lk_radial_wasm_hash_lo', 'lk_radial_wasm_hash_hi']) {
		assert.ok(names.includes(want), `the radial module does not export ${want}`);
	}
	// And it is NOT the published artefact: dist/ is pinned and untouched.
	assert.notEqual(wasmPath, join(root, 'dist', 'leafos-core.wasm'));
});

test('radial-frame-determinism: native and wasm agree on the frame hash', { skip: !(nativeToolchain && wasmToolchain) ? (nativeToolchain ? SKIP_WASM : SKIP_NATIVE) : false }, () => {
	const native = nativeFrames();
	const wasm = new WebAssembly.Instance(new WebAssembly.Module(buildWasm()), {}).exports;

	assert.equal(wasm.lk_radial_wasm_init(), 1, 'wasm init carves the static arena');
	wasm.lk_radial_wasm_count(8);
	wasm.lk_radial_wasm_em(12);
	bindFace(wasm);

	// The exact sequence tests/test_radial.c's gate_frame_determinism() runs.
	const got = [];
	settle(wasm);
	got[0] = (wasm.lk_radial_wasm_draw(0x07), hashOf(wasm));

	wasm.lk_radial_wasm_turn(1);
	wasm.lk_radial_wasm_tick();
	got[1] = (wasm.lk_radial_wasm_draw(0x07), hashOf(wasm));

	settle(wasm);
	got[2] = (wasm.lk_radial_wasm_draw(0x07), hashOf(wasm));

	wasm.lk_radial_wasm_index(wasm.lk_radial_wasm_sel());
	got[3] = (wasm.lk_radial_wasm_draw(0x07), hashOf(wasm));

	wasm.lk_radial_wasm_index(-1);
	wasm.lk_radial_wasm_turn(-2);
	settle(wasm);
	got[4] = (wasm.lk_radial_wasm_draw(0x07), hashOf(wasm));

	for (let i = 0; i < 5; i++) {
		assert.equal(
			got[i],
			native[i],
			`frame ${i}: wasm ${got[i]} != native ${native[i]} — the frame is not the same frame on both backends`
		);
	}
	// Not a hash of nothing: the sector pass alone is one composite deep, and
	// the frame has ink in the item band and in the hub.
	//
	// RE-BASED v0.12.0 (2026-11-01). The old floor was `nonzero > 20000`, which
	// was calibrated against the two-tint palette: every unselected sector
	// painted a non-black tint, so most of the band was nonzero BY CONSTRUCTION.
	// Under the three-colour rule the unselected sectors paint BASE, and the
	// shipped BASE is black — so a correct frame is now mostly zero, and that
	// floor would have failed on a *correct* render. The guard's real job is
	// "this is a picture, not a blank canvas", so it now asserts STRUCTURE
	// instead of area: several distinct byte values must appear (the accent
	// wedge, the fg labels and the alpha-128 bezel ticks are three different
	// values), over a floor low enough to be palette-independent but high enough
	// to catch a frame that quantised to black.
	const frame = new Uint8Array(wasm.memory.buffer, wasm.lk_radial_wasm_frame(), wasm.lk_radial_wasm_frame_len());
	let nonzero = 0;
	const distinct = new Set();
	for (const b of frame) {
		if (b !== 0) nonzero += 1;
		distinct.add(b);
	}
	assert.ok(nonzero > 2000, `the frame is nearly blank (${nonzero} nonzero bytes)`);
	assert.ok(
		distinct.size >= 3,
		`the frame has no structure — only ${distinct.size} distinct byte value(s), expected the accent wedge, the labels and the bezel ticks`
	);
});

test('the radial selection crosses the ring the same way on both backends', { skip: !(nativeToolchain && wasmToolchain) ? (nativeToolchain ? SKIP_WASM : SKIP_NATIVE) : false }, () => {
	const wasm = new WebAssembly.Instance(new WebAssembly.Module(buildWasm()), {}).exports;
	assert.equal(wasm.lk_radial_wasm_init(), 1, 'wasm init');
	for (let n = 3; n <= 16; n++) {
		wasm.lk_radial_wasm_count(n);
		let sel = wasm.lk_radial_wasm_sel();
		const seen = new Set([sel]);
		for (let k = 0; k < n; k++) {
			const next = wasm.lk_radial_wasm_turn(1);
			const step = (next - sel + n) % n;
			assert.ok(step === 1 || step === n - 1, `n=${n}: a detent moved ${step} items`);
			sel = next;
			seen.add(sel);
		}
		assert.equal(seen.size, n, `n=${n}: a revolution visited ${seen.size} items`);
	}
});

// v0.9.0: the ABSOLUTE selection verb on the radial module too, so the
// unpublished gate module and the published one cannot diverge in the one
// place a host's angle->index mapping lands. Every index of every count is
// selected from an arbitrary start; the push is a distance in sectors, so a
// sign error or an off-by-one shows up here and not as a /kin bug.
test('the radial module selects an absolute index exactly (v0.9.0)', { skip: !wasmToolchain && SKIP_WASM }, () => {
	const wasm = new WebAssembly.Instance(new WebAssembly.Module(buildWasm()), {}).exports;
	assert.equal(wasm.lk_radial_wasm_init(), 1, 'wasm init');
	for (let n = 3; n <= 16; n++) {
		wasm.lk_radial_wasm_count(n);
		for (const start of [0, n - 1, Math.floor(n / 2)]) {
			assert.equal(wasm.lk_radial_wasm_select(start), start, `n=${n}: park on ${start}`);
			for (let i = 0; i < n; i++) {
				assert.equal(wasm.lk_radial_wasm_select(i), i, `n=${n}: select(${i}) returns ${i}`);
				assert.equal(wasm.lk_radial_wasm_sel(), i, `n=${n}: the model reports ${i}`);
			}
		}
		// Out of range is a refusal: the current selection comes back unchanged.
		assert.equal(wasm.lk_radial_wasm_select(1), 1, `n=${n}: park on 1`);
		assert.equal(wasm.lk_radial_wasm_select(n), 1, `n=${n}: select(n) refuses`);
		assert.equal(wasm.lk_radial_wasm_select(-1), 1, `n=${n}: select(-1) refuses`);
		assert.equal(wasm.lk_radial_wasm_sel(), 1, `n=${n}: a refusal moves nothing`);
	}
});
