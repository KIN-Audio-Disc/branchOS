// leafos pin-surface gate: the op surface the PIN claims, against the pin.
//
// The hole this closes. `third_party/kin-graphics` is the submodule pinned at
// a commit (AGENTS.md §3); its gyrfalcon and kdp trees are the op-surface
// authority, and the commit that last moved it did so to reach wire version 8
// — src/ and the goldens were written against THAT surface. The symlinks under
// `third_party/kin-engines` keep the old engine paths working but are not a
// second pin. Nothing here said so in a form a machine could
// read. A submodule left at the previous commit still configures, still builds
// and still passes a run of CTest rows that do not mention op 83; a checkout
// left AHEAD of the pin is worse, because it silently builds leafos against a
// table nobody recorded. `git submodule update` is manual, so both states are
// one forgotten command away, and the only thing that would complain is a
// missing symbol — which is exactly the class of drift that builds fine when
// the change is additive.
//
// So `docs/kin-engines-op-surface.json` records the four values a consumer of
// this pin relies on — the gyrfalcon version string, the op-table (wire)
// version, the op count and the pinned sha — each with the file:line inside the
// pinned tree it was read from. This row re-derives all four from
// `third_party/kin-graphics` and fails, BY NAME, when the record and the tree
// disagree. The sha is read from the kin-graphics gitlink: the staged one
// (`git rev-parse :third_party/kin-graphics`) while a pin move is pending in
// the index, otherwise `git rev-parse HEAD:third_party/kin-graphics`. The
// checked-out submodule must be at that same commit. Moving the pin without
// re-stating the record is then a red gate, and that is the point: the record
// is the pin's claim, and a claim nobody re-checks is a comment.
//
// WHAT THIS ROW DOES NOT DO, stated so its green is not read as more:
//
//   * It does not run inside the submodule. `tools/genops/genops.py --check`
//     already proves the generated artefacts match `ops/ops.json` THERE; this
//     repo never runs it, and it cannot see what leafos recorded. The two
//     checks are complementary, not duplicates.
//   * It reads third_party/kin-graphics and NOTHING else. An engine checkout
//     next door whose HEAD has advanced is a legitimate state — the pin is a
//     commit, not a tip (AGENTS.md §3) — so a check that fired on it would be
//     wrong. Injection (b) in the change that added this row moves HEAD in the
//     other clone and this row stays green.
//   * It is not the artefact pin. `tests/leafos-pin.test.mjs` pins the shipped
//     wasm bytes, manifest and tag; that pin keeps its tag and is not touched
//     here. `dist/leafos-core.pin.json` is a different record of a different
//     thing.
//
// No skip path. The kin-graphics submodule is not optional to this repo
// (CMakeLists.txt refuses to configure without it), so a missing tree is a
// FAILURE that names the path and the command that fixes it — never a quiet
// pass. The store is
// checked for plausibility first (a parser that found nothing must not read as
// a satisfied record), and every failure message names the record file, the
// field, and the line in the pinned tree it came from.
import assert from 'node:assert/strict';
import test from 'node:test';
import { readFileSync } from 'node:fs';
import { execFileSync } from 'node:child_process';
import { join } from 'node:path';
import { root } from './harness.mjs';

const pinRoot = join(root, 'third_party', 'kin-graphics');
const PIN_REL = 'third_party/kin-graphics';
const RECORD = 'docs/kin-engines-op-surface.json';

// The pinned surface is 36 ops / 35 wire ops at wire version 8 today. These
// floors exist so "the regex matched nothing" cannot read as "the record is
// satisfied".
const MIN_PLAUSIBLE_OPS = 30;

const PIN_PREFIX = `${PIN_REL}/`;
const VERSION_H = 'gyrfalcon/include/gyrfalcon_version.h';
const OPS_JSON = 'gyrfalcon/ops/ops.json';
const OPS_WIRE_H = 'gyrfalcon/ops/generated/ops_wire.h';

