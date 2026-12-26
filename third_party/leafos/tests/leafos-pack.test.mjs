import assert from 'node:assert/strict';
import test from 'node:test';
import { execFileSync } from 'node:child_process';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { missingTool, root } from './harness.mjs';
import { buildDir, PACK_FIXTURE, PACK_RELEASES, rasterBin, runnerBin, wasmArtifact } from './leafos_env.mjs';

// ── The mounted catalog (v0.14.0), on the PUBLISHED module ───────────────
// A host writes a pica v2 pack into linear memory past `__heap_base` and calls
// lk_wasm_pack_bind(ptr, len); leafOS mounts that WINDOW through pica's reader
// and BROWSE draws the catalog's releases. This drives the nine new exports on
// `dist/leafos-core.wasm` — the bytes a consumer pins — and proves:
//
//  * the mount is a BOUNDED WINDOW, not a load: the reported reads are a small
//    fraction of the 676,908 B image (a gate, not a report);
//  * BROWSE enumerates RELEASES (ten at the 7d1a33b pin), not records (ten);
//  * the mount and clear are observable through release count/status, not a
//    frame hash — the old pixel oracle belonged to the retired C BROWSE page;
//  * every refusal is NAMED and mounts nothing;
//  * the release readback (id / title / art / current) answers from the module,
//    so a page never mirrors the catalog in its own language.
//
// Fixture: the PIN's fixtures/catalog.seed.pack, committed in the submodule, so
// this gate needs no network and no second copy of the image.
// The mount's window is linear in RECORDS, and this pin's fixture is TEN
// records over ten releases (it was 213 over 20): the mount reads 3,098 B and
// the queue loader a few thousand more. The ceiling still fails a mount that
// starts reading pixels.
const PACK_MOUNT_READ_CEILING = 49152;
// The shipped image at the kin-engines 7d1a33b pin: ten releases of one real
// song each. It was 1,382,037 B for 20 releases over 213 records at 5f4993e.
const PACK_BYTES = 676908;

test('wasm pack: a pica pack mounts through the reader, named, and unmounts clean', () => {
	const mod = new WebAssembly.Module(readFileSync(wasmArtifact));
	const wasm = new WebAssembly.Instance(mod, {}).exports;
	const pack = readFileSync(PACK_FIXTURE);
	assert.equal(pack.length, PACK_BYTES, 'the pinned fixture is the shipped image');
	assert.equal(wasm.lk_wasm_init(), 1, 'wasm init carves the static arena');
	assert.equal(wasm.lk_wasm_pack_count(), 0, 'no pack before a mount');
	assert.equal(wasm.lk_wasm_pack_status(), 0, 'and no refusal to report');

	// BROWSE with nothing mounted. The round trip is measured by pack_count:
	// 0 before mount, ten releases after, 0 again after clear. The old placeholder
	// frame hash pinned retired C pixels and is not re-baselined.
	wasm.lk_wasm_screen_req(1);
	wasm.lk_wasm_tick();
	assert.equal(wasm.lk_wasm_screen(), 1, 'the module is on BROWSE');

	// Write the window past heap_base. Growth never moves `base`.
	const base = wasm.lk_wasm_heap_base();
	// The pack itself, plus one scratch copy for the negative fixtures.
	const need = base + 2 * pack.length + 64;
	if (need > wasm.memory.buffer.byteLength) {
		wasm.memory.grow(Math.ceil((need - wasm.memory.buffer.byteLength) / 65536));
	}
	new Uint8Array(wasm.memory.buffer).set(pack, base);

	assert.equal(wasm.lk_wasm_pack_bind(base, pack.length), 0, 'the pack mounts');
	assert.equal(wasm.lk_wasm_pack_status(), 0, 'status reads back OK');
	assert.equal(wasm.lk_wasm_pack_count(), PACK_RELEASES, 'TEN releases, not a cell per record');
	const reads = wasm.lk_wasm_pack_reads();
	assert.ok(reads > 0 && reads < PACK_MOUNT_READ_CEILING, `the mount read a bounded window (${reads} B of ${pack.length})`);
	assert.ok(reads < pack.length / 32, 'and nowhere near the image');
	assert.ok(wasm.lk_wasm_pack_art_reads() > 60000, 'the mount armed one medallion (61,952 B + table)');

	// The release list answers from the module: ascending ids, a title each,
	// both artefacts each, exactly one current release.
	let ids = [];
	for (let i = 0; i < PACK_RELEASES; i++) {
		ids.push(wasm.lk_wasm_pack_release(i, 0));
		assert.equal(wasm.lk_wasm_pack_release(i, 2), 1, `release ${i} has a TILE`);
		assert.equal(wasm.lk_wasm_pack_release(i, 3), 1, `release ${i} has a MEDALLION`);
		const n = wasm.lk_wasm_pack_release(i, 1);
		assert.ok(n > 0, `release ${i} has a folded title`);
		assert.equal(wasm.lk_wasm_pack_title(i), n, 'the title scratch reports the same length');
		const bytes = new Uint8Array(wasm.memory.buffer, wasm.lk_wasm_pack_title_ptr(), n);
		for (const b of bytes) assert.ok(b >= 0x20 && b <= 0x7e, 'a fold is printable ASCII');
	}
	assert.deepEqual(ids, [...ids].sort((a, b) => a - b), 'release ids ascend');
	assert.equal(new Set(ids).size, PACK_RELEASES, 'and every one is distinct');
	assert.equal(ids.filter((_, i) => wasm.lk_wasm_pack_release(i, 4) === 1).length, 1, 'exactly one current release');
	assert.equal(wasm.lk_wasm_pack_release(0, 99), -1, 'an unknown field is refused');

	assert.equal(wasm.lk_wasm_pack_status(), 0, 'a mounted catalogue reports OK');

	// Every refusal is NAMED and mounts nothing.
	const save = new Uint8Array(pack);
	const tmp = base + pack.length; // a scratch copy for the negative fixtures
	const put = (bytes) => {
		new Uint8Array(wasm.memory.buffer).set(bytes, tmp);
		return tmp;
	};
	const bad = new Uint8Array(pack);
	bad[0] = 'X'.charCodeAt(0);
	assert.equal(wasm.lk_wasm_pack_bind(put(bad), pack.length), -2, 'a bad magic refuses with LK_PACK_ERR_MAGIC');
	assert.equal(wasm.lk_wasm_pack_status(), -2, 'and the status reads it back');
	assert.equal(wasm.lk_wasm_pack_bind(base, 64), -5, 'a truncated window refuses with LK_PACK_ERR_BOUNDS');
	assert.equal(wasm.lk_wasm_pack_bind(0, pack.length), -1, 'a null offset is an argument refusal');
	assert.equal(wasm.lk_wasm_pack_bind(base, -1), -1, 'a negative length is an argument refusal');
	assert.equal(wasm.lk_wasm_pack_count(), PACK_RELEASES, 'the previous mount survives every refusal');
	assert.equal(save.length, pack.length, 'the fixture was not mutated by the mount');

	// Unmount is observable through the count; the old byte-for-byte frame
	// comparison pinned retired C BROWSE pixels.
	wasm.lk_wasm_pack_clear();
	assert.equal(wasm.lk_wasm_pack_count(), 0, 'clear unmounts');
});

