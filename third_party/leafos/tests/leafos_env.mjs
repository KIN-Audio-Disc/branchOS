// leafos_env.mjs - the paths every leafos node gate derives from the repo root.
import { join } from 'node:path';
import { root } from './harness.mjs';

export const srcDir = root;
export const buildDir = join(root, 'build');
// The text rows live in their own C binary after the test_core.c split.
export const runnerBin = join(buildDir, 'leafos-core-text-tests');
export const wasmArtifact = join(root, 'dist', 'leafos-core.wasm');
export const rasterBin = join(buildDir, 'leafos-text-raster-tests');
// The PINNED catalog fixture and its release count: one image, read by the
// pack, browse, audio and record gates.
export const PACK_FIXTURE = join(root, 'third_party', 'kin-engines', 'pica', 'fixtures', 'catalog.seed.pack');
export const PACK_RELEASES = 10;
