import assert from 'node:assert/strict';
import test from 'node:test';
import { execFileSync } from 'node:child_process';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { missingTool, root } from './harness.mjs';
import { buildDir, PACK_FIXTURE, PACK_RELEASES, rasterBin, runnerBin, wasmArtifact } from './leafos_env.mjs';

// ── THE USER IMAGE (v0.15.0): a SECOND image, on the PUBLISHED module ─────
//
// LIKED, the eight playlists and the sixty-four history sessions are user
// state, and user state is NOT the 46-byte LK01 settings blob: it is its own
// versioned, crc'd image (LU01, 4814 B — include/leafos/leafos_user.h) over a
// caller buffer, driven through the module's own user scratch. This gate pins
// what would be invisible from outside if it broke:
//
//   1. THE TWO IMAGES STAY TWO. lk_wasm_blob/blob_len keep answering for the
//      46-byte settings blob (a 64-byte scratch) and NOTHING the user model does
//      moves a byte of it — a page that already persists settings keeps working
//      unchanged while it learns a second slot.
//   2. A SAVE -> LOAD ROUND TRIP CARRIES THE MODEL ACROSS A RE-INIT. The bytes
//      are read out of the module, the module is re-inited (fresh arena, empty
//      image), the same bytes go back in, and the like / playlist / history
//      read back identically.
//   3. A REFUSED LOAD WRITES NOTHING. A flipped payload byte is
//      LK_USER_ERR_CRC, and the image re-saves byte-identical afterwards.
//   4. NO UI YET: filling the image moves no frame byte (the C-page frame
//      goldens were retired, not re-baselined, with nothing to re-measure).
//
// The epoch is smoke-tested through its u32 SATURATION on the high word, and the
// session gap is closed on the HOST clock (a reading 1800 s past the last
// advance) rather than by spinning 108000 ticks in a browser test — the tick-gap
// path itself, the ANCHORING of a session that opened with no host time, and the
// wait-what-end-is-recorded cases are proven in tests/test_user_image.c, where
// the core's tick index can be advanced directly.
test('wasm user image: LU01 round-trips in its own slot and the LK01 blob never moves', () => {
	const mod = new WebAssembly.Module(readFileSync(wasmArtifact));
	const wasm = new WebAssembly.Instance(mod, {}).exports;
	const hash = () => {
		const lo = BigInt(wasm.lk_wasm_hash_lo() >>> 0);
		const hi = BigInt(wasm.lk_wasm_hash_hi() >>> 0);
		return '0x' + ((hi << 32n) | lo).toString(16).padStart(16, '0');
	};
	const IMAGE_BYTES = 4814;
	const SESSION_GAP_S = 1800;

	assert.equal(wasm.lk_wasm_init(), 1, 'wasm init carves the static arena');
	// The exports exist and agree on the shape (a stale module would be missing
	// them — the ABI gate catches that class, this gate says what it means).
	assert.equal(wasm.lk_wasm_user_size(), IMAGE_BYTES, 'the user image is 4814 B');
	assert.equal(wasm.lk_wasm_time_known(), 0, 'no host clock yet');
	assert.equal(wasm.lk_wasm_history_count(), 0, 'and nothing recorded');
	assert.equal(wasm.lk_wasm_playlist_count(), 0, 'and no playlists');

	// Baseline the SETTINGS image and the frame before any user state exists.
	wasm.lk_wasm_tick();
	const frame0 = hash();
	assert.equal(wasm.lk_wasm_save(), 46, 'the settings blob is still 46 bytes');
	assert.equal(wasm.lk_wasm_blob_len(), 64, 'through a 64-byte scratch');
	const settings0 = new Uint8Array(
		new Uint8Array(wasm.memory.buffer, wasm.lk_wasm_blob(), 46)
	).slice();
	assert.equal(String.fromCharCode(...settings0.slice(0, 4)), 'LK01', 'the settings blob is LK01');

	// ── Fill the user image through the MODEL (no UI involved) ────────────
	assert.equal(wasm.lk_wasm_user_save(), IMAGE_BYTES, 'an empty image still saves');
	assert.equal(
		String.fromCharCode(...new Uint8Array(wasm.memory.buffer, wasm.lk_wasm_user_blob(), 4)),
		'LU01',
		'and it starts LU01 — two images, two magics'
	);
	assert.equal(wasm.lk_wasm_time_set(1700000000, 0), 0, 'the host clock is set');
	assert.equal(wasm.lk_wasm_time_known(), 1, 'and the core knows it');
	assert.equal(wasm.lk_wasm_time_lo() >>> 0, 1700000000, 'and reads it back');
	assert.equal(
		wasm.lk_wasm_time_set(100, 0),
		-11,
		'a BACKWARDS reading is LK_USER_ERR_STALE (it reorders no history)'
	);
	assert.equal(wasm.lk_wasm_time_lo() >>> 0, 1700000000, 'and the clock did not move');
	assert.equal(
		wasm.lk_wasm_time_set(-1, 1),
		0,
		'a clock past u32 SATURATES on the high word rather than wrapping'
	);
	assert.equal(wasm.lk_wasm_time_lo() >>> 0, 0xffffffff, 'to the latest second a u32 carries');
	// ...and come back to a usable reading for the session below (the model
	// refuses backwards reads, so this one is later, which it is: 2^32-1 > now).
	wasm.lk_wasm_init(); // fresh core: the saturated clock is a dead end by design
	// Set a usable reading FIRST so the session below opens TIMED: an untimed
	// session is ended by the host clock too, but only after a reading ANCHORS it
	// (leafos_user.h, "THE SESSION BOUNDARY") — that path is driven in
	// tests/test_user_image.c (`session-gap-untimed-host-clock-open`), where both
	// the anchoring reading and the boundary can be issued directly.
	assert.equal(wasm.lk_wasm_time_set(1700000000, 0), 0, 'a fresh reading on a fresh core');

	assert.equal(wasm.lk_wasm_liked_toggle(3), 0, 'a like lands');
	assert.equal(wasm.lk_wasm_liked(3), 1, 'and reads back');
	assert.equal(wasm.lk_wasm_liked_toggle(256), -4, 'record 256 refuses (the bound is 256)');
	assert.equal(wasm.lk_wasm_liked(256), 0, 'and nothing outside it reads');

	// A playlist name, written into linear memory past heap_base.
	const name = new TextEncoder().encode('MIX');
	const base = wasm.lk_wasm_heap_base();
	if (base + 64 > wasm.memory.buffer.byteLength) {
		wasm.memory.grow(1);
	}
	new Uint8Array(wasm.memory.buffer).set(name, base);
	assert.equal(wasm.lk_wasm_playlist_create(base, name.length), 0, 'a playlist lands in slot 0');
	assert.equal(wasm.lk_wasm_playlist_create(base, name.length), -5, 'the same name refuses DUP');
	assert.equal(wasm.lk_wasm_playlist_count(), 1, 'one live playlist');
	assert.equal(wasm.lk_wasm_playlist_append(0, 42, 3), 0, 'entry A');
	assert.equal(wasm.lk_wasm_playlist_append(0, 42, 1), 0, 'entry B');
	assert.equal(wasm.lk_wasm_playlist_append(0, 43, 70000), -4, 'a track number past 65535 refuses');
	assert.equal(wasm.lk_wasm_playlist_len(0), 2, 'two entries');
	assert.equal(wasm.lk_wasm_playlist_len(1), -6, 'a free slot refuses EMPTY');

	// A session: one advance, then a host reading 30 minutes on closes it.
	assert.equal(wasm.lk_wasm_history_count(), 0, 'an open session is not history');
	assert.equal(wasm.lk_wasm_playback_advance(42, 1), 0, 'playback advances');
	assert.equal(wasm.lk_wasm_history_count(), 0, 'still open');
	assert.equal(wasm.lk_wasm_time_set(1700000000 + SESSION_GAP_S - 1, 0), 0, '1799 s on: still open');
	assert.equal(wasm.lk_wasm_history_count(), 0, 'the boundary is 1800, not 1799');
	assert.equal(wasm.lk_wasm_time_set(1700000000 + SESSION_GAP_S, 0), 0, '1800 s on');
	assert.equal(wasm.lk_wasm_history_count(), 1, 'closes the session');
	assert.equal(wasm.lk_wasm_history_field(0, 6), 0, 'recorded as TIMED');
	assert.equal(wasm.lk_wasm_history_field(0, 0) >>> 0, 1700000000, 'with the host start');
	assert.equal(
		wasm.lk_wasm_history_field(0, 1) >>> 0,
		1700000000 + SESSION_GAP_S,
		'and the rule applied at the last advance'
	);
	assert.equal(wasm.lk_wasm_history_field(0, 2), 42, 'and the release it opened on');
	assert.equal(wasm.lk_wasm_history_field(0, 99), -1, 'an unknown field is refused');

	// NO UI: the frame has not moved for any of it.
	wasm.lk_wasm_tick();
	const frameWithUser = hash();
	assert.equal(frameWithUser, frame0, 'filling the user image moves NO frame byte (there is no UI yet)');

	// THE SETTINGS BLOB IS NOT TOUCHED BY ANY OF IT.
	assert.equal(wasm.lk_wasm_save(), 46, 'the settings blob is still 46 bytes');
	const settings1 = new Uint8Array(
		new Uint8Array(wasm.memory.buffer, wasm.lk_wasm_blob(), 46)
	).slice();
	assert.deepEqual(settings1, settings0, 'and byte-identical: user state does not enter LK01');

	// ── Save the user image OUT, re-init, load it back IN ─────────────────
	assert.equal(wasm.lk_wasm_user_save(), IMAGE_BYTES, 'the user image saves');
	const saved = new Uint8Array(
		new Uint8Array(wasm.memory.buffer, wasm.lk_wasm_user_blob(), IMAGE_BYTES)
	).slice();
	assert.equal(String.fromCharCode(...saved.slice(0, 4)), 'LU01', 'the image starts LU01');
	assert.equal(saved[0], 'L'.charCodeAt(0), 'and the magic is its own');

	assert.equal(wasm.lk_wasm_init(), 1, 'a re-init carves a fresh, EMPTY image');
	wasm.lk_wasm_tick();
	assert.equal(hash(), frame0, 'and redraws the committed frame');
	assert.equal(wasm.lk_wasm_playlist_count(), 0, 'no playlists');
	assert.equal(wasm.lk_wasm_history_count(), 0, 'no history');
	assert.equal(wasm.lk_wasm_liked(3), 0, 'no likes');
	assert.equal(wasm.lk_wasm_time_known(), 0, 'and no host clock (the clock is LIVE state, not persisted)');

	new Uint8Array(wasm.memory.buffer).set(saved, wasm.lk_wasm_user_blob());
	assert.equal(wasm.lk_wasm_user_load(IMAGE_BYTES), 0, 'the image loads into the fresh core');
	assert.equal(wasm.lk_wasm_playlist_count(), 1, 'the playlist is back');
	assert.equal(wasm.lk_wasm_playlist_len(0), 2, 'with both its entries');
	assert.equal(wasm.lk_wasm_liked(3), 1, 'the like is back');
	assert.equal(wasm.lk_wasm_history_count(), 1, 'the session is back');
	assert.equal(wasm.lk_wasm_history_field(0, 6), 0, 'still TIMED');
	assert.equal(wasm.lk_wasm_history_field(0, 2), 42, 'and still the same release');

	// A REFUSED LOAD WRITES NOTHING: flip one payload byte, keep the header.
	const before = new Uint8Array(wasm.memory.buffer, wasm.lk_wasm_user_blob(), IMAGE_BYTES).slice();
	assert.equal(wasm.lk_wasm_user_load(IMAGE_BYTES - 1), -10, 'one byte short refuses LENGTH');
	assert.equal(wasm.lk_wasm_user_load(IMAGE_BYTES + 1), -1, 'a length past the scratch refuses ARG');
	const corrupt = new Uint8Array(saved);
	corrupt[14] ^= 0x01;
	new Uint8Array(wasm.memory.buffer).set(corrupt, wasm.lk_wasm_user_blob());
	assert.equal(wasm.lk_wasm_user_load(IMAGE_BYTES), -9, 'a flipped payload byte refuses CRC');
	assert.equal(wasm.lk_wasm_playlist_len(0), 2, 'the model is unchanged by the refusal');
	assert.equal(wasm.lk_wasm_history_count(), 1, 'and still has its session');
	assert.equal(wasm.lk_wasm_user_save(), IMAGE_BYTES, 'the image re-saves');
	assert.deepEqual(
		new Uint8Array(wasm.memory.buffer, wasm.lk_wasm_user_blob(), IMAGE_BYTES),
		before,
		'and is byte-identical to before the refusal'
	);
	wasm.lk_wasm_tick();
	assert.equal(hash(), frame0, 'and no frame byte moved (a refusal draws nothing)');

	// An UNTIMED session is the honest answer when no host time ever arrived.
	assert.equal(wasm.lk_wasm_init(), 1, 'a fresh core, no host clock');
	assert.equal(wasm.lk_wasm_playback_advance(7, 1), 0, 'playback advances');
	assert.equal(wasm.lk_wasm_history_count(), 0, 'nothing recorded yet (the session is open)');
	assert.equal(wasm.lk_wasm_user_save(), IMAGE_BYTES, 'the image saves');
	const untimedImage = new Uint8Array(
		new Uint8Array(wasm.memory.buffer, wasm.lk_wasm_user_blob(), IMAGE_BYTES)
	).slice();
	// The history region is ZERO — no session is stamped with a guessed epoch.
	const histStart = 10 + 3264; // head 10 + the history region's offset
	for (let i = 0; i < 64 * 24; i++) {
		assert.equal(untimedImage[histStart + i], 0, `no history bytes are invented (${i})`);
	}

	// ── THE TWO LIST SCREENS (v0.16.0) ────────────────────────────────────
	// The page draws PLAYLIST and HISTORY from the SAME rows the device does
	// (leafos_core.h "The two LIST screens"), so these entries are the screen's
	// own verbs and cursor — never a second model. A label or a stamp is BYTES
	// through lk_wasm_list_text, and a negative return is a STATUS, not a length.
	assert.equal(wasm.lk_wasm_init(), 1, 'a fresh core for the list screens');
	assert.equal(wasm.lk_wasm_playlist_rows(), 2, 'an empty image is LIKED + NEW');
	assert.equal(wasm.lk_wasm_playlist_open_slot(), -1, 'the EDIT pane starts closed');
	assert.equal(wasm.lk_wasm_playlist_cursor(), 0, 'the cursor starts on LIKED');
	assert.equal(wasm.lk_wasm_playlist_step(9), 1, 'stepping clamps at the last row');
	assert.equal(wasm.lk_wasm_playlist_step(-9), 0, 'and clamps back at the first');
	assert.equal(wasm.lk_wasm_playlist_tap(1), 0, 'NEW makes a playlist and opens it');
	assert.equal(wasm.lk_wasm_playlist_open_slot(), 0, 'the pane opened on slot 0');
	assert.equal(wasm.lk_wasm_playlist_edit_rows(), 3, 'an empty playlist is PLAY + ADD + CLOSE');
	// PLAY is the LOAD row and the transport's queue is reachable now
	// (lk_transport_queue). This playlist is EMPTY, so the refusal is -6 EMPTY,
	// not -12 NO_QUEUE: the queue exists, the playlist has nothing to put in it.
	assert.equal(wasm.lk_wasm_playlist_tap(0), -6, 'PLAY refuses an EMPTY playlist');
	assert.equal(wasm.lk_wasm_playlist_open_slot(), 0, 'and the refusal left the pane alone');
	assert.equal(wasm.lk_wasm_playlist_tap(1), -6, 'ADD with no transport entry refuses EMPTY');
	assert.equal(wasm.lk_wasm_playlist_tap(2), 0, 'CLOSE returns to the list');
	assert.equal(wasm.lk_wasm_playlist_open_slot(), -1, 'the pane is closed again');
	{
		const n = wasm.lk_wasm_playlist_row_label(1);
		assert.equal(n, 5, 'a row label is its byte count ("MIX 1")');
		assert.equal(
			String.fromCharCode(
				...new Uint8Array(wasm.memory.buffer, wasm.lk_wasm_list_text(), n)
			),
			'MIX 1',
			'and the bytes are the generated name'
		);
	}
	assert.equal(wasm.lk_wasm_playlist_row_len(1), 0, 'the new playlist has no entries');
	assert.equal(wasm.lk_wasm_playlist_row_len(0), 0, 'LIKED has no likes');
	assert.equal(wasm.lk_wasm_liked_count(), 0, 'and lk_wasm_liked_count agrees');

	// HISTORY: the stamp is a DATE for a timed session and the literal UNTIMED
	// for one that opened before any host clock — never "00:00".
	assert.equal(wasm.lk_wasm_init(), 1, 'a fresh core for HISTORY');
	assert.equal(wasm.lk_wasm_history_rows(), 0, 'no sessions');
	assert.equal(wasm.lk_wasm_time_set(1700000000, 0), 0, 'the host clock is set');
	assert.equal(wasm.lk_wasm_playback_advance(9, 2), 0, 'a session opens');
	assert.equal(wasm.lk_wasm_time_set(1700000000 + SESSION_GAP_S, 0), 0, 'and closes 30 min on');
	assert.equal(wasm.lk_wasm_history_rows(), 1, 'one row');
	{
		const n = wasm.lk_wasm_history_stamp(0);
		assert.equal(n, 16, 'a timed stamp is 16 bytes');
		assert.equal(
			String.fromCharCode(
				...new Uint8Array(wasm.memory.buffer, wasm.lk_wasm_list_text(), n)
			),
			'2023-11-14 22:13',
			'and it is a civil UTC date'
		);
	}
	assert.equal(wasm.lk_wasm_history_tap(0), 0, 'a tap selects a row');
	assert.equal(wasm.lk_wasm_history_cursor(), 0, 'and the cursor follows it');
	assert.equal(wasm.lk_wasm_history_step(5), 0, 'stepping past the end clamps');
	assert.equal(wasm.lk_wasm_history_stamp(1), -4, 'an index past the list refuses RANGE');

	// UNTIMED: a session that opened with no clock and is closed by a reading
	// still records untimed (the reading ANCHORS the boundary, it does not make
	// the session timed — leafos_user.h).
	assert.equal(wasm.lk_wasm_init(), 1, 'a fresh core, no host clock');
	assert.equal(wasm.lk_wasm_playback_advance(7, 1), 0, 'a session opens untimed');
	assert.equal(wasm.lk_wasm_time_set(1700000000, 0), 0, 'the first reading anchors it');
	assert.equal(wasm.lk_wasm_time_set(1700000000 + SESSION_GAP_S, 0), 0, 'a later one ends it');
	assert.equal(wasm.lk_wasm_history_rows(), 1, 'it is in the list');
	assert.equal(wasm.lk_wasm_history_field(0, 6), 1, 'recorded as UNTIMED');
	{
		const n = wasm.lk_wasm_history_stamp(0);
		assert.equal(n, 7, 'the UNTIMED stamp is 7 bytes');
		assert.equal(
			String.fromCharCode(
				...new Uint8Array(wasm.memory.buffer, wasm.lk_wasm_list_text(), n)
			),
			'UNTIMED',
			'and it says UNTIMED, not 00:00'
		);
	}
});

