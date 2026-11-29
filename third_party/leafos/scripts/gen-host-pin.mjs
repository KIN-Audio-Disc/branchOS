#!/usr/bin/env node
// gen-host-pin.mjs — derive the ONE host-contract pin from leafOS sources.
//
// Every value comes from a source in this repository: the frame macros in
// leafos_wasm.h, the style table, the AS World reader, the token packing
// expression, the shadow struct, the CD contract, the baked font manifest and
// the bytes it names. `git rev-parse HEAD` supplies sourceCommit.
//
//   node scripts/gen-host-pin.mjs           # write dist/leafos-host.pin.json
//   node scripts/gen-host-pin.mjs --check   # compare in memory; name the first drift
//   node scripts/gen-host-pin.mjs --root <dir> --check
//
// No dependencies outside node stdlib. The --root form exists so a test can
// derive from a scratch copy of the sources without touching the live tree.
// sourceCommit comes from the CORE pin, not HEAD: the host pin is committed
// after the core pin, so HEAD would name the pin-only commit, not the source.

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

function sourceCommit(root) {
	const coreRel = 'dist/leafos-core.pin.json';
	let core;
	try {
		core = JSON.parse(readFileSync(path.join(root, coreRel), 'utf8'));
	} catch {
		missing('sourceCommit', `cannot read ${coreRel} for the source commit`);
	}
	const out = core.sourceCommit;
	if (!/^[0-9a-f]{40,64}$/.test(out ?? '')) {
		missing('sourceCommit', `unexpected core-pin sourceCommit ${JSON.stringify(out)}`);
	}
	return out;
}

function worldFacts(source) {
	const constant = (name, type, field) => integer(numberLiteral(
		matched(source, new RegExp(`export const ${name}:\\s*${type}\\s*=\\s*(0x[0-9a-f]+|\\d+)`, 'i'), field, name)[1],
	), field);
	const bytes = constant('WORLD_BYTES', 'i32', 'world.bytes');
	const magic = constant('WORLD_MAGIC', 'u16', 'world.magic');
	const version = constant('WORLD_VERSION', 'u8', 'world.version');
	const labelCap = constant('LABEL_CAP', 'i32', 'world.labelCap');

	const offsets = {};
	for (const m of source.matchAll(/const\s+(O_[A-Z0-9_]+):\s*i32\s*=\s*(\d+)\s*;/g)) {
		offsets[m[1]] = Number(m[2]);
	}
	const at = (name, field) => {
		const value = offsets[name];
		if (!Number.isInteger(value)) missing(field, `as/world.ts has no ${name} offset`);
		return value;
	};

	const body = matched(source, /parse\(b: Uint8Array, len: i32\): bool \{([\s\S]*?)\n  \}/, 'world.fields', 'parse() body')[1];
	const locals = new Map();
	for (const m of body.matchAll(/const\s+([a-z][A-Za-z0-9_]*)\s*=\s*this\.u(8|16|32)at\(b,\s*(O_[A-Z0-9_]+)\)/g)) {
		locals.set(m[1], { width: Number(m[2]) / 8, offset: at(m[3], `world.fields.${m[1]}`) });
	}
	const fields = [];
	const seen = new Set();
	const push = (name, offset, width) => {
		if (seen.has(name)) missing(`world.fields.${name}`, 'duplicate field');
		if (!Number.isInteger(width) || width <= 0) missing(`world.fields.${name}`, `bad width ${width}`);
		if (offset + width > bytes) missing(`world.fields.${name}`, `overruns the ${bytes}-byte World block`);
		seen.add(name);
		fields.push({ name, offset, width });
	};
	for (const m of body.matchAll(/this\.([A-Za-z][A-Za-z0-9_]*)\s*=\s*<u(8|16|32)>(this\.u(8|16|32)at\(b,\s*(O_[A-Z0-9_]+)\)|([a-z][A-Za-z0-9_]*))\s*;/g)) {
		const name = m[1];
		if (m[6]) {
			const local = locals.get(m[6]);
			if (!local) missing(`world.fields.${name}`, `parse() reads unknown local ${m[6]}`);
			push(name, local.offset, Number(m[2]) / 8);
		} else {
			push(name, at(m[5], `world.fields.${name}`), Number(m[2]) / 8);
		}
	}
	for (const m of body.matchAll(/this\.([A-Za-z][A-Za-z0-9_]*)\s*=\s*([a-z][A-Za-z0-9_]*)\s*;/g)) {
		const local = locals.get(m[2]);
		if (local) push(m[1], local.offset, local.width);
	}

	// The three colour slots and the layer mask have their own accessors; the
	// label is a byte span, not a parse() scalar. Their names come from the
	// reader's own O_* constants and labelAt member.
	const layerWidth = Number(matched(source, /u8\s+layerMask\[(\d+)\]/, 'world.fields.layers', 'layerMask width')[1]);
	for (const constantName of ['O_FG', 'O_BG', 'O_ACCENT']) {
		push(constantName.slice(2).toLowerCase(), at(constantName, constantName), 4);
	}
	push('layers', at('O_LAYERS', 'O_LAYERS'), layerWidth);
	const labelMember = matched(source, /this\.(label)At\s*=\s*(O_LABEL)\s*;/, 'world.fields.label', 'labelAt assignment');
	push(labelMember[1], at(labelMember[2], labelMember[2]), labelCap);
	if (fields.length === 0) missing('world.fields', 'parse() declared no fields');

	fields.sort((a, b) => a.offset - b.offset);
	for (let i = 1; i < fields.length; i += 1) {
		if (fields[i - 1].offset + fields[i - 1].width > fields[i].offset) {
			missing(`world.fields.${fields[i].name}`, `overlaps ${fields[i - 1].name}`);
		}
	}
	return { bytes, magic, version, labelCap, fields };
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
	const worldSource = text(root, 'as/world.ts');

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
		sourceCommit: sourceCommit(root),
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
		world: worldFacts(worldSource),
		tokens: { shifts, slots },
		shadow: { fields: shadowFields, opacityMax },
		cd: json(root, 'docs/effects/cd-effect.json'),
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
		process.stdout.write(`host-pin: wrote ${OUT_REL} (source ${derived.sourceCommit})\n`);
		return 0;
	}
	const committed = JSON.parse(readFileSync(out, 'utf8'));
	const diff = firstDiff(committed, derived);
	if (diff) {
		process.stderr.write(`host-pin --check: MISMATCH at ${diff[0]}: artefact=${JSON.stringify(diff[1])} derived=${JSON.stringify(diff[2])}\n`);
		return 1;
	}
	process.stdout.write(`host-pin --check: ${OUT_REL} matches the derivation from leafOS sources (source ${derived.sourceCommit})\n`);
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