// Reads one file out of the pin, or fails with the path, the reason and the
// one command that puts the tree back. There is no optional form of this.
function pinFile(rel) {
	const abs = join(pinRoot, rel);
	try {
		return readFileSync(abs, 'utf8');
	} catch (e) {
		throw new Error(
			`the pinned kin-graphics tree is not readable at ${abs} (${e.code ?? e.message}).\n` +
			`  This check has no skip path: the pin is not optional to leafos.\n` +
			`  Fix: git submodule update --init ${PIN_REL}   (in ${root})`,
		);
	}
}

function repoFile(rel) {
	try {
		return readFileSync(join(root, rel), 'utf8');
	} catch (e) {
		throw new Error(`${rel} is missing from ${root} (${e.code ?? e.message}) — the record is committed with the check that reads it`);
	}
}

function git(args, cwd) {
	try {
		return execFileSync('git', args, { cwd, encoding: 'utf8', stdio: ['ignore', 'pipe', 'pipe'] }).trim();
	} catch (e) {
		const why = (e.stderr ?? '').toString().trim() || e.message;
		throw new Error(`git ${args.join(' ')} failed in ${cwd}: ${why}`);
	}
}

// Everything is read ONCE, lazily, and a read failure is re-thrown by every row
// that needs it — so a broken tree reddens the whole file by name instead of
// skipping the rows it makes unanswerable.
let store = null;
let storeError = null;
function pin() {
	if (store) return store;
	if (storeError) throw storeError;
	try {
		const record = JSON.parse(repoFile(RECORD));
		const versionHeader = pinFile(VERSION_H);
		const opsText = pinFile(OPS_JSON);
		const wireHeader = pinFile(OPS_WIRE_H);

		const versionMacro = /#define\s+GYRFALCON_VERSION_STRING\s+"([^"]+)"/.exec(versionHeader);
		const versionParts = ['MAJOR', 'MINOR', 'PATCH'].map((p) => {
			const m = new RegExp(`#define\\s+GYRFALCON_VERSION_${p}\\s+(\\d+)`).exec(versionHeader);
			return m ? m[1] : null;
		});
		const wireMacro = /#define\s+GFX_WIRE_VERSION\s+(\d+)U/.exec(wireHeader);
		const wireOpcodes = [...wireHeader.matchAll(/^#define\s+GFX_OP_[A-Z0-9_]+\s+0x([0-9A-Fa-f]+)U$/gm)]
			.map((m) => parseInt(m[1], 16));

		store = {
			record,
			versionHeader,
			versionString: versionMacro ? versionMacro[1] : null,
			versionFromNumbers: versionParts.every((p) => p !== null) ? versionParts.join('.') : null,
			opsText,
			ops: JSON.parse(opsText),
			wireHeader,
			wireVersion: wireMacro ? Number(wireMacro[1]) : null,
			wireOpcodes,
			committedPin: (() => {
				let fromHead = '';
				let fromIndex = '';
				try { fromHead = git(['rev-parse', `HEAD:${PIN_REL}`], root); } catch { fromHead = ''; }
				try { fromIndex = git(['rev-parse', `:${PIN_REL}`], root); } catch { fromIndex = ''; }
				// A staged gitlink that differs from HEAD is a pending pin move.
				const sha = /^[0-9a-f]{40}$/.test(fromIndex) && fromIndex !== fromHead
					? fromIndex
					: (/^[0-9a-f]{40}$/.test(fromHead) ? fromHead : fromIndex);
				if (!/^[0-9a-f]{40}$/.test(sha)) {
					throw new Error(`neither :${PIN_REL} nor HEAD:${PIN_REL} names a 40-byte kin-graphics gitlink (git rev-parse: ${JSON.stringify(sha)})`);
				}
				return sha;
			})(),
			submoduleHead: git(['rev-parse', 'HEAD'], pinRoot),
		};
	} catch (e) {
		storeError = e;
		throw e;
	}
	return store;
}

// The record has to be specific enough to be falsifiable before any comparison
// is meaningful.
function claims() {
	const { record } = pin();
	assert.ok(record.claims && typeof record.claims === 'object',
		`${RECORD} has no "claims" object; nothing here would then be checked`);
	const c = record.claims;
	assert.match(c.gyrfalconVersion ?? '', /^\d+\.\d+\.\d+$/,
		`${RECORD} claims.gyrfalconVersion is not a version string: ${JSON.stringify(c.gyrfalconVersion)}`);
	assert.ok(Number.isInteger(c.opTableVersion) && c.opTableVersion > 0,
		`${RECORD} claims.opTableVersion is not a positive integer: ${JSON.stringify(c.opTableVersion)}`);
	for (const field of ['opCount', 'wireOpCount']) {
		assert.ok(Number.isInteger(c[field]) && c[field] >= MIN_PLAUSIBLE_OPS,
			`${RECORD} claims.${field} is not a plausible op count: ${JSON.stringify(c[field])}`);
	}
	return c;
}

test('the pin is the commit the record names — kin-graphics gitlink and checked-out submodule both', () => {
	const { record, committedPin, submoduleHead } = pin();
	const p = record.pin ?? {};
	assert.match(p.sha ?? '', /^[0-9a-f]{40}$/,
		`${RECORD} pin.sha is not a full sha: ${JSON.stringify(p.sha)}`);
	assert.equal(p.short, p.sha.slice(0, 7),
		`${RECORD} pin.short (${p.short}) is not the first 7 of pin.sha (${p.sha})`);
	assert.equal(committedPin, p.sha,
		`${RECORD} names pin ${p.sha} but the kin-graphics gitlink is ${committedPin}.\n` +
		'  If the pin really moved, stage the gitlink and re-state the record in the same change (AGENTS.md §3).');
	assert.equal(submoduleHead, p.sha,
		`${PIN_REL} is checked out at ${submoduleHead}, but the record names ${p.sha}.\n` +
		'  A submodule one commit behind the pin builds against a surface this repo did not record.\n' +
		`  Fix: git submodule update ${PIN_REL}   (or re-state the record if the pin moved)`);
});

test('the gyrfalcon version the record claims is the version the pinned header declares', () => {
	const c = claims();
	const { versionString, versionFromNumbers, versionHeader } = pin();
	assert.ok(versionString,
		`no GYRFALCON_VERSION_STRING in ${VERSION_H} — the header no longer declares a version string`);
	// First the pin's own consistency: the string and the three numbers it says
	// to keep in sync. A failure here is a defect in the pin, not in the record.
	assert.equal(versionFromNumbers, versionString,
		`${VERSION_H}: GYRFALCON_VERSION_MAJOR/MINOR/PATCH say ${versionFromNumbers}, ` +
		`GYRFALCON_VERSION_STRING says "${versionString}" — the pinned header contradicts itself`);
	assert.equal(c.gyrfalconVersion, versionString,
		`${RECORD} claims gyrfalcon ${c.gyrfalconVersion}, but ${VERSION_H} declares "${versionString}".\n` +
		`  ${VERSION_H} is the pin's single source of truth (line 20 holds the string).\n` +
		`  If the pin moved, update claims.gyrfalconVersion and its entry in "sources" in ${RECORD}.`);
	assert.ok(versionHeader.length > 0);
});

test('the op-table version the record claims is the wire version the pinned table declares', () => {
	const c = claims();
	const { ops, wireVersion, wireHeader } = pin();
	assert.equal(ops?.wire?.version, c.opTableVersion,
		`${RECORD} claims op-table (wire) version ${c.opTableVersion}, ` +
		`but ${OPS_JSON} wire.version is ${JSON.stringify(ops?.wire?.version)}.\n` +
		'  A wire version change is a decoder-visible change: it must move with the record, not under it.');
	assert.ok(wireVersion !== null,
		`no GFX_WIRE_VERSION in ${OPS_WIRE_H} — the generated wire header lost its version`);
	assert.equal(wireVersion, c.opTableVersion,
		`${OPS_WIRE_H} was generated with GFX_WIRE_VERSION ${wireVersion}, ` +
		`${RECORD} claims ${c.opTableVersion}. The committed generated artefact disagrees with the pin.`);
	assert.ok(wireHeader.length > 0);
});

test('the op counts the record claims are the ops the pinned table and wire header carry', () => {
	const c = claims();
	const { ops, wireOpcodes } = pin();
	assert.ok(Array.isArray(ops?.ops),
		`${OPS_JSON} has no "ops" array — the table is not where the record says it is`);
	assert.ok(ops.ops.length >= MIN_PLAUSIBLE_OPS,
		`${OPS_JSON} parsed to only ${ops.ops.length} ops, which is too few to be the surface this pin claims`);

	assert.equal(ops.ops.length, c.opCount,
		`${RECORD} claims ${c.opCount} ops, ${OPS_JSON} declares ${ops.ops.length}.` +
		(opNamesDelta(ops.ops, c.opCount)));

	const noOpcode = ops.ops.filter((o) => o.opcode === undefined || o.opcode === null).map((o) => o.name);
	assert.equal(ops.ops.length - noOpcode.length, c.wireOpCount,
		`${RECORD} claims ${c.wireOpCount} ops with an opcode, ${OPS_JSON} declares ` +
		`${ops.ops.length - noOpcode.length} (no opcode: ${noOpcode.join(', ') || 'none'}).`);

	// A consumer builds the transport from the wire header, so the generated
	// artefact is a second side of the same claim: it must agree too.
	assert.equal(wireOpcodes.length, c.wireOpCount,
		`${OPS_WIRE_H} defines ${wireOpcodes.length} GFX_OP_* opcodes, ${RECORD} claims ${c.wireOpCount}.`);
	assert.equal(new Set(wireOpcodes).size, wireOpcodes.length,
		`${OPS_WIRE_H} defines the same opcode twice — two ops cannot share a wire byte`);
});

test('every value in the record is cited to a line in the pinned tree that still says it', () => {
	const { record } = pin();
	const sources = record.sources ?? [];
	assert.ok(sources.length >= 3,
		`${RECORD} cites only ${sources.length} source line(s); each claimed value must name where it came from`);
	const claimed = new Set(Object.keys(claims()));
	for (const s of sources) {
		assert.ok(s.file && Number.isInteger(s.line) && s.line > 0 && typeof s.text === 'string',
			`a ${RECORD} sources entry is not {file, line, text}: ${JSON.stringify(s)}`);
		// Every citation is repo-relative so a reader can follow it, and every one
		// must be inside the PIN — a citation into a checkout elsewhere would be
		// provenance for a tree this repo does not build.
		assert.ok(s.file.startsWith(PIN_PREFIX),
			`${RECORD} cites ${s.file}, which is not inside the pinned tree (${PIN_PREFIX})`);
		const lines = pinFile(s.file.slice(PIN_PREFIX.length)).split('\n');
		assert.ok(s.line <= lines.length,
			`${RECORD} cites ${s.file}:${s.line}, but that file has only ${lines.length} lines`);
		assert.equal(lines[s.line - 1].trim(), s.text.trim(),
			`${RECORD} cites ${s.file}:${s.line} as ${JSON.stringify(s.text.trim())}, ` +
			`but that line now reads ${JSON.stringify(lines[s.line - 1].trim())}. A citation that no longer resolves ` +
			'is a record describing a tree that is not here.');
		for (const name of String(s.claims).split(',').map((x) => x.trim())) {
			assert.ok(claimed.has(name),
				`${RECORD} sources cite ${JSON.stringify(name)}, which is not a field of "claims"`);
		}
	}
});

// A count mismatch is only useful if it says WHICH ops moved, so the message
// names the tail of the table: the record stopped being about this pin at the
// first op that is not in it.
function opNamesDelta(ops, recorded) {
	const delta = ops.length - recorded;
	if (delta <= 0) return `\n  The pin has ${-delta} FEWER ops than the record: an op was removed, which is a wire change.`;
	const tail = ops.slice(recorded).map((o) => o.name);
	return `\n  The pin declares ${delta} more op(s) than the record: ${tail.join(', ')}.` +
		`\n  If that is the pin this repo builds, add them to ${RECORD} in the same commit that moved the pin.`;
}
