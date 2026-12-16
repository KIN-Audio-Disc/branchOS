// gen-guest-pin.mjs — derive the v4 creative guest's pin from its own bytes.
//
// Side-effect free on import (like scripts/pin-identity.mjs and UNLIKE
// scripts/publish-pin.mjs, which executes), for three reasons that are all the
// same reason — one definition, reached from every place that needs it:
//
//   · scripts/publish-pin.mjs writes dist/leafos-creative.pin.json from
//     `derive()`, beside the core pin and the host pin, in ONE command;
//   · scripts/build-creative-guest.mjs reads `memoryLimits()` to REFUSE a
//     growable module before it writes it — the same reader that decides what
//     the pin says, so the build and the manifest cannot disagree about what
//     "fixed memory" means;
//   · tests/leafos-release.test.mjs derives the manifest from the COMMITTED
//     artefact and checks the abi against tools/sketch-api.json without writing
//     a file or needing a tag to exist.
//
// ── WHAT THE GUEST PIN IS, AND WHY IT IS NOT THE CORE PIN ─────────────────
// Both describe an artefact with the same three keys — `tag`, `wasmSha256`,
// `wasmBytes` — on purpose: scripts/pin-identity.mjs's `bytesMatchPin` and
// `verifyTagTree` verify BOTH artefacts, so "does this manifest describe these
// bytes" has one answer in this tree. What differs is what a consumer needs:
//
//   the CORE exports a door surface a host calls, imports nothing, and its pin
//   carries the goldens and the host contract;
//   the GUEST IMPORTS the door surface, so its pin states the import list (the
//   23 doors it actually calls, read from the compiled module — asc tree-shakes
//   the generated façade, so the module's set is the contract, not the source),
//   the handshake `abi` from the door table, and the linear memory it was built
//   with.
//
// Nothing here is hand-written: every field is read from the module or the door
// table. A typed import list would be a second declaration of the seam, and the
// seam has exactly one (tools/sketch-api.json).
import { createHash } from 'node:crypto';
import { existsSync, readFileSync } from 'node:fs';
import { join } from 'node:path';

export const GUEST_WASM_REL = 'dist/leafos-creative.wasm';
export const OUT_REL = 'dist/leafos-creative.pin.json';
/** The door table: the ONE declaration of the handshake number, the module name,
 *  the import names and which doors are refused (AGENTS.md §3 records the
 *  kin-engines half of the same idea). */
export const API_REL = 'tools/sketch-api.json';
const REPO = 'two1zero3/leafOS';

/** The linear-memory entries of a wasm module, or null when the bytes are not a
 *  module or carry no memory section. Section id 5; an entry is
 *  `(flags, min[, max])` in LEB128, and bit 0 of the flags means a maximum is
 *  present. A null answer is a FAILURE for every caller here — a reader that
 *  found nothing must never read as a pass. */
export function memoryLimits(wasm) {
	if (wasm.length < 8 || wasm[0] !== 0x00 || wasm[1] !== 0x61 || wasm[2] !== 0x73 || wasm[3] !== 0x6d) {
		return null;
	}
	let at = 8; // magic + version
	const uleb = () => {
		let result = 0;
		let shift = 0;
		let byte;
		do {
			byte = wasm[at++];
			if (byte === undefined) return -1;
			result |= (byte & 0x7f) << shift;
			shift += 7;
		} while (byte & 0x80);
		return result >>> 0;
	};
	while (at < wasm.length) {
		const id = wasm[at++];
		const size = uleb();
		if (size === -1) return null;
		const end = at + size;
		if (end > wasm.length) return null;
		if (id === 5) {
			const limits = [];
			const count = uleb();
			if (count === -1) return null;
			for (let i = 0; i < count; i += 1) {
				const flags = wasm[at++];
				if (flags === undefined) return null;
				const min = uleb();
				const max = flags & 0x01 ? uleb() : null;
				if (min === -1 || max === -1) return null;
				limits.push({ flags, min, max });
			}
			return limits;
		}
		at = end;
	}
	return null;
}

