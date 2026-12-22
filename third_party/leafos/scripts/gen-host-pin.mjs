#!/usr/bin/env node
// gen-host-pin.mjs — derive the ONE host-contract pin from leafOS sources.
//
// Every value comes from a source in this repository: the frame macros in
// leafos_wasm.h, the style table, the PINNED op table's two state records, the
// token packing expression, the shadow struct, the CD contract, the baked font
// manifest and the bytes it names.
//
//   node scripts/gen-host-pin.mjs           # write dist/leafos-host.pin.json
//   node scripts/gen-host-pin.mjs --check   # compare in memory; name the first drift
//   node scripts/gen-host-pin.mjs --root <dir> --check
//
// No dependencies outside node stdlib. The --root form exists so a test can
// derive from a scratch copy of the sources without touching the live tree.
// NO sourceCommit. The host pin used to copy the core pin's commit; both pins now
// state (tag, digest) and the commit is derived from the tag, which is also what
// GitHub's attestation binds. Keeping a copy would mean the host pin could only be
// written AFTER tagging — the exact one-file-behind ordering that made a release
// take three commits.

import { execFileSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { readFileSync, writeFileSync } from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const HERE = path.dirname(fileURLToPath(import.meta.url));
const DEFAULT_ROOT = path.resolve(HERE, '..');
export const OUT_REL = 'dist/leafos-host.pin.json';

const text = (root, rel) => readFileSync(path.join(root, rel), 'utf8');
const json = (root, rel) => JSON.parse(text(root, rel));
const missing = (field, what) => {
	throw new Error(`host-pin: ${field}: ${what}`);
};
const integer = (value, field) => {
	if (!Number.isInteger(value) || value < 0) missing(field, `expected a non-negative integer, got ${JSON.stringify(value)}`);
	return value;
};
const matched = (source, regex, field, what) => {
	const m = regex.exec(source);
	if (!m) missing(field, `cannot derive ${what}`);
	return m;
};
const macro = (source, name, field) => integer(
	Number(matched(source, new RegExp(`^#define\\s+${name}\\s+(\\d+)`, 'm'), field, name)[1]),
	field,
);
const numberLiteral = (value) => Number(/^0x/i.test(value) ? BigInt(value) : value);

// The core pin must exist and name a tag: the host pin inherits that name, and a
// host pin with no tag to derive from is one no consumer can check.
function coreTag(root) {
	const coreRel = 'dist/leafos-core.pin.json';
	let core;
	try {
		core = JSON.parse(readFileSync(path.join(root, coreRel), 'utf8'));
	} catch {
		missing('tag', `cannot read ${coreRel} for the release tag`);
	}
	if (typeof core.tag !== 'string' || core.tag.trim() === '') {
		missing('tag', `core pin has no tag: ${JSON.stringify(core.tag)}`);
	}
	return core.tag;
}

/* THE CD SPEC carries claims, so its one copyable claim is checked here:
 * docs/effects/cd-effect.json is copied verbatim into the pin, and its parity
 * prose once said "no committed CD hashes" while the core pin committed
 * goldens.cd_disc from the native runner (collectGoldens in publish-pin.mjs) —
 * two authorities for one fact and no cross-check. The golden set is the core
 * pin's; the spec may not restate it by hand, because prose cannot be re-derived
 * and the pin would then carry the stale half.
 *
 * A committed cd_disc is NOT required: a tree with no CD golden is legitimate
 * (the pin test derives from a one-scene fixture), and with no hand-written
 * claim there is nothing for an absent golden to contradict. */
function cdFacts(root) {
	const spec = json(root, 'docs/effects/cd-effect.json');
	if (Object.hasOwn(spec.parity ?? {}, 'goldens')) {
		missing('cd.parity.goldens', 'hand-written golden prose in cd-effect.json; the golden set is dist/leafos-core.pin.json');
	}
	return spec;
}

/* THE STATE CHANNEL: the pin's two record rows, verbatim — opcode, field ids,
 * names, types and widths. A hand-mirrored 64-byte block used to live here and
 * the block is gone; what a host needs to read is now the table's own answer,
 * and the reader that consumes it (src/generated/state.generated.ts) is generated from
 * the same rows. */
function stateFacts(root, opsRel) {
  const doc = json(root, opsRel);
  const types = doc.field_types ?? {};
  const record = (name) => {
    const op = (doc.ops ?? []).find((one) => one.name === name && Array.isArray(one.record));
    if (!op) missing(`state.${name}`, `the pinned op table declares no record op named ${name}`);
    const fields = op.record.map((row) => {
      const [id, type, field] = row.split(' ');
      const kind = types[type];
      if (!kind) missing(`state.${name}.${field}`, `"${type}" is not a field type of the pinned table`);
      return {
        name: field,
        id: integer(Number(id), `state.${name}.${field}.id`),
        type,
        width: kind.variable ? 0 : integer(kind.bytes, `state.${name}.${field}.width`)
      };
    });
    if (fields.length === 0) missing(`state.${name}.fields`, 'the record declares no field');
    for (let i = 1; i < fields.length; i += 1) {
      if (fields[i - 1].id >= fields[i].id) missing(`state.${name}.${fields[i].name}`, 'record ids must ascend');
    }
    return { op: integer(op.opcode, `state.${name}.op`), fields };
  };
  return {
    /* A LANE is the wire's own framing: opcode, u8 payload length, record. The
     * core's lane comes first and the shell's is appended at its tail. */
    lane: 'opcode u8, payload length u8, then the record (id u8, width u8, value[width])',
    core: record('state_core'),
    host: record('state_host')
  };
}

function fontFacts(root, styles) {
	const face = styles.type.label.face;
	const found = styles.faces[face];
	if (!found || found.status !== 'baked') missing('font.face', `${face} is not a baked face in the style table`);

	// The face id is the authority; this directory is where this repository
	// keeps that bake. The manifest and the bytes must agree with the table.
	const dir = 'fonts/ppneuemontreal-book';
	const manifest = json(root, `${dir}/manifest.json`);
	if (manifest.licence.id !== found.licence) missing('font.licence.id', 'manifest licence disagrees with the style table');
	const fileOf = { atlas: 'atlas.rgb', metrics: 'sepia_metrics.h' };
	const out = {};
	for (const [key, filename] of Object.entries(fileOf)) {
		const bytes = readFileSync(path.join(root, dir, filename));
		const value = { bytes: bytes.length, sha256: createHash('sha256').update(bytes).digest('hex') };
		for (const source of [manifest.artefacts?.[filename], found.artefacts?.[filename]]) {
			for (const part of ['bytes', 'sha256']) {
				if (source && source[part] !== value[part]) missing(`font.${key}.${part}`, `the committed ${filename} disagrees with its manifest/table value`);
			}
		}
		out[key] = value;
	}
	return { face, atlas: out.atlas, metrics: out.metrics, licence: manifest.licence };
}

export function derive(root = DEFAULT_ROOT) {
	const styles = json(root, 'styles/leafos.styles.json');
	const wasm = text(root, 'include/leafos/leafos_wasm.h');
	const core = text(root, 'include/leafos/leafos_core.h');
	const styleHeader = text(root, 'include/leafos/leafos_styles.h');

	const m = styles.metrics;
	const bands = {
		hub: integer(m['medallion-r'], 'bands.hub'),
		item: integer(m['slice-band-out'], 'bands.item'),
		bezel: integer(m['slice-band-out'] + m['rim-w'], 'bands.bezel'),
		rim: integer(m['aperture-r'], 'bands.rim'),
	};
	const tune = styles.host?.wheel;
	if (!tune || !/owner tune/i.test(styles.host?.comment ?? '')) missing('wheel', 'styles/leafos.styles.json has no owner-tune wheel fact');
	const period = integer(tune.period, 'wheel.period');
	const detents = integer(tune.detents, 'wheel.detents');
	if (period === 0 || detents === 0) missing('wheel.reversal', 'wheel period and detents must be positive');
	const holdTicks = macro(styleHeader, 'LEAFOS_STYLE_HOLD_TICKS', 'wheel.holdTicks');
	if (holdTicks !== integer(styles.motion['hold-ticks'], 'wheel.holdTicks')) missing('wheel.holdTicks', 'generated header disagrees with the style table');

	const pack = matched(wasm, /packed as\s+`([^`]+)`/, 'tokens.shifts', 'token packing expression')[1];
	const shifts = pack.split('|').map((part) => {
		const bit = /<<\s*(\d+)/.exec(part);
		return bit ? Number(bit[1]) : 0;
	});
	if (shifts.length === 0) missing('tokens.shifts', 'empty packing expression');
	const slots = ['O_FG', 'O_BG', 'O_ACCENT'].map((name) => name.slice(2).toLowerCase());
	for (const slot of slots) {
		const verb = slot === 'accent' ? 'ac' : slot;
		if (!new RegExp(`lk_wasm_token_${verb}\\(`).test(wasm)) missing('tokens.slots', `the wasm header has no ${verb} token setter`);
	}

	const struct = matched(core, /typedef struct \{([\s\S]*?)\}\s*lk_text_shadow_t;/, 'shadow.fields', 'lk_text_shadow_t')[1];
	const shadowFields = [...struct.matchAll(/^\s*(?:u?int\d+_t)\s+([a-z][a-z0-9_]*)\s*;/gm)].map((one) => one[1]);
	if (shadowFields.length === 0) missing('shadow.fields', 'no fields in lk_text_shadow_t');
	const opacityMax = macro(core, 'LK_TEXT_SHADOW_OPACITY_MAX', 'shadow.opacityMax');

	return {
		repo: (() => {
			const repo = json(root, 'dist/leafos-core.pin.json').repo;
			if (typeof repo !== 'string' || !/^[\w.-]+\/[\w.-]+$/.test(repo)) missing('repo', `unexpected repo ${JSON.stringify(repo)}`);
			return repo;
		})(),
		tag: coreTag(root),
		contractVersion: 1,
		panel: {
			width: macro(wasm, 'LK_WASM_FRAME_W', 'panel.width'),
			height: macro(wasm, 'LK_WASM_FRAME_H', 'panel.height'),
		},
		bands,
		wheel: {
			period,
			detents,
			reversal: Math.round(period / detents),
			holdTicks,
		},
		state: stateFacts(root, 'third_party/kin-graphics/kdp/ops/ops.json'),
		tokens: { shifts, slots },
		shadow: { fields: shadowFields, opacityMax },
		cd: cdFacts(root),
		font: fontFacts(root, styles),
	};
}

/** The first path whose committed value differs from the derivation. */
export function firstDiff(committed, derived, prefix = '') {
	const label = prefix || '$';
	const kind = (value) => (Array.isArray(value) ? 'array' : value === null ? 'null' : typeof value);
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

function main(argv) {
	let root = DEFAULT_ROOT;
	let check = false;
	for (let i = 0; i < argv.length; i += 1) {
		if (argv[i] === '--check') check = true;
		else if (argv[i] === '--root') root = path.resolve(argv[++i] ?? '');
		else throw new Error(`host-pin: unknown argument ${argv[i]}`);
	}
	const derived = derive(root);
	const textOut = `${JSON.stringify(derived, null, '\t')}\n`;
	const out = path.join(root, OUT_REL);
	if (!check) {
		writeFileSync(out, textOut);
		process.stdout.write(`host-pin: wrote ${OUT_REL} (tag ${derived.tag})\n`);
		return 0;
	}
	const committed = JSON.parse(readFileSync(out, 'utf8'));
	const diff = firstDiff(committed, derived);
	if (diff) {
		process.stderr.write(`host-pin --check: MISMATCH at ${diff[0]}: artefact=${JSON.stringify(diff[1])} derived=${JSON.stringify(diff[2])}\n`);
		return 1;
	}
	process.stdout.write(`host-pin --check: ${OUT_REL} matches the derivation from leafOS sources (tag ${derived.tag})\n`);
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
