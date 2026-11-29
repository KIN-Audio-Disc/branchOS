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
	'as/world.ts',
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
		writeFileSync(path.join(scratch, '.git', 'HEAD'), `${pin.sourceCommit}\n`);
		assert.equal(execFileSync('git', ['-C', scratch, 'rev-parse', 'HEAD'], { encoding: 'utf8' }).trim(), pin.sourceCommit);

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
	const expectedKeys = ['repo', 'sourceCommit', 'contractVersion', 'panel', 'bands', 'wheel', 'world', 'tokens', 'shadow', 'cd', 'font'];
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

	const worldNames = ['screen', 'menuPolar', 'menuLayer', 'playing', 'ringOn', 'inputType', 'inputCode', 'selection', 'sectorCount', 'tick', 'battery', 'packStatus', 'packCount', 'coverId', 'mediaPos', 'mediaDur', 'reason', 'hint', 'frameCount', 'fg', 'bg', 'accent', 'layers', 'labelLen', 'label'];
	assert.deepStrictEqual(pin.world.fields.map((field) => field.name), worldNames);

	assert.deepStrictEqual(pin.cd, JSON.parse(readFileSync(path.join(ROOT, 'docs', 'effects', 'cd-effect.json'), 'utf8')));
	const manifest = JSON.parse(readFileSync(path.join(ROOT, 'fonts', 'ppneuemontreal-book', 'manifest.json'), 'utf8'));
	assert.deepStrictEqual(pin.font.licence, manifest.licence);
	assert.equal(pin.font.licence.embedded_grant_acknowledged, false, 'no embedding grant may be claimed');
});