/* The guest's manifest, from the bytes and the door table.
 *
 * It REFUSES three states rather than describing them, because a manifest that
 * records a defect is worse than a missing manifest — it looks verified:
 *   · no readable memory section, or min != max: a guest whose linear memory can
 *     GROW can be relocated by the host, invalidating every pointer into guest
 *     memory the host retained from the previous crossing (scripts/
 *     build-creative-guest.mjs states the contract; this is the check);
 *   · no door table, or an abi that is not a number: the handshake would be
 *     hand-typed, which is the drift tools/sketch-api.json exists to end;
 *   · no imports: the guest's whole contract is the door set it calls, so an
 *     empty list is a parse that failed, not a module that needs no host. */
export function derive(root, tag, { wasmPath = join(root, GUEST_WASM_REL) } = {}) {
	if (!existsSync(wasmPath)) {
		throw new Error(`the guest artefact is missing: ${wasmPath} (build it: node scripts/build-creative-guest.mjs)`);
	}
	const apiPath = join(root, API_REL);
	if (!existsSync(apiPath)) {
		throw new Error(`the door table is missing: ${API_REL}`);
	}
	const api = JSON.parse(readFileSync(apiPath, 'utf8'));
	if (typeof api.abi !== 'number' || typeof api.module !== 'string') {
		throw new Error(`${API_REL} carries no numeric abi or no module name`);
	}

	const bytes = readFileSync(wasmPath);
	const limits = memoryLimits(bytes);
	if (limits === null || limits.length !== 1) {
		throw new Error(`${GUEST_WASM_REL} has no readable memory section, so its fixed-memory contract cannot be stated`);
	}
	const [memory] = limits;
	if (memory.max === null || memory.min !== memory.max) {
		throw new Error(
			`${GUEST_WASM_REL} declares min ${memory.min} page(s), max ${memory.max ?? '(unbounded)'}: a guest that can GROW can be relocated, ` +
			'and a host holding an offset into guest memory would write to the old address'
		);
	}

	const module = new WebAssembly.Module(bytes);
	const imports = WebAssembly.Module.imports(module).map((entry) => `${entry.module}.${entry.name}`).sort();
	if (imports.length === 0) {
		throw new Error(`${GUEST_WASM_REL} imports nothing — the door set IS the contract, so an empty list is a failure`);
	}
	/* The shipped pages deliberately call the six host-projection doors in
	 * their own module: PLAYING's two reads and transport toggle, and SETTINGS'
	 * three WEBSITE-bridge ping-pong doors. They are NOT in the leafos doorway
	 * table or its ABI handshake, so they are the named exception to the
	 * one-module rule; every other foreign module is a host shim the device
	 * does not have. */
	const ALBATROSS_MODULE = 'albatross';
	const ALBATROSS_GUEST_IMPORTS = [
		'alb_as_media_duration', 'alb_as_media_position', 'alb_as_toggle',
		'alb_as_pingpong_start', 'alb_as_pingpong_status', 'alb_as_pingpong_stop'
	];
	const stray = WebAssembly.Module.imports(module).filter((entry) =>
		entry.module !== api.module &&
		!(entry.module === ALBATROSS_MODULE && ALBATROSS_GUEST_IMPORTS.includes(entry.name)));
	if (stray.length > 0) {
		throw new Error(
			`${GUEST_WASM_REL} imports from ${stray.map((entry) => `${entry.module}.${entry.name}`).join(', ')}, not ${api.module} ` +
			`(the only named exception is ${ALBATROSS_MODULE}.${ALBATROSS_GUEST_IMPORTS.join(', ' + ALBATROSS_MODULE + '.')}): ` +
			'a module import is a host shim the device does not have'
		);
	}

	return {
		repo: REPO,
		artefact: 'leafos-creative.wasm',
		tag,
		wasmSha256: createHash('sha256').update(bytes).digest('hex'),
		wasmBytes: bytes.length,
		module: api.module,
		// The handshake the host compares with lk_wasm_abi() BEFORE it binds, so a
		// guest built against another door surface is refused instead of drawing
		// into a core that lacks a verb.
		abi: api.abi,
		memory: { initialPages: memory.min, maximumPages: memory.max, fixed: true },
		imports,
		exports: WebAssembly.Module.exports(module).map((entry) => entry.name).sort()
	};
}
