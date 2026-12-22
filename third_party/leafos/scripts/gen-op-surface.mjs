#!/usr/bin/env node
// gen-op-surface.mjs — derive the op-surface record from the checked-out pin.
//
// `docs/kin-engines-op-surface.json` is a claim about ONE commit: the
// kin-graphics gitlink at third_party/kin-graphics in HEAD. Its values are not
// quoted from another checkout, another branch tip or an earlier release —
// they are read from the submodule tree this repo actually builds. The sha is
// the staged kin-graphics gitlink (git rev-parse :third_party/kin-graphics)
// when a pin move is pending in the index, otherwise the committed one
// (git rev-parse HEAD:third_party/kin-graphics). A staged gitlink that differs
// from HEAD is the pending pin, so the record can be re-derived before the pin
// move is committed. The checked-out tree must equal the authority, whether
// the index or HEAD provides it. The tracked symlinks under
// third_party/kin-engines keep the old engine paths working but are not a
// second pin authority.
//
//   node scripts/gen-op-surface.mjs --write          # regenerate the record
//   node scripts/gen-op-surface.mjs --check          # compare in memory; name the first drift
//   node scripts/gen-op-surface.mjs --write --root <dir>
//
// The explanatory note, pin.source and the four "why" strings are prose owned by
// this generator, not by the JSON: they are kept verbatim so a regeneration
// cannot quietly rewrite the record's meaning. Everything machine-checkable is
// derived from:
//
//   git rev-parse :third_party/kin-graphics   (staged pin, when a move is pending)
//   git rev-parse HEAD:third_party/kin-graphics (otherwise)
//   gyrfalcon/include/gyrfalcon_version.h   (version string + its three numbers)
//   gyrfalcon/ops/ops.json                  (wire version, ops, opcodes)
//   gyrfalcon/ops/generated/ops_wire.h      (generated wire version + opcodes)
//
// No skip path: a missing pinned file, a short sha, a submodule checked out at
// another commit than the gitlink, a self-contradictory header or a
// generated header that disagrees with the table is an error naming the file
// and the command that puts the pin back. The kin-graphics gitlink and the
// checked-out tree must agree now. No dependency outside node stdlib.

import { readFileSync, writeFileSync } from 'node:fs';
import { execFileSync } from 'node:child_process';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const HERE = path.dirname(fileURLToPath(import.meta.url));
const DEFAULT_ROOT = path.resolve(HERE, '..');
export const OUT_REL = 'docs/kin-engines-op-surface.json';

const SHA = /^[0-9a-f]{40}$/;
const PIN_PREFIX = 'third_party/kin-graphics/';
const PIN_REL = PIN_PREFIX.slice(0, -1);
const VERSION_H = 'gyrfalcon/include/gyrfalcon_version.h';
const OPS_JSON = 'gyrfalcon/ops/ops.json';
const OPS_WIRE_H = 'gyrfalcon/ops/generated/ops_wire.h';
const MIN_PLAUSIBLE_OPS = 30;

