// leafos wasm parity gate (LEAFOS S3 / D5).
//
// Same input log → byte-identical frames, native vs wasm, on all 10 core
// scenes (tests/scenes_core.c: 8 event logs + 2 CD face configs) + all 5 colour scenes
// (third_party/kin-engines/gyrfalcon/tests/scenes_color.c, the pinned
// renderer). Core visual goldens are SUSPENDED while the UX is rebuilt
// (see tests/leafos.test.mjs): no committed core hashes are compared
// here anymore — the differential native-vs-wasm check below is the gate
// that survives. Colour goldens (the GOLDEN_* anchors in the pinned
// third_party/kin-engines/gyrfalcon/tests/test_color.c) still hold:
// gyrfalcon primitives are untouched. Every scene also asserts
// panel_bytes == dirty_lines * 240 (the line-only flusher: O13b
// REGION-NO, so there is no region transfer to check).
//
// Module under test: a FRESH build from current source when the resolved
// wasm compiler (LEAFOS_WASM_CLANG ?? the pinned macOS clang) exists
// (catches source/artifact drift), else the COMMITTED artifact
// dist/leafos-core.wasm (published by this repo and consumed by pin, so
// the golden comparison stays meaningful without any toolchain).
// scripts/build-leafos-wasm.mjs owns the rebuild; this gate never
// invents flags.
//
// Local vs CI: the wasm-vs-committed comparison needs only node, so it
// always runs. The DIRECT native-vs-wasm comparison needs cmake + clang;
// the byte-drift gate needs the PINNED wasm compiler. Absent toolchain:
// missing + CI=true => FAIL, missing + local => skip (LEAFOS §8 F16).
//
// Byte equality is only defined for the pinned toolchain. Measured
// 2026-10-15: the emscripten-bundled clang 24 emits 18061 B for this
// source; ubuntu-latest's clang + lld emits 22318 B for the SAME source,
// while every behavioural check (10 core scenes, 5 colour goldens,
// native-vs-wasm parity, save round-trip) passes against BOTH. Behaviour
// is toolchain-independent; container bytes are not. So the byte gate is
// scoped to the pinned compiler, and any other toolchain asserts ABI
// equality of its fresh build instead (a different linker silently
// dropping an export is the real cross-toolchain risk).
import assert from 'node:assert/strict';
import test from 'node:test';
import { execFileSync } from 'node:child_process';
import { existsSync, mkdtempSync, readFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';

const root = fileURLToPath(new URL('..', import.meta.url));
const committedWasm = join(root, 'dist', 'leafos-core.wasm');
const bridgePath = join(root, 'src', 'wasm_bridge.c');
const PINNED_CLANG = '/opt/homebrew/bin/wasm32-clang';
// Compiler under test: LEAFOS_WASM_CLANG overrides the pinned macOS path
// (scripts/build-leafos-wasm.mjs honours the same env var), so a machine
// that is not this Mac can take the fresh-build path. Gate the fresh build
// on this resolved path existing — never on the pinned path alone.
const WASM_CLANG = process.env.LEAFOS_WASM_CLANG ?? PINNED_CLANG;

const isCI = Boolean(process.env.CI);
const STRIDE = 240;
const FRAME_BYTES = STRIDE * 240;

// Committed S1b colour goldens — the exact GOLDEN_* anchors from the
// pinned third_party/kin-engines/gyrfalcon/tests/test_color.c
// (order = scene_color_names).
const COLOR_GOLDEN = {
	chart64: '0x6592116b4eb40ee5',
	pal_blit: '0x4258083b7ae9c725',
	text_color: '0xd49b6f7fcc23d6ce',
	gradients: '0x7dbe113db736b8c0',
	home: '0x29a6ff68a66d233d'
};
const COLOR_NAMES = Object.keys(COLOR_GOLDEN);

// Renderer include path for the bridge syntax gate below. It resolves the
// SAME checkout the build uses: LEAFOS_KIN_ENGINES_DIR when the environment
// sets one (the presets, the wasm build script and this gate then all agree),
// else the pin. Without this the gate compiles against the submodule while the
// build compiles against an override, which is how a gate goes quietly dead.
const KIN_ENGINES_DIR =
	process.env.LEAFOS_KIN_ENGINES_DIR ?? join(root, 'third_party', 'kin-engines');

// Event types — the lk_evtype vocabulary (leafos_core_events.h).
const EV = { ROTATE: 1, TAP: 2, LONGPRESS: 3, SWIPE: 4, TICK_HOLD: 5, WHEEL_POS: 6 };
const SWIPE_FLICK = 1;

// Host seam unwrap, verbatim from host/sim_input.h (O7: the seam lives in
// the host, never the core). Integer division, first reading emits 0.
function unwrapSeq(raw, range = 96) {
	const deltas = [];
	let prev = 0;
	let ready = false;
	for (const cur of raw) {
		if (!ready) {
			prev = cur;
			ready = true;
			deltas.push(0);
			continue;
		}
		let d = cur - prev;
		while (d > range / 2) d -= range;
		while (d < -(range / 2)) d += range;
		deltas.push(d);
		prev = cur;
	}
	return deltas;
}

const idle = (n) => Array.from({ length: n }, () => null);
const ev = (type, a = 0, b = 0, c = 0) => ({ type, a, b, c });

// Input logs mirroring scenes_core.c tick-for-tick.
const CORE_LOGS = {
	boot: idle(1),
	idle_60: idle(60),
	rotate_cw: Array.from({ length: 8 }, () => ev(EV.ROTATE, 12)),
	rotate_seam: unwrapSeq([90, 95, 2, 10, 95]).map((d) => ev(EV.ROTATE, d)),
	tap_toggle: [ev(EV.TAP, 0), ...idle(5), ev(EV.TAP, 0), ...idle(5)],
	to_library: [ev(EV.TAP, 1), ...idle(40)],
	nowplay: [ev(EV.TAP, 1), ...idle(35), ev(EV.TAP, 1), ...idle(40)]
	// save_roundtrip is scripted separately (needs the blob round trip).
};

// CD face configs mirroring scenes_core.c tick-for-tick: the face is armed
// by STATE (lk_wasm_cd_config), not by the event queue — same (config, hold,
// tick count) on both sides. Values match scene_cd_hover / scene_cd_spin.
// The hold is the fast-forward quadrant (clock 16384, r 100 — outside the 88
// medallion, which swallows r < 88 on every screen): since the medallion flip
// the plate shows only while a hold is live, so the hold is part of the scene
// the same way the config is.
const CD_CONFIGS = {
	cd_hover: { enable: 1, step: 65536, light: 8192, gain: 128, flags: 0x17, seed: 42, ticks: 10 },
	cd_spin: { enable: 1, step: 1820, light: 8192, gain: 128, flags: 0x1b, seed: 7, ticks: 30 }
};

function runCD(wasm, name) {
	const cd = CD_CONFIGS[name];
	assert.ok(cd, `unknown CD scene ${name}`);
	assert.equal(wasm.lk_wasm_init(), 1, 'wasm init carves the static arena');
	// scenes_core.c's CD scenes switch the menu off AND request NOWPLAY: the
	// CD face is the NOW PLAY visual and lk_layer_gfx gates it to that screen.
	wasm.lk_wasm_menu_polar(0);
	assert.equal(wasm.lk_wasm_screen_req(2), 0, 'NOWPLAY requested');
	wasm.lk_wasm_cd_config(cd.enable, cd.step, cd.light, cd.gain, cd.flags, cd.seed);
	wasm.lk_wasm_event(EV.LONGPRESS, 16384, 100, 0);
	wasm.lk_wasm_tick();
	for (let i = 0; i < cd.ticks; i++) wasm.lk_wasm_tick();
}

function fnv1a64(bytes) {
	let h = 14695981039346656037n;
	for (const b of bytes) {
		h ^= BigInt(b);
		h = (h * 1099511628211n) & 0xffffffffffffffffn;
	}
	return '0x' + h.toString(16).padStart(16, '0');
}

function loadWasm(wasmPath) {
	const bytes = readFileSync(wasmPath);
	const mod = new WebAssembly.Module(bytes);
	const inst = new WebAssembly.Instance(mod, {});
	return inst.exports;
}

function frameBytes(wasm) {
	const off = wasm.lk_wasm_frame();
	assert.equal(wasm.lk_wasm_frame_len(), FRAME_BYTES, 'frame length is one 240x240 RGB222 frame');
	return new Uint8Array(wasm.memory.buffer.slice(off, off + FRAME_BYTES));
}

function wasmHash(wasm) {
	const lo = BigInt(wasm.lk_wasm_hash_lo() >>> 0);
	const hi = BigInt(wasm.lk_wasm_hash_hi() >>> 0);
	return '0x' + ((hi << 32n) | lo).toString(16).padStart(16, '0');
}

function wasmStats(wasm) {
	return {
		dirty_lines: wasm.lk_wasm_dirty_lines(),
		panel_bytes: wasm.lk_wasm_panel_bytes(),
		gfx_ops: wasm.lk_wasm_gfx_ops(),
		touched_pixels: wasm.lk_wasm_touched_pixels()
	};
}

function runLog(wasm, log) {
	assert.equal(wasm.lk_wasm_init(), 1, 'wasm init carves the static arena');
	for (const step of log) {
		if (step !== null) wasm.lk_wasm_event(step.type, step.a, step.b, step.c);
		wasm.lk_wasm_tick();
	}
}

// save_roundtrip has no plain log: 4 rotates, snapshot, drift, restore —
// the restored frame must equal the snapshot frame (scenes_core.c).
// Returns { len, h1, h2 }.
function runSaveRoundtrip(wasm) {
	assert.equal(wasm.lk_wasm_init(), 1, 'wasm init carves the static arena');
	// The live pie's angle/selection is deliberately outside the LK01 blob
	// (same rule as the wheel), so the scene disables it and the frame is a
	// function of what the blob carries.
	wasm.lk_wasm_menu_polar(0);
	for (let i = 0; i < 4; i++) {
		wasm.lk_wasm_event(EV.ROTATE, 12, 0, 0);
		wasm.lk_wasm_tick();
	}
	for (let i = 0; i < 10; i++) wasm.lk_wasm_tick();

	const len = wasm.lk_wasm_save();
	assert.ok(len > 0 && len <= wasm.lk_wasm_blob_len(), `save must write within the blob scratch, got ${len}`);
	const blobOff = wasm.lk_wasm_blob();
	const saved = new Uint8Array(wasm.memory.buffer.slice(blobOff, blobOff + len));
	const h1 = wasmHash(wasm);

	for (let i = 0; i < 40; i++) wasm.lk_wasm_tick();
	new Uint8Array(wasm.memory.buffer).set(saved, blobOff);
	assert.equal(wasm.lk_wasm_load(len), 0, 'clean blob loads');
	const h2 = wasmHash(wasm);
	return { len, h1, h2 };
}

// The module under test: fresh from source when the resolved compiler is
// around, else the COMMITTED artifact (which must exist — it is published
// by this repo and consumed by pin).
let wasmPath = null;
let wasmFresh = false;
function ensureModule() {
	if (wasmPath) return wasmPath;
	if (existsSync(WASM_CLANG)) {
		const outDir = mkdtempSync(join(tmpdir(), 'leafos-wasm-parity-'));
		execFileSync('node', [join(root, 'scripts', 'build-leafos-wasm.mjs'), '--out', outDir], {
			stdio: 'inherit'
		});
		wasmPath = join(outDir, 'leafos-core.wasm');
		wasmFresh = true;
	} else if (existsSync(committedWasm)) {
		wasmPath = committedWasm;
	} else {
		assert.fail(
			`no wasm module: wasm compiler missing (${WASM_CLANG}) and committed artifact absent (${committedWasm})`
		);
	}
	console.log(`leafos-wasm-parity: testing ${wasmFresh ? 'FRESH' : 'COMMITTED'} module ${wasmPath}`);
	return wasmPath;
}

test('wasm bridge source hygiene (no FP, no heap, no RNG)', () => {
	const src = readFileSync(bridgePath, 'utf8');
	const hits = src.split('\n').filter((line) => /float|double|malloc|rand\(/.test(line));
	assert.deepEqual(hits, [], `wasm_bridge.c must stay freestanding-clean, got: ${hits.join(' | ')}`);
});

test('wasm bridge is -Werror=float-conversion clean', () => {
	try {
		execFileSync('clang', ['--version'], { stdio: 'ignore' });
	} catch {
		if (isCI) assert.fail('clang required under CI for the float-conversion gate');
		else return console.log('leafos-wasm-parity: skipped float-conversion check (no clang)');
	}
	execFileSync(
		'clang',
		[
			'-fsyntax-only',
			'-Wall',
			'-Wextra',
			'-Werror',
			'-ffreestanding',
			'-fno-builtin',
			'-Werror=float-conversion',
			'-I',
			join(root, 'include'),
			'-I',
			join(root, 'include', 'leafos'),
			'-I',
			join(KIN_ENGINES_DIR, 'gyrfalcon', 'include'),
			// gyrfalcon_ops.h includes "ops_wire.h" (the GENERATED wire table), so a
			// TU that reaches gyrfalcon's op types needs this directory — the build
			// gets it from CMake's target_include_directories, and this check has
			// to name the same paths or it compiles a different tree. It became
			// necessary when wasm_bridge.c took on leafos_sketch.h (the sketch
			// segment door): leafos_sketch.h -> leafos_pen.h -> gyrfalcon_ops.h.
			'-I',
			join(KIN_ENGINES_DIR, 'gyrfalcon', 'ops', 'generated'),
			bridgePath
		],
		{ stdio: 'inherit' }
	);
});

// Byte-drift gate: the committed artifact is what this repo PUBLISHES (the
// consumer pins it by sha256), and the fresh build is byte-deterministic
// (two consecutive `npm run wasm` runs share one sha256) — so when the
// resolved compiler is present the fresh bytes must equal the committed
// bytes, or the artifact is stale. Without the compiler this gate cannot
// run: missing + CI=true => FAIL, missing + local => SKIPPED with a reason,
// never a silent pass (a local skip means "drift not checked on this
// machine").
const BYTE_DRIFT_SKIP =
	`wasm compiler absent (${WASM_CLANG}) — byte-drift NOT verified here; run ` +
	'`npm run wasm` where the compiler exists';
if (!existsSync(WASM_CLANG)) {
	if (isCI) {
		test('committed wasm artifact matches a fresh build from source (byte-drift gate)', () => {
			assert.fail(`${BYTE_DRIFT_SKIP} — under CI=true this gate must fail, never skip (LEAFOS §8 F16)`);
		});
	} else {
		test(
			`committed wasm artifact matches a fresh build from source (skipped: ${BYTE_DRIFT_SKIP})`,
			{ skip: BYTE_DRIFT_SKIP },
			() => {}
		);
	}
} else if (WASM_CLANG === PINNED_CLANG) {
	test('committed wasm artifact matches a fresh build from source (byte-drift gate)', () => {
		const freshPath = ensureModule();
		assert.equal(wasmFresh, true, `expected a FRESH module with the wasm compiler present, got ${freshPath}`);
		const freshBytes = readFileSync(freshPath);
		const committedBytes = readFileSync(committedWasm);
		assert.ok(
			Buffer.from(freshBytes).equals(Buffer.from(committedBytes)),
			`stale wasm artifact: fresh build is ${freshBytes.length} B but committed ${committedWasm} is ${committedBytes.length} B — with the pinned compiler the build is byte-deterministic, so any drift means the artifact was not rebuilt; run ` +
				'`npm run wasm`'
		);
	});
} else {
	// A different (but working) toolchain: bytes WILL differ by design, so
	// assert the property that must hold everywhere — the export surface.
	// This is the cross-toolchain risk that matters: a different linker
	// silently dropping an exported symbol would ship a module the host
	// cannot call.
	test('fresh build from a non-pinned toolchain exports the same ABI surface as the committed artifact', () => {
		const freshPath = ensureModule();
		assert.equal(wasmFresh, true, `expected a FRESH module with a wasm compiler present, got ${freshPath}`);
		const exportNames = (p) =>
			WebAssembly.Module.exports(new WebAssembly.Module(readFileSync(p)))
				.map((e) => e.name)
				.sort();
		assert.deepEqual(
			exportNames(freshPath),
			exportNames(committedWasm),
			`the fresh build from ${WASM_CLANG} exports a different ABI surface than the committed artifact (module bytes differ between toolchains by design; the export surface must not)`
		);
	});
}

const CORE_SCENE_NAMES = [
	'boot',
	'idle_60',
	'rotate_cw',
	'rotate_seam',
	'tap_toggle',
	'to_library',
	'nowplay',
	'save_roundtrip',
	'cd_hover',
	'cd_spin'
];

test('wasm core scenes are deterministic (10 scenes)', () => {
	const wasm = loadWasm(ensureModule());

	for (const name of CORE_SCENE_NAMES) {
		if (name === 'cd_hover' || name === 'cd_spin') {
			// CD determinism: two fresh configs must agree (D5 across instances).
			runCD(wasm, name);
			const first = { hash: wasmHash(wasm), bytes: frameBytes(wasm), stats: wasmStats(wasm) };
			runCD(wasm, name);
			const second = { hash: wasmHash(wasm), bytes: frameBytes(wasm) };
			assert.equal(second.hash, first.hash, `${name}: two wasm runs must agree`);
			assert.deepEqual(second.bytes, first.bytes, `${name}: two wasm frames byte-identical`);
			assert.equal(fnv1a64(first.bytes), first.hash, `${name}: JS FNV-1a must equal the wasm hash`);
			assert.equal(
				first.stats.panel_bytes,
				first.stats.dirty_lines * STRIDE,
				`${name}: panel_bytes must equal dirty_lines * 240`
			);
			continue;
		}
		if (name === 'save_roundtrip') {
			// Scripted scene: snapshot, drift, restore.
			const { h1, h2 } = runSaveRoundtrip(wasm);
			assert.equal(h2, h1, 'save_roundtrip: round trip must restore the frame');
			const re = runSaveRoundtrip(wasm);
			assert.equal(re.h2, h2, 'save_roundtrip: two wasm runs must agree');
			const stats = wasmStats(wasm);
			assert.equal(
				stats.panel_bytes,
				stats.dirty_lines * STRIDE,
				'save_roundtrip: panel_bytes must equal dirty_lines * 240'
			);
			continue;
		}
		// Determinism: two fresh runs must agree (D5 across instances).
		runLog(wasm, CORE_LOGS[name]);
		const first = { hash: wasmHash(wasm), bytes: frameBytes(wasm), stats: wasmStats(wasm) };
		runLog(wasm, CORE_LOGS[name] ?? []);
		const second = { hash: wasmHash(wasm), bytes: frameBytes(wasm) };
		assert.equal(second.hash, first.hash, `${name}: two wasm runs must agree`);
		assert.deepEqual(second.bytes, first.bytes, `${name}: two wasm frames byte-identical`);

		// The bytes JS reads are the bytes hashed: independent FNV-1a.
		assert.equal(fnv1a64(first.bytes), first.hash, `${name}: JS FNV-1a must equal the wasm hash`);
		assert.equal(
			first.stats.panel_bytes,
			first.stats.dirty_lines * STRIDE,
			`${name}: panel_bytes must equal dirty_lines * 240`
		);
	}
});

test('wasm save/load round trip restores the frame (S2 scene 8)', () => {
	const wasm = loadWasm(ensureModule());
	assert.equal(wasm.lk_wasm_init(), 1, 'wasm init carves the static arena');
	wasm.lk_wasm_menu_polar(0);
	for (let i = 0; i < 4; i++) {
		wasm.lk_wasm_event(EV.ROTATE, 12, 0, 0);
		wasm.lk_wasm_tick();
	}
	for (let i = 0; i < 10; i++) wasm.lk_wasm_tick();

	const len = wasm.lk_wasm_save();
	assert.ok(len > 0 && len <= wasm.lk_wasm_blob_len(), `save must write within the blob scratch, got ${len}`);
	const blobOff = wasm.lk_wasm_blob();
	const saved = new Uint8Array(wasm.memory.buffer.slice(blobOff, blobOff + len));
	const h1 = wasmHash(wasm);

	for (let i = 0; i < 40; i++) wasm.lk_wasm_tick();

	// Exercise the host copy path: clobber the scratch, copy back, load.
	const mem = new Uint8Array(wasm.memory.buffer);
	mem.fill(0, blobOff, blobOff + len);
	assert.notDeepEqual(
		new Uint8Array(wasm.memory.buffer.slice(blobOff, blobOff + len)),
		saved,
		'scratch must actually clobber'
	);
	mem.set(saved, blobOff);
	assert.equal(wasm.lk_wasm_load(len), 0, 'clean blob loads');
	const h2 = wasmHash(wasm);
	assert.equal(h2, h1, 'round trip must restore the frame');
	assert.equal(
		wasm.lk_wasm_panel_bytes(),
		wasm.lk_wasm_dirty_lines() * STRIDE,
		'save_roundtrip: panel_bytes == dirty_lines * 240'
	);

	// Corruption refuses (same contract as lk_load).
	mem[blobOff + 20] ^= 0xff;
	assert.notEqual(wasm.lk_wasm_load(len), 0, 'corrupt blob must refuse');
});

test('wasm flick drains without moving stubbed state (passthrough intact)', () => {
	const wasm = loadWasm(ensureModule());
	assert.equal(wasm.lk_wasm_init(), 1, 'wasm init carves the static arena');
	assert.equal(wasm.lk_wasm_screen(), 0, 'scene starts on home');
	wasm.lk_wasm_event(EV.SWIPE, 1, 0, SWIPE_FLICK);
	wasm.lk_wasm_tick();
	assert.equal(wasm.lk_wasm_screen(), 0, 'stubbed mapping: flick leaves the screen put');
	wasm.lk_wasm_event(EV.SWIPE, -1, 0, SWIPE_FLICK);
	wasm.lk_wasm_tick();
	assert.equal(wasm.lk_wasm_screen(), 0, 'stubbed mapping: negative flick leaves the screen put');
});

test('wasm colour scenes match committed goldens (5 scenes)', () => {
	const wasm = loadWasm(ensureModule());
	for (let i = 0; i < COLOR_NAMES.length; i++) {
		const name = COLOR_NAMES[i];
		assert.equal(wasm.lk_wasm_init(), 1, 'wasm init carves the static arena');
		assert.equal(wasm.lk_wasm_color_scene(i), 0, `${name}: colour scene renders`);
		const first = { hash: wasmHash(wasm), bytes: frameBytes(wasm), stats: wasmStats(wasm) };
		assert.equal(wasm.lk_wasm_color_scene(i), 0, `${name}: colour scene re-renders`);
		assert.equal(wasmHash(wasm), first.hash, `${name}: colour re-render deterministic`);

		assert.equal(fnv1a64(first.bytes), first.hash, `${name}: JS FNV-1a must equal the wasm hash`);
		assert.equal(first.hash, COLOR_GOLDEN[name], `${name}: wasm frame must equal the committed S1b hash`);
		assert.equal(
			first.stats.panel_bytes,
			first.stats.dirty_lines * STRIDE,
			`${name}: panel_bytes must equal dirty_lines * 240`
		);
	}
	assert.equal(wasm.lk_wasm_color_scene(99), -1, 'out-of-range colour scene refuses');
});

// ABI-seam saturation (src/wasm_bridge.c lk_wasm_event): guest callers pass
// int32, the wire/panel fields are int16/uint16 — a bare cast WRAPS
// ((int16_t)70000 == 4464), so the panel and any mirror disagree about
// the drawn value. The seam must SATURATE instead. Observed through the
// save blob (payload bytes 24..27 carry motion pos_steps little-endian —
// the same field lk_motion_pos reads natively); there is no wasm motion
// getter, so the blob is the observable seam.
test('wasm event seam saturates int32 to int16/uint16 (no wrap)', () => {
	const wasm = loadWasm(ensureModule());
	const readMotionPos = () => {
		const len = wasm.lk_wasm_save();
		assert.ok(len > 0 && len <= wasm.lk_wasm_blob_len(), `save must write within the blob scratch, got ${len}`);
		const off = wasm.lk_wasm_blob();
		const m = new Uint8Array(wasm.memory.buffer.slice(off, off + len));
		assert.ok(m.length >= 28, `blob must carry the motion payload, got ${m.length} B`);
		return m[24] | (m[25] << 8) | (m[26] << 16) | (m[27] << 24);
	};

	assert.equal(wasm.lk_wasm_init(), 1, 'wasm init carves the static arena');
	wasm.lk_wasm_event(EV.ROTATE, 70000, 0, 0);
	wasm.lk_wasm_tick();
	assert.equal(readMotionPos(), 32767, 'a=70000 must saturate to INT16_MAX, not wrap to 4464');

	assert.equal(wasm.lk_wasm_init(), 1, 'wasm init carves the static arena');
	wasm.lk_wasm_event(EV.ROTATE, -70000, 0, 0);
	wasm.lk_wasm_tick();
	assert.equal(readMotionPos(), -32768, 'a=-70000 must saturate to INT16_MIN, not wrap to -4464');

	assert.equal(wasm.lk_wasm_init(), 1, 'wasm init carves the static arena');
	wasm.lk_wasm_event(EV.ROTATE, 12, 0, 0);
	wasm.lk_wasm_tick();
	assert.equal(readMotionPos(), 12, 'in-range deltas pass through unchanged');

	// The type field narrows int32 -> uint16 at the same seam: 65537 used
	// to wrap to 1 (ROTATE) and move the odometer; saturated to 65535 it
	// is an unknown type the core ignores.
	assert.equal(wasm.lk_wasm_init(), 1, 'wasm init carves the static arena');
	wasm.lk_wasm_event(65537, 12, 0, 0);
	wasm.lk_wasm_tick();
	assert.equal(readMotionPos(), 0, 'type=65537 must not wrap into ROTATE');
});

function missingTool(name) {
	try {
		execFileSync(name, ['--version'], { stdio: 'ignore' });
		return false;
	} catch {
		return true;
	}
}

const nativeMissing = missingTool('cmake') || missingTool('clang');

// The renderer is a PINNED submodule (third_party/kin-engines): both
// runners build out of this repo's single superbuild. The colour runner
// target lives in the gfx-build subdirectory (build/gfx-build/). Its target
// name follows the renderer's own rename (gyrfalcon 0.2.0: leafos-gfx →
// gyrfalcon, so `leafos-gfx-tests-color` → `gyrfalcon-color-tests`).
const COLOR_RUNNER = 'gyrfalcon-color-tests';
function buildNative(srcDir, buildDir, target) {
	execFileSync('cmake', ['-S', srcDir, '-B', buildDir, '-DCMAKE_BUILD_TYPE=Release'], {
		stdio: 'inherit'
	});
	execFileSync('cmake', ['--build', buildDir, '--target', target, '-j'], { stdio: 'inherit' });
}

function parseRunner(out, prefix) {
	const scenes = {};
	for (const line of out.split('\n')) {
		const m = line.match(
			new RegExp(`^${prefix} (\\S+) frame=(0x[0-9a-f]+) dirty_lines=(\\d+) gfx_ops=(\\d+) touched_pixels=(\\d+)$`)
		);
		if (!m) continue;
		scenes[m[1]] = {
			frame: m[2],
			dirty_lines: Number(m[3]),
			gfx_ops: Number(m[4]),
			touched_pixels: Number(m[5])
		};
	}
	return scenes;
}

if (nativeMissing) {
	const reason = 'cmake + clang are required for the direct native-vs-wasm comparison';
	if (isCI) {
		test('native-vs-wasm direct parity (CI requires the C toolchain)', () => {
			assert.fail(`${reason} — under CI=true this gate must fail, never skip (LEAFOS §8 F16)`);
		});
	} else {
		test(`native-vs-wasm direct parity (skipped: ${reason})`, { skip: reason }, () => {});
	}
} else {
	test('native-vs-wasm direct parity (same input log, byte-identical frames)', () => {
		const wasm = loadWasm(ensureModule());

		// Native core runner over the same 10 scenes.
		const leafosBuild = join(root, 'build');
		buildNative(root, leafosBuild, 'leafos-core-tests');
		const coreOut = execFileSync(join(leafosBuild, 'leafos-core-tests'), { encoding: 'utf8' });
		const nativeCore = parseRunner(coreOut, 'SCENE');
		assert.equal(Object.keys(nativeCore).length, 10, 'native core runner must emit all 10 scenes');

		for (const name of Object.keys(nativeCore)) {
			if (CD_CONFIGS[name]) {
				runCD(wasm, name);
				assert.equal(wasmHash(wasm), nativeCore[name].frame, `${name}: wasm hash == native hash`);
				const stats = wasmStats(wasm);
				for (const key of ['dirty_lines', 'gfx_ops', 'touched_pixels']) {
					assert.equal(stats[key], nativeCore[name][key], `${name}: wasm ${key} == native ${key}`);
				}
				continue;
			}
			if (name === 'save_roundtrip') {
				const { h2 } = runSaveRoundtrip(wasm);
				assert.equal(h2, nativeCore[name].frame, 'save_roundtrip: wasm hash == native hash');
				const sstats = wasmStats(wasm);
				for (const key of ['dirty_lines', 'gfx_ops', 'touched_pixels']) {
					assert.equal(sstats[key], nativeCore[name][key], `save_roundtrip: wasm ${key} == native ${key}`);
				}
				continue;
			}
			runLog(wasm, CORE_LOGS[name]);
			assert.equal(wasmHash(wasm), nativeCore[name].frame, `${name}: wasm hash == native hash`);
			const stats = wasmStats(wasm);
			for (const key of ['dirty_lines', 'gfx_ops', 'touched_pixels']) {
				assert.equal(stats[key], nativeCore[name][key], `${name}: wasm ${key} == native ${key}`);
			}
		}

		// Native colour runner over the same 5 committed scenes (superbuild
		// target — the binary lands in build/gfx-build/). The renderer emits its
		// OWN scene list, which may be longer than this repo pins: gyrfalcon 0.2.0
		// ships 11 where 0.1.1 shipped 5. Extra scenes are the renderer's
		// contract, not leafos's, so require the five committed anchors to be
		// PRESENT and compare exactly those — no hash is invented or re-based
		// here, and a vanished anchor fails.
		buildNative(root, leafosBuild, COLOR_RUNNER);
		const colorOut = execFileSync(join(leafosBuild, 'gfx-build', COLOR_RUNNER), {
			encoding: 'utf8'
		});
		const nativeColor = parseRunner(colorOut, 'CSCENE');
		assert.ok(
			Object.keys(nativeColor).length >= COLOR_NAMES.length,
			`native colour runner must emit at least the ${COLOR_NAMES.length} committed scenes, got ${Object.keys(nativeColor).length}`
		);
		for (const name of COLOR_NAMES) {
			assert.ok(nativeColor[name], `${name}: native colour runner emits the committed scene`);
		}

		for (let i = 0; i < COLOR_NAMES.length; i++) {
			const name = COLOR_NAMES[i];
			assert.equal(wasm.lk_wasm_init(), 1, 'wasm init carves the static arena');
			assert.equal(wasm.lk_wasm_color_scene(i), 0, `${name}: colour scene renders`);
			assert.equal(wasmHash(wasm), nativeColor[name].frame, `${name}: wasm hash == native hash`);
			const stats = wasmStats(wasm);
			for (const key of ['dirty_lines', 'gfx_ops', 'touched_pixels']) {
				assert.equal(stats[key], nativeColor[name][key], `${name}: wasm ${key} == native ${key}`);
			}
		}
	});

	test('parity has teeth: a perturbed native build breaks CD parity (negative control)', () => {
		// LK_CD_PERTURB=1 shifts the Bruton input 1nm in c_cd_disc (a
		// deliberately different rounding in ONE build). If the parity
		// comparison passed vacuously (e.g. comparing a buffer to itself,
		// or hashing zeros), this test would fail to detect the change.
		// It must show: perturbed native != normal native on the CD
		// scenes, while the 8 event-log scenes stay identical (the hook
		// touches only the CD pixel path).
		const leafosBuild = join(root, 'build');
		buildNative(root, leafosBuild, 'leafos-core-tests');
		const runnerBin = join(leafosBuild, 'leafos-core-tests');
		const normalOut = execFileSync(runnerBin, { encoding: 'utf8' });
		const perturbedOut = execFileSync(runnerBin, {
			encoding: 'utf8',
			env: { ...process.env, LK_CD_PERTURB: '1' }
		});
		const normal = parseRunner(normalOut, 'SCENE');
		const perturbed = parseRunner(perturbedOut, 'SCENE');
		assert.equal(Object.keys(perturbed).length, 10, 'perturbed runner must emit all 10 scenes');
		// WHICH SCENES THE CD PERTURBATION CAN REACH. Since the medallion flip
		// the resting PLAYING face never calls lk_cd_draw, so `nowplay` (no
		// cover, no hold) is perturb-INVARIANT; `cd_hover` / `cd_spin` hold the
		// fast-forward quadrant before idling, so the plate is showing and both
		// stay perturb-sensitive by construction. Listing exactly those two is
		// the honest classification, not a loosened assertion.
		const CD_PERTURBED = new Set([...Object.keys(CD_CONFIGS)]);
		let cdDiffers = 0;
		for (const name of Object.keys(normal)) {
			if (CD_PERTURBED.has(name)) {
				assert.notEqual(
					perturbed[name].frame,
					normal[name].frame,
					`${name}: perturbed build must differ (parity gate has teeth)`
				);
				cdDiffers++;
			} else {
				assert.equal(
					perturbed[name].frame,
					normal[name].frame,
					`${name}: non-CD scenes must be perturb-invariant`
				);
			}
		}
		assert.equal(cdDiffers, 2, 'cd_hover and cd_spin must differ under perturbation');

		// And the wasm module (built hook-off) still matches NORMAL native
		// on the CD scenes — the negative control breaks parity exactly
		// where the rounding changed, nowhere else.
		const wasm = loadWasm(ensureModule());
		for (const name of Object.keys(CD_CONFIGS)) {
			runCD(wasm, name);
			assert.equal(wasmHash(wasm), normal[name].frame, `${name}: wasm == normal native`);
			assert.notEqual(
				wasmHash(wasm),
				perturbed[name].frame,
				`${name}: wasm != perturbed native`
			);
		}
	});
}
