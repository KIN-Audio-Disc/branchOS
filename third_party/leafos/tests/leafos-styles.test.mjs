// leafos style-surface gates (T1, additive).
//
// Two claims, proven rather than eyeballed:
//
//  1. FONT PROVENANCE: the committed PP Neue Montreal Book artefacts under
//     fonts/ppneuemontreal-book re-hash to the sha256 values recorded in
//     styles/leafos.styles.json, and the atlas is the 232x232 MSDF the
//     table claims (not a bitmap font).
//  2. WEBSITE PARITY: styles/styles.generated.mjs carries the same values
//     as include/leafos/leafos_styles.h, compared value-by-value by parsing
//     the header's #defines (never by re-reading the table — that would be
//     a test of the generator's input, not of the two artefacts).
//
// Toolchain-free: node stdlib only (node:test, fs, crypto, path, url), so
// this gate runs everywhere npm test runs.
import assert from 'node:assert/strict';
import test from 'node:test';
import { createHash } from 'node:crypto';
import { existsSync, readFileSync } from 'node:fs';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';

const root = fileURLToPath(new URL('..', import.meta.url));
const tablePath = join(root, 'styles', 'leafos.styles.json');
const headerPath = join(root, 'include', 'leafos', 'leafos_styles.h');

const table = JSON.parse(readFileSync(tablePath, 'utf8'));
const { LEAFOS_STYLES } = await import('../styles/styles.generated.mjs');

const sha256File = (path) => {
	const h = createHash('sha256');
	h.update(readFileSync(path));
	return h.digest('hex');
};

test('styles provenance: every BAKED face hashes to its table values', () => {
	const faces = table.faces;
	assert.ok(faces['pp-neue-montreal-book'], 'the table names the Book face');
	const book = faces['pp-neue-montreal-book'];
	assert.ok(book.artefacts, 'the Book face records artefact hashes');
	for (const [name, art] of Object.entries(book.artefacts)) {
		const path = join(root, 'fonts', 'ppneuemontreal-book', name);
		assert.ok(existsSync(path), `committed artefact missing: fonts/ppneuemontreal-book/${name}`);
		const digest = sha256File(path);
		const bytes = readFileSync(path).length;
		assert.equal(bytes, art.bytes, `${name} byte size moved (${bytes} != ${art.bytes})`);
		assert.equal(
			digest,
			art.sha256,
			`${name} sha256 moved — the committed font is not the baked one`,
		);
		console.log(`provenance ${name}: bytes=${bytes} sha256=${digest}`);
	}
	// The atlas is an MSDF, not a bitmap font: the sepia manifest says so and
	// the msdf-atlas-gen descriptor agrees. Its extent is the bake's own fact.
	const manifest = JSON.parse(
		readFileSync(join(root, 'fonts', 'ppneuemontreal-book', 'manifest.json'), 'utf8'),
	);
	assert.equal(manifest.bake.atlas.type, 'msdf', 'the baked atlas is MSDF');
	assert.equal(manifest.bake.atlas.type, 'msdf', 'the baked atlas is MSDF');
	assert.equal(book.atlas.type, 'msdf', 'the table claims MSDF');
	assert.equal(book.atlas.width, manifest.bake.atlas.width, 'the table atlas width is the bake width');
	assert.equal(book.atlas.height, manifest.bake.atlas.height, 'the table atlas height is the bake height');
	const descriptor = JSON.parse(
		readFileSync(join(root, 'fonts', 'ppneuemontreal-book', 'atlas.json'), 'utf8'),
	);
	assert.equal(descriptor.atlas.width, book.atlas.width, 'atlas.json width agrees with the table');
	assert.equal(descriptor.atlas.height, book.atlas.height, 'atlas.json height agrees with the table');
	const rgbBytes = readFileSync(join(root, 'fonts', 'ppneuemontreal-book', 'atlas.rgb')).length;
	assert.equal(rgbBytes, book.atlas.width * book.atlas.height * 3, 'atlas.rgb is w*h*3 8-bit RGB, no header');
	console.log(`provenance atlas: type=msdf ${book.atlas.width}x${book.atlas.height} rgb_bytes=${rgbBytes}`);
	// EVERY baked face is verified, not just Book: a face is either baked with
	// hashes that reproduce, or explicit about not being baked. The Medium face
	// was baked 2026-11-06, so it now carries hashes like Book does.
	for (const [faceId, face] of Object.entries(faces)) {
		if (face.status === 'planned') {
			assert.equal(face.artefacts, null, `${faceId} is planned, so it must carry no hashes`);
			continue;
		}
		assert.equal(face.status, 'baked', `${faceId} must declare baked or planned`);
		assert.ok(face.artefacts, `${faceId} is baked, so it must record artefact hashes`);
		const dir = join(root, 'fonts', faceId.replace('pp-neue-montreal-', 'ppneuemontreal-'));
		for (const [name, art] of Object.entries(face.artefacts)) {
			const path = join(dir, name);
			assert.ok(existsSync(path), `committed artefact missing: ${dir}/${name}`);
			const bytes = readFileSync(path).length;
			assert.equal(bytes, art.bytes, `${faceId}/${name} byte size moved`);
			assert.equal(sha256File(path), art.sha256, `${faceId}/${name} sha256 moved`);
			console.log(`provenance ${faceId}/${name}: bytes=${bytes}`);
		}
	}
	assert.equal(
		faces['pp-neue-montreal-medium'].status,
		'baked',
		'medium is baked (it is what title/value name)',
	);
	assert.equal(
		table.type.title.face,
		'pp-neue-montreal-medium',
		'a type step names the planned face by id',
	);
});

