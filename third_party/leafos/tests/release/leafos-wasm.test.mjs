// tests/release/leafos-wasm.test.mjs — D5 determinism, release-only.
//
// Two checks: one input log and tick count produce the same frame hash and
// work counters on native and wasm, and a deliberately perturbed native build
// MUST break that comparison so it cannot pass by comparing a buffer to itself.
// The numbers are differential — no frame value is written down here.
//
// Source ↔ artefact checks (byte drift, ABI surface) live in
// tests/artifact/leafos-wasm.test.mjs, a path-filtered PUSH lane. Running them
// here, after release.yml has rebuilt dist/, would compare the artefact to
// itself and enforce nothing.
//
// Neither file freezes a picture: the UI is being rebuilt around op streams,
// and a number that says "the picture looked like this in November" would
// freeze the design. D5 in docs/LEAFOS.md is the contract this file enforces.
// It lives in tests/release/ so `tests/*.test.mjs` does not pick it up: no
// native runner or pin ceremony for an ordinary UI edit. release.yml runs it
// explicitly, with LEAFOS_WASM_CLANG set by that job's compiler step.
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
const isCI = Boolean(process.env.CI);

// Event types — the lk_evtype vocabulary (leafos_core_events.h).
const EV = { ROTATE: 1, TAP: 2, LONGPRESS: 3, SWIPE: 4, TICK_HOLD: 5, WHEEL_POS: 6 };
const SWIPE_FLICK = 1;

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

const CORE_LOGS = {
	boot: idle(1),
	idle_60: idle(60),
	rotate_cw: Array.from({ length: 8 }, () => ev(EV.ROTATE, 12)),
	rotate_seam: unwrapSeq([90, 95, 2, 10, 95]).map((d) => ev(EV.ROTATE, d)),
	tap_toggle: [ev(EV.TAP, 0), ...idle(5), ev(EV.TAP, 0), ...idle(5)],
	to_library: [ev(EV.TAP, 1), ...idle(40)],
	nowplay: [ev(EV.TAP, 1), ...idle(35), ev(EV.TAP, 1), ...idle(40)]
};

const CD_CONFIGS = {
	cd_hover: { enable: 1, step: 65536, light: 8192, gain: 128, flags: 0x17, seed: 42, ticks: 10 },
	cd_spin: { enable: 1, step: 1820, light: 8192, gain: 128, flags: 0x1b, seed: 7, ticks: 30 }
};
const CD_NAMES = Object.keys(CD_CONFIGS);

function runCD(wasm, name) {
	const cd = CD_CONFIGS[name];
	assert.ok(cd, `unknown CD scene ${name}`);
	assert.equal(wasm.lk_wasm_init(), 1, 'wasm init carves the static arena');
	wasm.lk_wasm_menu_polar(0);
	assert.equal(wasm.lk_wasm_screen_req(2), 0, 'NOWPLAY requested');
	wasm.lk_wasm_cd_config(cd.enable, cd.step, cd.light, cd.gain, cd.flags, cd.seed);
	wasm.lk_wasm_event(EV.LONGPRESS, 16384, 100, 0);
	wasm.lk_wasm_tick();
	for (let i = 0; i < cd.ticks; i++) wasm.lk_wasm_tick();
}

function loadWasm(wasmPath) {
	return new WebAssembly.Instance(new WebAssembly.Module(readFileSync(wasmPath)), {}).exports;
}

function wasmHash(wasm) {
	const lo = BigInt(wasm.lk_wasm_hash_lo() >>> 0);
	const hi = BigInt(wasm.lk_wasm_hash_hi() >>> 0);
	return '0x' + ((hi << 32n) | lo).toString(16).padStart(16, '0');
}