// Prose stays exactly as the record states it. Rather than read it back from
// the JSON (which would make a hand-edited note canonical), it lives here.
const NOTE = "What the PINNED kin-graphics commit CLAIMS about its op surface, recorded once so a check can assert the tree still says it. This is not the artefact pin (dist/leafos-core.pin.json, which keeps its tag and its bytes) and it is not a second copy of the table: it is the four values a consumer of the pin relies on, each with the file:line in the pinned tree it was read from. `tests/leafos-op-surface.test.mjs` re-reads both sides and fails, by name, when they disagree — so moving the pin without re-stating these values is a red build, not a silent drift. It reads third_party/kin-graphics ONLY, never a checkout of an engine elsewhere: a HEAD that has advanced in another clone is a legitimate state and must not fail here. The tracked symlinks under third_party/kin-engines preserve old paths but are not the pin. The sha is the staged kin-graphics gitlink (git rev-parse :third_party/kin-graphics) when a pin move is pending in the index, otherwise the committed gitlink (git rev-parse HEAD:third_party/kin-graphics). At this pin KDP v0.0.1 is the table authority; gyrfalcon/ops is its byte-identical compatibility mirror, wire version is 8 and flag bit 0 selects the extension walk.";
const PIN_SOURCE = "the staged kin-graphics gitlink while a pin move is pending (git rev-parse :third_party/kin-graphics), otherwise the committed gitlink (git rev-parse HEAD:third_party/kin-graphics); no line inside the pinned tree names its own commit";
const WHY = {
	gyrfalconVersion: "GYRFALCON_VERSION_STRING in the pinned header; CMakeLists.txt reads the three numbers beside it, so a mismatch between them and the string is itself a defect the check names.",
	opTableVersion: 'KDP v0.0.1 moves the table authority to kdp/ops/ops.json; gyrfalcon/ops/ops.json is the gated byte-identical mirror this record reads. Its "wire"."version" is 8 and flag bit 0 selects the extension walk; ops/generated/ops_wire.h GFX_WIRE_VERSION is what the generator emitted, and the check requires the header to agree with the table as well as with this record.',
	opCount: 'entries in ops.json "ops" — the whole table, which is what generates the sketch imports, the wire codec and the doc tables.',
	wireOpCount: 'of those entries, the ones carrying an opcode: the KDP v8 opcode space. The difference is log_i32, which is a wasm import with no wire op (ops.json gives it "wire": null), and the check asserts that difference instead of assuming it.',
};

const fail = (field, why) => {
	throw new Error(`op-surface: ${field}: ${why}`);
};

function read(root, rel) {
	try {
		return readFileSync(path.join(root, rel), 'utf8');
	} catch (e) {
		fail(rel, `cannot read ${path.join(root, rel)} (${e.code ?? e.message})`);
	}
}

function readPin(root, rel) {
	try {
		return readPinFile(root, rel);
	} catch (e) {
		fail(rel, `cannot read ${PIN_PREFIX}${rel} (${e.code ?? e.message}). Fix: git submodule update --init ${PIN_REL}`);
	}
}

function readPinFile(root, rel) {
	return readFileSync(path.join(root, PIN_PREFIX, rel), 'utf8');
}

function git(args, cwd) {
	try {
		return execFileSync('git', args, { cwd, encoding: 'utf8', stdio: ['ignore', 'pipe', 'pipe'] }).trim();
	} catch (e) {
		const why = (e.stderr ?? '').toString().trim() || e.message;
		fail(args.join(' '), `git failed in ${cwd}: ${why}`);
	}
}

/** Cite exactly one line, or refuse to write a citation that does not resolve. */
function cite(rel, text, matches, field, next) {
	const hits = [];
	const lines = text.split('\n');
	lines.forEach((line, i) => {
		if (!matches(line.trim())) return;
		/* `next` disambiguates anchors that legitimately repeat: `"ops": [` is
		 * both the top-level op table and the ABI section's list of names, so the
		 * citation for a COUNT has to say which one it means. */
		if (next && !next((lines[i + 1] ?? '').trim())) return;
		hits.push({ claims: field, file: PIN_PREFIX + rel, line: i + 1, text: line.trim() });
	});
	if (hits.length !== 1) fail(`sources.${field}`, `${PIN_PREFIX}${rel} has ${hits.length} lines matching that citation; expected exactly 1`);
	return hits[0];
}

/** The first path whose committed value differs from the derivation. */
export function firstDiff(committed, derived, prefix = '') {
	const label = prefix || '$';
	const kind = (v) => (Array.isArray(v) ? 'array' : v === null ? 'null' : typeof v);
	if (kind(committed) !== kind(derived)) return [label, committed, derived];
	if (kind(derived) === 'object') {
		const keys = Object.keys(derived);
		if (keys.length !== Object.keys(committed).length) return [`${label} (key count)`, Object.keys(committed), keys];
		for (const key of keys) {
			if (!Object.hasOwn(committed, key)) return [`${label}.${key}`, undefined, derived[key]];
			const found = firstDiff(committed[key], derived[key], prefix ? `${prefix}.${key}` : key);
			if (found) return found;
		}
		return null;
	}
	if (kind(derived) === 'array') {
		if (committed.length !== derived.length) return [`${label} (length)`, committed.length, derived.length];
		for (let i = 0; i < derived.length; i += 1) {
			const found = firstDiff(committed[i], derived[i], `${prefix}[${i}]`);
			if (found) return found;
		}
		return null;
	}
	return committed === derived ? null : [label, committed, derived];
}

