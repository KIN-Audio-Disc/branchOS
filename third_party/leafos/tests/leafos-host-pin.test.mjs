/* leafos-host-pin.test.mjs — the host pin is a derivation, not a handwritten file.
 *
 * Three proofs: (1) the committed artefact equals a fresh derivation and --check
 * is green; (2) changing ONE source in a /tmp scratch copy makes --check fail by
 * field name; (3) the artefact carries no absolute paths and no AS composition
 * surface. No sibling repository is read, and the live tree is never written.
 */
import assert from 'node:assert/strict';
import { execFileSync, spawnSync } from 'node:child_process';
import { copyFileSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';
import test from 'node:test';

const ROOT = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const GEN = path.join(ROOT, 'scripts', 'gen-host-pin.mjs');
const PIN_REL = 'dist/leafos-host.pin.json';
const pinPath = path.join(ROOT, PIN_REL);
const pin = JSON.parse(readFileSync(pinPath, 'utf8'));
const runGen = (args) => spawnSync(process.execPath, [GEN, ...args], { encoding: 'utf8', cwd: ROOT });

const SOURCES = [
	PIN_REL,
	'dist/leafos-core.pin.json',
	'styles/leafos.styles.json',
	'include/leafos/leafos_wasm.h',
	'include/leafos/leafos_core.h',
	'include/leafos/leafos_styles.h',
	'third_party/kin-graphics/kdp/ops/ops.json',
	'docs/effects/cd-effect.json',
	'fonts/ppneuemontreal-book/manifest.json',
	'fonts/ppneuemontreal-book/atlas.rgb',
	'fonts/ppneuemontreal-book/sepia_metrics.h',
];

test('the checked-in artefact equals a fresh derivation and --check is green', async () => {
	const { derive } = await import(pathToFileURL(GEN).href);
	assert.deepStrictEqual(derive(ROOT), pin, `${PIN_REL} is not the current derivation`);

	const check = runGen(['--root', ROOT, '--check']);
	assert.equal(check.status, 0, `host-pin --check failed: ${check.stderr}`);
	assert.match(check.stdout, /matches the derivation from leafOS sources/);
});

test('one perturbed source in a /tmp copy makes --check fail by field name', () => {
	const scratch = mkdtempSync(path.join(tmpdir(), 'leafos-host-pin-'));
	try {
		for (const rel of SOURCES) {
			const target = path.join(scratch, rel);
			mkdirSync(path.dirname(target), { recursive: true });
			copyFileSync(path.join(ROOT, rel), target);
		}
		// A git stub pins HEAD to the artefact's commit without touching the
		// live repository: any mismatch must come from the perturbed source,
		// never from a different sourceCommit.
		execFileSync('git', ['init', '-q', scratch], { stdio: 'ignore' });
		// SOURCES already copied the core pin the host pin derives from.
		writeFileSync(path.join(scratch, '.git', 'HEAD'), `${execFileSync('git', ['-C', ROOT, 'rev-parse', 'HEAD'], { encoding: 'utf8' }).trim()}\n`);

		const stylePath = path.join(scratch, 'styles', 'leafos.styles.json');
		const styles = JSON.parse(readFileSync(stylePath, 'utf8'));
		styles.host.wheel.period = pin.wheel.period + 1; // the ONE source edit
		writeFileSync(stylePath, `${JSON.stringify(styles, null, '\t')}\n`);

		const check = spawnSync(process.execPath, [GEN, '--root', scratch, '--check'], { encoding: 'utf8' });
		assert.notEqual(check.status, 0, '--check accepted a perturbed wheel period');
		assert.match(check.stderr, /host-pin --check: MISMATCH at wheel\.period:/);
		assert.doesNotMatch(check.stderr, /MISMATCH at sourceCommit/);
	} finally {
		rmSync(scratch, { recursive: true, force: true });
	}
});

test('the artefact has no absolute paths and no AS visual-composition fields', () => {
	// `tag` replaces `sourceCommit`: the host pin names the release it was derived
	// from, and the commit is derived from that tag — the field had to go for the
	// release to commit all three files together.
	const expectedKeys = ['repo', 'tag', 'contractVersion', 'panel', 'bands', 'wheel', 'state', 'tokens', 'shadow', 'cd', 'font'];
	assert.deepStrictEqual(Object.keys(pin), expectedKeys);
	assert.doesNotMatch(JSON.stringify(pin), /\/Users\/|\/home\/|\/tmp\/|\/private\/|[A-Za-z]:\\/);

	// The CD contract is included verbatim; everything else is this pin's own
	// shape, where an AS page/op/pixel surface has no business appearing.
	const forbidden = new Set(['as', 'pages', 'components', 'graphics', 'ops', 'pixels', 'frame', 'framebuffer', 'blob', 'capture', 'coverage', 'composition', 'pageCapture', 'worldCapture']);
	const walk = (value, key = '') => {
		if (key === 'cd') return;
		if (Array.isArray(value)) return value.forEach((item) => walk(item, key));
		if (value && typeof value === 'object') {
			for (const [name, child] of Object.entries(value)) {
				assert.ok(!forbidden.has(name), `host pin leaked an AS composition field: ${name}`);
				walk(child, name);
			}
		}
	};
	walk(pin);

	// THE STATE CHANNEL replaced the hand-mirrored block: the two records the
	// pinned table declares, ids and widths included, so a consumer reads one
	// table instead of a byte layout nobody could check.
	const coreNames = ['screen', 'playing', 'selection', 'media_pos', 'media_dur',
		'seek', 'scrub', 'volume', 'queue_index', 'queue_count', 'repeat',
		'pack_status', 'pack_count', 'cover_id', 'reason',
		'nav_screen', 'nav_zone', 'nav_angle_bam16', 'nav_seq', 'nav_radius',
		'nav_hit_sector', 'nav_hit_target', 'nav_hit_action'];
	const hostNames = [
		'fg', 'bg', 'accent', 'layers', 'label', 'cover',
		'media_status', 'media_release_id', 'media_track_no', 'media_pos_ms',
		'media_dur_ms', 'queue_index', 'queue_count', 'queue_repeat',
		'queue_context', 'media_refusal', 'media_audio_asset', 'media_codec',
		'media_bits', 'media_channels', 'media_rate'
	];
	assert.deepStrictEqual(pin.state.core.fields.map((field) => field.name), coreNames);
	assert.deepStrictEqual(pin.state.host.fields.map((field) => field.name), hostNames);
	const unique = (fields, from) => fields.map((field, i) => field.id === from + i);
	assert.ok(unique(pin.state.core.fields, 1).every(Boolean), 'core ids are 1..23');
	assert.ok(unique(pin.state.host.fields, 64).every(Boolean), 'host ids are 64..84');
	assert.equal(pin.state.core.op, 0xCD, 'state_core is 0xCD in KDP v5');
	assert.equal(pin.state.host.op, 0xCB, 'state_host is 0xCB');

	assert.deepStrictEqual(pin.cd, JSON.parse(readFileSync(path.join(ROOT, 'docs', 'effects', 'cd-effect.json'), 'utf8')));
	const manifest = JSON.parse(readFileSync(path.join(ROOT, 'fonts', 'ppneuemontreal-book', 'manifest.json'), 'utf8'));
	assert.deepStrictEqual(pin.font.licence, manifest.licence);
	assert.equal(pin.font.licence.embedded_grant_acknowledged, false, 'no embedding grant may be claimed');
});