function wasmStats(wasm) {
	return {
		dirty_lines: wasm.lk_wasm_dirty_lines(),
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

function runSaveRoundtrip(wasm) {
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
	const hash = wasmHash(wasm);

	for (let i = 0; i < 40; i++) wasm.lk_wasm_tick();
	new Uint8Array(wasm.memory.buffer).set(saved, blobOff);
	assert.equal(wasm.lk_wasm_load(len), 0, 'clean blob loads');
	return wasmHash(wasm) === hash;
}

let wasmPath = null;
let wasmFresh = false;
function ensureModule() {
	if (wasmPath) return wasmPath;
	if (existsSync(WASM_CLANG)) {
		const outDir = mkdtempSync(join(tmpdir(), 'leafos-release-wasm-'));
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
	console.log(`leafos-release-wasm: testing ${wasmFresh ? 'FRESH' : 'COMMITTED'} module ${wasmPath}`);
	return wasmPath;
}

// One differential determinism check, with a negative control.
function missingTool(name) {
	try {
		execFileSync(name, ['--version'], { stdio: 'ignore' });
		return false;
	} catch {
		return true;
	}
}

// cmake + a C compiler are enough; gcc is what the release job installs. The
// native build uses CMake's default compiler, so checking for `clang` here
// would demand a toolchain the build never asks for.
const nativeMissing = missingTool('cmake') || missingTool('gcc');
const CORE_TARGET = 'leafos-core-tests';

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
	const reason = 'cmake and a C compiler are required for the native-vs-wasm comparison';
	if (isCI) {
		test('native-vs-wasm determinism (CI requires the C toolchain)', () => {
			assert.fail(`${reason} — under CI=true this gate must fail, never skip (LEAFOS §8 F16)`);
		});
	} else {
		test(`native-vs-wasm determinism (skipped: ${reason})`, { skip: reason }, () => {});
	}
} else {
	const leafosBuild = join(root, 'build');
	// --gate vectors prints the ten SCENE lines only. The runner's default mode
	// also runs the ten known-red correctness rows and exits 1 on them — those
	// belong to the host gate, not to this differential comparison.
	const nativeRunner = (env) => {
		buildNative(root, leafosBuild, CORE_TARGET);
		return parseRunner(
			execFileSync(join(leafosBuild, CORE_TARGET), ['--gate', 'vectors'], {
				encoding: 'utf8',
				env: env ?? process.env
			}),
			'SCENE'
		);
	};

	test('native-vs-wasm determinism (same input log, byte-identical frames)', () => {
		const wasm = loadWasm(ensureModule());
		const native = nativeRunner();
		assert.equal(Object.keys(native).length, 10, 'native core runner must emit all 10 scenes');

		for (const name of Object.keys(native)) {
			if (CD_NAMES.includes(name)) {
				runCD(wasm, name);
			} else if (name === 'save_roundtrip') {
				assert.equal(runSaveRoundtrip(wasm), true, 'save/load must restore the frame');
			} else {
				runLog(wasm, CORE_LOGS[name]);
			}
			assert.equal(wasmHash(wasm), native[name].frame, `${name}: wasm hash == native hash`);
			const stats = wasmStats(wasm);
			for (const key of ['dirty_lines', 'gfx_ops', 'touched_pixels']) {
				assert.equal(stats[key], native[name][key], `${name}: wasm ${key} == native ${key}`);
			}
		}
	});

	test('determinism has teeth: a perturbed native build breaks the comparison', () => {
		// LK_CD_PERTURB=1 shifts the Bruton input 1nm in c_cd_disc (one build
		// only). If the comparison above passed vacuously this control fails.
		const normal = nativeRunner();
		const perturbed = nativeRunner({ ...process.env, LK_CD_PERTURB: '1' });
		assert.equal(Object.keys(perturbed).length, 10, 'perturbed runner must emit all 10 scenes');

		let differed = 0;
		for (const name of Object.keys(normal)) {
			if (CD_NAMES.includes(name)) {
				assert.notEqual(perturbed[name].frame, normal[name].frame, `${name}: perturbation must be visible`);
				differed++;
			} else {
				assert.equal(perturbed[name].frame, normal[name].frame, `${name}: non-CD scenes must be invariant`);
			}
		}
		assert.equal(differed, CD_NAMES.length, `${CD_NAMES.join(' and ')} must differ under perturbation`);

		const wasm = loadWasm(ensureModule());
		for (const name of CD_NAMES) {
			runCD(wasm, name);
			assert.equal(wasmHash(wasm), normal[name].frame, `${name}: wasm == normal native`);
			assert.notEqual(wasmHash(wasm), perturbed[name].frame, `${name}: wasm != perturbed native`);
		}
	});
}