export function derive(root = DEFAULT_ROOT) {
	/* A pin move lives in the index until it is committed: a staged gitlink
	 * that differs from HEAD is the pending pin, so the record can be
	 * re-derived before the move is committed. Otherwise HEAD owns the pin.
	 * Never fall back to a checkout next door. */
	let headGitlink = '';
	let stagedGitlink = '';
	try { headGitlink = git(['rev-parse', `HEAD:${PIN_REL}`], root); } catch { headGitlink = ''; }
	try { stagedGitlink = git(['rev-parse', `:${PIN_REL}`], root); } catch { stagedGitlink = ''; }
	const authority = SHA.test(stagedGitlink) && stagedGitlink !== headGitlink
		? stagedGitlink
		: (SHA.test(headGitlink) ? headGitlink : stagedGitlink);
	const sha = SHA.test(authority) ? authority : '';
	if (!sha) fail('pin.sha', `neither :${PIN_REL} nor HEAD:${PIN_REL} names a 40-byte gitlink (got ${JSON.stringify(authority)})`);
	const checkedOut = git(['rev-parse', 'HEAD'], path.join(root, PIN_REL));
	if (checkedOut !== sha) {
		fail('pin.sha', `the kin-graphics gitlink is ${sha} but ${PIN_REL} is checked out at ${checkedOut}. Fix: git submodule update ${PIN_REL} (in ${root})`);
	}

	const versionText = readPin(root, VERSION_H);
	const versionHit = cite(VERSION_H, versionText, (l) => /^#define\s+GYRFALCON_VERSION_STRING\s+"[^"]+"$/.test(l), 'gyrfalconVersion');
	const versionString = /"([^"]+)"$/.exec(versionHit.text)[1];
	if (!/^\d+\.\d+\.\d+$/.test(versionString)) fail('claims.gyrfalconVersion', `${VERSION_H}:${versionHit.line} declares ${JSON.stringify(versionString)}, not a version string`);
	const numbers = ['MAJOR', 'MINOR', 'PATCH'].map((part) => {
		const m = new RegExp(`^#define\\s+GYRFALCON_VERSION_${part}\\s+(\\d+)$`, 'm').exec(versionText);
		return m ? m[1] : null;
	});
	if (numbers.some((n) => n === null) || numbers.join('.') !== versionString) {
		fail('claims.gyrfalconVersion', `${VERSION_H}: GYRFALCON_VERSION_MAJOR/MINOR/PATCH say ${numbers.join('.')}, the string says ${versionString}`);
	}

	const opsText = readPin(root, OPS_JSON);
	let table;
	try {
		table = JSON.parse(opsText);
	} catch (e) {
		fail(OPS_JSON, `not JSON: ${e.message}`);
	}
	const tableVersion = table?.wire?.version;
	if (!Number.isInteger(tableVersion) || tableVersion <= 0) fail('claims.opTableVersion', `${OPS_JSON}: wire.version is ${JSON.stringify(tableVersion)}, not a positive integer`);
	const tableVersionHit = cite(OPS_JSON, opsText, (l) => new RegExp(`^"version"\\s*:\\s*${tableVersion}\\s*,?$`).test(l), 'opTableVersion');
	const opsHit = cite(
		OPS_JSON,
		opsText,
		(l) => /^"ops"\s*:\s*\[$/.test(l),
		'opCount, wireOpCount',
		(l) => l.startsWith('{')
	);
	if (!Array.isArray(table.ops) || table.ops.length < MIN_PLAUSIBLE_OPS) {
		fail('claims.opCount', `${OPS_JSON}: "ops" has ${Array.isArray(table.ops) ? table.ops.length : 'no'} entries, fewer than the ${MIN_PLAUSIBLE_OPS} this surface needs`);
	}
	const noOpcode = table.ops.filter((op) => op?.opcode === undefined || op?.opcode === null).map((op) => op.name);
	const opCount = table.ops.length;
	const wireOpCount = opCount - noOpcode.length;
	// The "why" prose names the one op without a wire opcode. If the pin moves
	// that fact, refuse rather than write a record whose explanation is false.
	if (noOpcode.join(', ') !== 'log_i32') {
		fail('why.wireOpCount', `${OPS_JSON} now has no-opcode ops ${JSON.stringify(noOpcode)}; restate the prose in this generator before regenerating`);
	}

	const wireText = readPin(root, OPS_WIRE_H);
	const wireHit = cite(OPS_WIRE_H, wireText, (l) => /^#define\s+GFX_WIRE_VERSION\s+\d+U$/.test(l), 'opTableVersion');
	const wireVersion = Number(/^#define\s+GFX_WIRE_VERSION\s+(\d+)U$/.exec(wireHit.text)[1]);
	if (wireVersion !== tableVersion) {
		fail('claims.opTableVersion', `${OPS_WIRE_H}:${wireHit.line} says GFX_WIRE_VERSION ${wireVersion}, ${OPS_JSON} says ${tableVersion}`);
	}
	const opcodes = [...wireText.matchAll(/^#define\s+GFX_OP_[A-Z0-9_]+\s+0x([0-9A-Fa-f]+)U$/gm)].map((m) => parseInt(m[1], 16));
	if (opcodes.length !== wireOpCount) {
		fail('claims.wireOpCount', `${OPS_WIRE_H} defines ${opcodes.length} GFX_OP_* opcodes, ${OPS_JSON} declares ${wireOpCount}`);
	}
	if (new Set(opcodes).size !== opcodes.length) fail('claims.wireOpCount', `${OPS_WIRE_H} defines the same opcode twice`);

	return {
		note: NOTE,
		pin: { sha, short: sha.slice(0, 7), source: PIN_SOURCE },
		claims: { gyrfalconVersion: versionString, opTableVersion: tableVersion, opCount, wireOpCount },
		sources: [versionHit, tableVersionHit, opsHit, wireHit],
		why: { ...WHY },
	};
}

/** Same escaping style as the committed record: non-ASCII is written as \uXXXX. */
export function serialise(record) {
	const json = JSON.stringify(record, null, 2);
	return `${json.replace(/[\u007f-\uffff]/g, (c) => `\\u${c.charCodeAt(0).toString(16).padStart(4, '0')}`)}\n`;
}

function main(argv) {
	let root = DEFAULT_ROOT;
	let write = false;
	let check = false;
	for (let i = 0; i < argv.length; i += 1) {
		if (argv[i] === '--write') write = true;
		else if (argv[i] === '--check') check = true;
		else if (argv[i] === '--root') root = path.resolve(argv[++i] ?? '');
		else fail('argv', `unknown argument ${argv[i]}`);
	}
	if (write === check) fail('argv', 'pass exactly one of --write or --check');

	const derived = derive(root);
	const out = path.join(root, OUT_REL);
	if (write) {
		writeFileSync(out, serialise(derived));
		process.stdout.write(`op-surface: wrote ${OUT_REL} from pin ${derived.pin.sha} (${derived.claims.opCount} ops / ${derived.claims.wireOpCount} wire ops)\n`);
		return 0;
	}
	let committed;
	try {
		committed = JSON.parse(readFileSync(out, 'utf8'));
	} catch (e) {
		fail(OUT_REL, `cannot read for --check: ${e.code ?? e.message}`);
	}
	const diff = firstDiff(committed, derived);
	if (diff) {
		process.stderr.write(`op-surface --check: MISMATCH at ${diff[0]}: record=${JSON.stringify(diff[1])} derived=${JSON.stringify(diff[2])}\n`);
		return 1;
	}
	process.stdout.write(`op-surface --check: ${OUT_REL} matches the checked-out pin ${derived.pin.sha}\n`);
	return 0;
}

if (process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
	try {
		process.exitCode = main(process.argv.slice(2));
	} catch (error) {
		process.stderr.write(`${error.message}\n`);
		process.exitCode = 1;
	}
}
