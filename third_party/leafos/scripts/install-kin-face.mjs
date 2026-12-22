// install-kin-face.mjs — install a sepia bake into leafos/fonts/<face>.
//
// The bake half (OTF -> sepia_metrics.h + atlas.rgb) lives in kin-engines
// (sepia/tools/fontbake/bake-kin.sh). This script is the leafos half:
// copy the four committed artefacts, record their sizes/hashes in
// styles/leafos.styles.json (the provenance gate the JS test re-hashes),
// regenerate leafos_styles.h + styles.generated.mjs. It never edits page.c
// or CMakeLists directly, and it no longer embeds the icon atlas into src/.
//
// Usage:
//   node scripts/install-kin-face.mjs <bake-dir> [--face kin-icons]
//        [--fonts-dir <dir>] [--no-genstyles]
//
//   <bake-dir>     a fontbake output dir (sepia_metrics.h, atlas.rgb,
//                  atlas.json, manifest.json)
//   --face         faces-table id (default: kin-icons)
//   --fonts-dir    fonts root (default: ./fonts)
//   --no-genstyles skip genstyles.py (styles+copy only)
//
// The faces entry is rewritten from the bake manifest (atlas w/h, licence)
// plus recomputed hashes — nothing is copied from the old JSON text.
import { execFileSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { copyFileSync, existsSync, mkdirSync, readFileSync, statSync, writeFileSync } from 'node:fs';
import { join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const root = fileURLToPath(new URL('..', import.meta.url));
const args = process.argv.slice(2);
function opt(name, def) {
	const i = args.indexOf(name);
	return i !== -1 ? args[i + 1] : def;
}
const face = opt('--face', 'kin-icons');
const fontsDir = resolve(opt('--fonts-dir', join(root, 'fonts')));
const doGenstyles = !args.includes('--no-genstyles');
const flagsWithValue = new Set(['--face', '--fonts-dir']);
const bakeDir = args.find((a, i) => !a.startsWith('--') && (i === 0 || !flagsWithValue.has(args[i - 1])));
if (!bakeDir) {
	console.error('usage: node scripts/install-kin-face.mjs <bake-dir> [--face kin-icons]');
	process.exit(2);
}

const bake = resolve(bakeDir);
for (const f of ['sepia_metrics.h', 'atlas.rgb', 'atlas.json', 'manifest.json']) {
	if (!existsSync(join(bake, f))) {
		console.error(`install-kin-face: bake artefact missing: ${bake}/${f}`);
		console.error('  Bake it first: kin-engines/sepia/tools/fontbake/bake-kin.sh');
		process.exit(2);
	}
}
// 1. copy verbatim
const dest = join(fontsDir, face);
mkdirSync(dest, { recursive: true });
for (const f of ['sepia_metrics.h', 'atlas.rgb', 'atlas.json', 'manifest.json']) {
	copyFileSync(join(bake, f), join(dest, f));
}
// 2. hashes + atlas/licence from manifest
const manifest = JSON.parse(readFileSync(join(bake, 'manifest.json'), 'utf8'));
const h = {};
for (const f of ['sepia_metrics.h', 'atlas.rgb']) {
	const b = readFileSync(join(dest, f));
	h[f] = { bytes: b.length, sha256: createHash('sha256').update(b).digest('hex') };
}
const atlas = manifest.bake?.atlas ?? {};
const atlasW = atlas.width ?? 60;
const atlasH = atlas.height ?? 60;
const licence = manifest.licence?.id ?? 'KIN-original-plentynights-lab';
// 3. faces table (preserve other faces / keys; rewrite this face's entry)
const stylesPath = join(root, 'styles', 'leafos.styles.json');
const styles = JSON.parse(readFileSync(stylesPath, 'utf8'));
styles.faces = styles.faces ?? {};
styles.faces[face] = {
	comment: `KIN transport icons baked from ${manifest.input?.file ?? 'KINfont-Regular.otf'} (Glyphs export) via sepia fontbake: U+E001-U+E006, copied verbatim under fonts/${face}. The hashes are the provenance gate: the JS test re-hashes the committed files against these values.`,
	status: 'baked',
	artefacts: h,
	atlas: { type: 'msdf', width: atlasW, height: atlasH },
	licence
};
writeFileSync(stylesPath, JSON.stringify(styles, null, '\t') + '\n');
// 4. genstyles (C header + JS mirror)
if (doGenstyles) {
	execFileSync('python3', [join(root, 'tools', 'genstyles', 'genstyles.py')], { stdio: 'inherit' });
}
console.log(`install-kin-face: OK fonts/${face} atlas ${atlasW}x${atlasH} metrics ${h['sepia_metrics.h'].bytes}B sha ${h['sepia_metrics.h'].sha256.slice(0, 12)}...`);
console.log('  next: npm test; the core artefact is pinned (AS World), and only the creative guest is rebuilt by node scripts/build-creative-guest.mjs');
