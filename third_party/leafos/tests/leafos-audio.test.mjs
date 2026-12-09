import assert from 'node:assert/strict';
import test from 'node:test';
import { execFileSync } from 'node:child_process';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { missingTool, root } from './harness.mjs';
import { buildDir, PACK_FIXTURE, PACK_RELEASES, rasterBin, runnerBin, wasmArtifact } from './leafos_env.mjs';

// ── THE CURRENT RECORD'S AUDIO (v0.12.3), on the PUBLISHED module ───────────
//
// The page has to turn "what is playing" into `audio/<sha256>.mp3`, and the only
// place that fact lives is the pack's AUDIO frame. Deriving it in TypeScript
// would be a second pack parser in a consumer — the duplicated authority this
// workspace keeps deleting — so the core answers and this gate proves the
// answer reaches the BROWSER PATH end to end: the export exists on the published
// bytes, the pack mounts at lk_wasm_heap_base(), a release loads into the
// transport, and the id it reads is the fixture's real content address.
//
// TWO ANSWERS THAT MUST NOT BE CONFLATED: -1 is "no descriptor" (no mount, no
// current entry, no matching record, no AUDIO frame) and 0 is "the record
// declares its audio while the bytes are not provisioned" — a playback refusal a
// page must show, never silence. The asset id is a u32 content address, so
// 0xB4CB8D14 arrives through an int32 export NEGATIVE; `>>> 0` is how the page
// and this gate read it.
const AUDIO_ASSET_RELEASE0 = 0xb4cb8d14; // sha256 b4cb8d14… of the MP3 on release 0
test('wasm audio: lk_wasm_audio_asset is exported and reads the fixture\'s real id', () => {
	const mod = new WebAssembly.Module(readFileSync(wasmArtifact));
	const wasm = new WebAssembly.Instance(mod, {}).exports;
	const pack = readFileSync(PACK_FIXTURE);
	assert.equal(typeof wasm.lk_wasm_audio_asset, 'function', 'lk_wasm_audio_asset is EXPORTED');
	assert.equal(wasm.lk_wasm_init(), 1, 'wasm init carves the static arena');
	assert.equal(wasm.lk_wasm_audio_asset(), -1, 'no mount: no descriptor (-1, not 0)');

	// Bind the pack bytes at the first byte past core state, exactly as a page does.
	const base = wasm.lk_wasm_heap_base();
	const need = base + pack.length + 64;
	if (need > wasm.memory.buffer.byteLength) {
		wasm.memory.grow(Math.ceil((need - wasm.memory.buffer.byteLength) / 65536));
	}
	new Uint8Array(wasm.memory.buffer).set(pack, base);
	assert.equal(wasm.lk_wasm_pack_bind(base, pack.length), 0, 'the pack mounts');

	// The mount loads the current release into the transport queue, so the
	// descriptor is available without a tick — but the page ticks, so prove it
	// survives one.
	wasm.lk_wasm_tick();
	const asset = wasm.lk_wasm_audio_asset();
	assert.notEqual(asset, -1, 'the transport\'s record HAS a descriptor');
	assert.notEqual(asset >>> 0, 0, 'and a NON-ZERO asset id (the fixture\'s audio is real)');
	assert.equal(asset >>> 0, AUDIO_ASSET_RELEASE0, 'the id is release 0\'s real MP3 content address');

	// It follows the transport: release 0's record is the one the mount loaded,
	// and the export answers THAT entry (the native gate
	// tests/test_audio_desc.c walks the release move, where a cursor can be set).
	assert.equal(wasm.lk_wasm_pack_release(0, 4), 1, 'release 0 is the current release');
	assert.notEqual(wasm.lk_wasm_pack_release(1, 4), 1, 'and release 1 is not (a different song, not this id)');

	// Unmount: back to "no descriptor", byte for byte the unmounted module.
	wasm.lk_wasm_pack_clear();
	assert.equal(wasm.lk_wasm_audio_asset(), -1, 'a cleared pack has no descriptor');
});

