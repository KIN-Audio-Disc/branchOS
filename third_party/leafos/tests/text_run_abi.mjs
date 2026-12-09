// text_run_abi.mjs - the glyph-run record sizes the text and raster gates
// share. One definition, so the native runner's ABI and the wasm module's
// cannot drift apart in two test files.
export const RUN_BYTES = 14; // sizeof(lk_glyph_run_t)
export const GLYPH_BYTES = 16; // sizeof(sepia_glyph_t)