test('styles parity: the JS mirror equals the C header value-by-value', () => {
	const header = readFileSync(headerPath, 'utf8');
	const defines = new Map();
	for (const m of header.matchAll(/^#define\s+([A-Z0-9_]+)\s+(\S+)/gm)) {
		defines.set(m[1], m[2]);
	}
	const slotOf = (name) => ({ text: 0, base: 1, selection: 2 }[name]);
	const checks = [];
	for (const [role, ref] of Object.entries(LEAFOS_STYLES.palette)) {
		const macro = `LEAFOS_STYLE_${role.toUpperCase().replace(/-/g, '_')}`;
		checks.push([`${macro}_SLOT`, slotOf(ref.slot), defines.get(`${macro}_SLOT`)]);
		checks.push([`${macro}_ALPHA`, ref.alpha, defines.get(`${macro}_ALPHA`)]);
	}
	for (const [step, spec] of Object.entries(LEAFOS_STYLES.type)) {
		const macro = `LEAFOS_STYLE_TYPE_${step.toUpperCase().replace(/-/g, '_')}`;
		checks.push([`${macro}_EM_PX`, spec.em_px, defines.get(`${macro}_EM_PX`)]);
		checks.push([`${macro}_TRACKING_Q8`, spec.tracking_q8, defines.get(`${macro}_TRACKING_Q8`)]);
		checks.push([`${macro}_OPTICAL_BOLD`, spec.optical_bold, defines.get(`${macro}_OPTICAL_BOLD`)]);
	}
	for (const [name, value] of Object.entries(LEAFOS_STYLES.metrics)) {
		if (name === 'comment') continue;
		const macro = `LEAFOS_STYLE_${name.toUpperCase().replace(/-/g, '_')}`;
		checks.push([macro, value, defines.get(macro)]);
	}
	for (const [name, value] of Object.entries(LEAFOS_STYLES.motion)) {
		if (name === 'comment') continue;
		const macro = `LEAFOS_STYLE_${name.toUpperCase().replace(/-/g, '_')}`;
		checks.push([macro, value, defines.get(macro)]);
	}
	checks.push(['LEAFOS_STYLE_SLOT_TEXT', 0, defines.get('LEAFOS_STYLE_SLOT_TEXT')]);
	checks.push(['LEAFOS_STYLE_SLOT_BASE', 1, defines.get('LEAFOS_STYLE_SLOT_BASE')]);
	checks.push(['LEAFOS_STYLE_SLOT_SELECTION', 2, defines.get('LEAFOS_STYLE_SLOT_SELECTION')]);
	checks.push(['LEAFOS_STYLE_SLOT_COUNT', 3, defines.get('LEAFOS_STYLE_SLOT_COUNT')]);
	assert.ok(checks.length > 0, 'the comparison set is non-empty');
	let compared = 0;
	for (const [macro, js, c] of checks) {
		assert.ok(c !== undefined, `C header is missing ${macro}`);
		// Slot macros alias the slot macros (LEAFOS_STYLE_INK_SLOT is
		// LEAFOS_STYLE_SLOT_TEXT, not a bare number): resolve one level,
		// then every compared value is a number on both sides.
		const resolved = defines.get(c) ?? c;
		assert.equal(Number(resolved), js, `${macro}: JS mirror ${js} != C header ${c}`);
		compared += 1;
	}
	console.log(`parity: compared ${compared} values, JS mirror == C header`);
	assert.equal(LEAFOS_STYLES.slots.text, 0, 'three slots, text is 0');
	assert.equal(LEAFOS_STYLES.slots.base, 1, 'three slots, base is 1');
	assert.equal(LEAFOS_STYLES.slots.selection, 2, 'three slots, selection is 2');
	assert.equal(Object.keys(LEAFOS_STYLES.slots).filter((k) => k !== 'comment').length, 3, 'no fourth colour');
});
