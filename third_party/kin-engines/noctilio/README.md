# noctilio — KIN audio DSP engine (live)

Standalone, self-owned C11 DSP library: codecs, mixer, spectrogram tiles,
CassettePlayer showcase app. No CMSIS-DSP and no vendor DSP. SIMD backends:
scalar / sse / neon / mve (Cortex-M55 target). The one third-party source
tree is the vendored MP3 decoder (minimp3, CC0, `third_party/`) — private to
`libnoctilio`, no heap and no stdio in its decode path.

- Full contract: `docs/NOCTILIO_ARCHITECTURE.md`
- Albatross transport: `include/noctilio/noctilio_transport.h` and `docs/ALBATROSS.md` — a pure six-state playback transport above the track primitives; it owns status/time/key, never the queue, storage, art or a sink.
- Embedded MP3 decoder (device path: caller-supplied instance and read
  callback, interleaved S16 out, no stdio, no heap): `docs/MP3_EMBEDDED.md`
- Static-arena variant (host owns the scratch: no heap at init, render or
  shutdown; 7744 bytes for 48 kHz / 128 frames / 2 tracks): `docs/ARENA.md` —
  `noctilio_arena_bytes()` + `noctilio_init_with_arena()` in
  `include/noctilio/noctilio_arena.h`. This is what lets the engine run where
  the heap is forbidden. Gated by `test_arena` (zero allocations across the
  arena lifecycle, byte-identical golden render) and `test_arena_purity` (an
  allocator allowlist over every object in the archive: the only symbols the
  lifecycle objects reference are malloc/free in the arena's heap branch).
  Scope: the vocoder, the file codec and the spectrogram engine still
  allocate on the control path — `docs/ARENA.md` §9 names each one. `src/core/arena.c`
  is registered in the shared source list used by CMake, the wasm build and the
  parity harness (`scripts/engine-sources.mjs`).
- Build: `cmake --preset host-debug && cmake --build --preset host-debug && ctest --preset host-tests`
  (`host-sse`, `host-neon` and `host-tools` presets also exist).
- `apps/CassettePlayer/` is the Swift host showcase: the deck drives BOTH
  halves of this engine — the spectral tile pyramid (`noctilio_spectro_*`)
  for the zoomable spectrogram and waveform lane, and the playback engine
  (`noctilio_init`/`_process`, decks, crossfade, bus EQ/limiter, live
  meters) for the audio you hear. Its `.build/` cache is intentionally
  uncommitted — rebuilds from `build-c-engine.sh`.
