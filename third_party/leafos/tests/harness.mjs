// harness.mjs — the one JS test harness.
//
// Every node gate in tests/ used to recompute the repository root (two
// idioms), re-detect a missing tool, and re-implement the frame CRC. This
// module is the single definition, so a gate imports it and keeps only what is
// genuinely its own.
//
// It is not a *.test.mjs file, so `node --test tests/*.test.mjs` never runs it
// (tests/history_fixture.mjs is the same shape).
import { spawnSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';

// The repository root, from this file's own URL. It keeps the trailing
// separator fileURLToPath gives a directory URL: every consumer joins it with
// path.join / path.resolve, which normalise it away.
export const root = fileURLToPath(new URL('..', import.meta.url));

// True when `name` is not a runnable tool. `--version` is the probe every
// caller used; a spawn error and a non-zero status both mean missing.
export function missingTool(name) {
	const r = spawnSync(name, ['--version'], { stdio: 'ignore' });
	return Boolean(r.error) || r.status !== 0;
}

// CRC-16/CCITT-FALSE over bytes[start .. start+count): init 0xFFFF,
// polynomial 0x1021, no reflection, MSB first. The pin's frame checksum
// (gyrfalcon_ops.h gfx_crc16).
//
// The three callers each had their own parameter shape; the defaults are the
// whole-buffer form, and a frame passes its own span explicitly:
//   crc16(frame, 6, frame.length - 9)
export function crc16(bytes, start = 0, count = bytes.length - start) {
	let sum = 0xffff;
	for (let i = 0; i < count; i++) {
		sum ^= bytes[start + i] << 8;
		for (let bit = 0; bit < 8; bit++) {
			sum = (sum & 0x8000) !== 0 ? ((sum << 1) ^ 0x1021) & 0xffff : (sum << 1) & 0xffff;
		}
	}
	return sum;
}
