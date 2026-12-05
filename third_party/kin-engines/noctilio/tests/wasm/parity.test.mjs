/**
 * parity.test.mjs — Node/WASM parity gate (Stage A).
 *
 * Run: node --test tests/wasm/parity.test.mjs   (from noctilio/)
 *
 * The SAME deterministic scenario runs on both sides and the outputs must
 * match sample-for-sample:
 *   host : tiny C harness (embedded below, compiled against the tree's own
 *          sources) — noctilio_init, track_load+play of a JS-written WAV,
 *          noctilio_process in fixed chunks, raw F32 stereo to a file.
 *   wasm : build/wasm/noctilio.wasm instantiated with NO imports
 *          (AudioWorklet-safe — the module must have zero imports) —
 *          nw_init, nw_track_load_pcm+play of the SAME samples as F32 PCM
 *          staged in linear memory, nw_process in the SAME chunks, F32
 *          stereo copied from memory.
 *
 * The scenario is chosen so the render is bit-deterministic on any IEEE
 * target: defaults (0 dB, centre, rate 1.0, pitch 0) take the direct
 * decode path (no resampler, no vocoder), unity gains are exact, the
 * limiter never engages (0.5 peak vs -0.3 dBFS threshold), and S16 decode
 * scales by exactly 2^-15. Only IEEE basic ops remain — identical on
 * arm64/x86_64/wasm32 — so the comparison below is memcmp-exact.
 *
 * Also asserts: a nonzero sample count, the export surface, init-state
 * transitions, meter readout vs the host harness, and the S16 I/O
 * boundary round-trip. Meters use a 2e-6 absolute tolerance (log10f may
 * differ 1 ulp between libms); AUDIO is byte-exact.
 */

import { ENGINE_SOURCES } from "../../scripts/engine-sources.mjs";
import { describe, it } from "node:test";
import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";

const REPO = path.resolve(path.dirname(new URL(import.meta.url).pathname), "..", "..");
const WASM_BIN = path.join(REPO, "build", "wasm", "noctilio.wasm");

/* Deterministic scenario. */
const SAMPLE_RATE = 48000;
const CHUNK = 256;
const FRAMES = 4096;
const FREQ_L = 440;
const FREQ_R = 660;
const AMP = 0.5; /* peak: safely below the -0.3 dBFS limiter threshold */

/* Engine sources, scalar backend — the SAME list the wasm build uses
 * (scripts/engine-sources.mjs). This used to be a copy, and the copy drifted:
 * arena.c was added to the engine and to the wasm build, not here, so the host
 * reference harness failed to link with _noc_scratch_apply undefined while
 * ctest stayed green. One list, imported, cannot drift. */

const REQUIRED_EXPORTS = [
  "memory",
  "nw_init",
  "nw_shutdown",
  "nw_is_initialised",
  "nw_track_load",
  "nw_track_load_pcm",
  "nw_track_play",
  "nw_process",
  "nw_output_ptr",
  "nw_output_capacity",
  "nw_scratch_ptr",
  "nw_scratch_bytes",
  "nw_s16_to_f32",
  "nw_f32_to_s16",
  "nw_bus_set_volume",
  "nw_bus_set_balance",
  "nw_meter_reset",
  "nw_correlation",
  "nw_levels",
  "nw_transport_init",
  "nw_transport_load",
  "nw_transport_play",
  "nw_transport_pause",
  "nw_transport_stop",
  "nw_transport_tick",
  "nw_transport_seek",
  "nw_transport_report_duration",
  "nw_transport_unavailable",
  "nw_transport_status",
  "nw_transport_has_track",
  "nw_transport_release_id",
  "nw_transport_track_no",
  "nw_transport_position_ms",
  "nw_transport_duration_ms",
  "nw_transport_error",
];

/* Host reference harness: same calls, same chunking, raw F32 out. */
const HARNESS_C = `
#include "noctilio/noctilio.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int main(int argc, char **argv) {
    if (argc != 5) { fprintf(stderr, "usage: ref <wav> <out> <frames> <chunk>\\n"); return 2; }
    const char *wav = argv[1];
    const char *out = argv[2];
    uint32_t frames = (uint32_t)strtoul(argv[3], 0, 10);
    uint32_t chunk = (uint32_t)strtoul(argv[4], 0, 10);
    noctilio_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.sample_rate = 48000;
    cfg.buffer_frames = (uint16_t)chunk;
    cfg.max_tracks = 2;
    if (noctilio_init(&cfg) != NOCTILIO_OK) { fprintf(stderr, "ref: init failed\\n"); return 1; }
    if (noctilio_track_load(0, wav) != NOCTILIO_OK) { fprintf(stderr, "ref: load failed\\n"); return 1; }
    if (noctilio_track_play(0) != NOCTILIO_OK) { fprintf(stderr, "ref: play failed\\n"); return 1; }
    FILE *fp = fopen(out, "wb");
    if (!fp) { fprintf(stderr, "ref: cannot open out\\n"); return 1; }
    noctilio_stereo_f32_t *buf = (noctilio_stereo_f32_t *)malloc((size_t)chunk * sizeof(*buf));
    if (!buf) { fprintf(stderr, "ref: nomem\\n"); return 1; }
    uint32_t done = 0;
    while (done < frames) {
        uint32_t n = frames - done;
        if (n > chunk) n = chunk;
        if (noctilio_process(buf, n) != NOCTILIO_OK) { fprintf(stderr, "ref: process failed\\n"); return 1; }
        if (fwrite(buf, sizeof(*buf), n, fp) != n) { fprintf(stderr, "ref: write failed\\n"); return 1; }
        done += n;
    }
    fclose(fp);
    free(buf);
    float c = 0, rl = 0, rr = 0, pl = 0, pr = 0;
    int rc1 = (int)noctilio_bus_correlation(&c);
    int rc2 = (int)noctilio_bus_levels(&rl, &rr, &pl, &pr);
    printf("PARITY corr=%.9g rms_l=%.9g rms_r=%.9g peak_l=%.9g peak_r=%.9g rc=%d/%d frames=%u\\n",
           (double)c, (double)rl, (double)rr, (double)pl, (double)pr, rc1, rc2, frames);
    noctilio_shutdown();
    return 0;
}
`;

/** Canonical 16-bit PCM stereo WAV, deterministic sine content. */
function writeToneWav(file, frames) {
  const data = Buffer.alloc(frames * 4);
  for (let i = 0; i < frames; i++) {
    const t = i / SAMPLE_RATE;
    const l = Math.round(AMP * 32767 * Math.sin((2 * Math.PI * FREQ_L * t)));
    const r = Math.round(AMP * 32767 * Math.sin((2 * Math.PI * FREQ_R * t)));
    data.writeInt16LE(Math.max(-32768, Math.min(32767, l)), i * 4);
    data.writeInt16LE(Math.max(-32768, Math.min(32767, r)), i * 4 + 2);
  }
  const hdr = Buffer.alloc(44);
  hdr.write("RIFF", 0);
  hdr.writeUInt32LE(36 + data.length, 4);
  hdr.write("WAVE", 8);
  hdr.write("fmt ", 12);
  hdr.writeUInt32LE(16, 16);
  hdr.writeUInt16LE(1, 20); // PCM
  hdr.writeUInt16LE(2, 22); // stereo
  hdr.writeUInt32LE(SAMPLE_RATE, 24);
  hdr.writeUInt32LE(SAMPLE_RATE * 4, 28);
  hdr.writeUInt16LE(4, 32);
  hdr.writeUInt16LE(16, 34);
  hdr.write("data", 36);
  hdr.writeUInt32LE(data.length, 40);
  fs.writeFileSync(file, Buffer.concat([hdr, data]));
}

describe("noctilio.wasm parity (Stage A)", () => {
  it("WASM noctilio_process output equals host output sample-for-sample", async () => {
    assert.ok(fs.existsSync(WASM_BIN), `${WASM_BIN} not found — run: node scripts/build-noctilio-wasm.mjs`);
    const tmp = fs.mkdtempSync(path.join(os.tmpdir(), "nw-parity-"));

    /* 1. Stimulus: one WAV, shared by both sides. */
    const wav = path.join(tmp, "tone.wav");
    writeToneWav(wav, FRAMES);

    /* 2. Host reference: compile the tree's own sources + harness. */
    const cc = process.env.CC || "cc";
    const harnessC = path.join(tmp, "parity_ref.c");
    const harnessBin = path.join(tmp, "parity_ref");
    const hostOut = path.join(tmp, "host.f32");
    fs.writeFileSync(harnessC, HARNESS_C);
    try {
      execFileSync(
        cc,
        ["-O1", "-I", path.join(REPO, "include"), "-I", path.join(REPO, "src"), ...ENGINE_SOURCES.map((s) => path.join(REPO, s)), harnessC, "-o", harnessBin, "-lm"],
        { encoding: "utf8", stdio: "pipe" },
      );
    } catch (e) {
      const detail = [e.stdout, e.stderr].filter(Boolean).join("\n");
      assert.fail(`host reference build failed (missing tool: ${cc} C compiler):\n${detail}`);
    }
    const hostLog = execFileSync(harnessBin, [wav, hostOut, String(FRAMES), String(CHUNK)], { encoding: "utf8" });
    const m = /PARITY corr=(\S+) rms_l=(\S+) rms_r=(\S+) peak_l=(\S+) peak_r=(\S+) rc=(\S+) frames=(\d+)/.exec(hostLog);
    assert.ok(m, `host harness printed no PARITY line: ${hostLog}`);
    const host = {
      corr: parseFloat(m[1]),
      rmsL: parseFloat(m[2]),
      rmsR: parseFloat(m[3]),
      peakL: parseFloat(m[4]),
      peakR: parseFloat(m[5]),
      rc: m[6],
      frames: parseInt(m[7], 10),
    };
    assert.equal(host.rc, "0/0");
    assert.equal(host.frames, FRAMES);
    const hostBytes = fs.readFileSync(hostOut);
    assert.equal(hostBytes.length, FRAMES * 8, "host output size");
    const sampleCount = hostBytes.length / 4;
    assert.ok(sampleCount > 0, "sample count must be nonzero");
    assert.ok(hostBytes.some((b) => b !== 0), "host output must contain nonzero audio");

    /* 3. WASM side: same config, same samples via PCM, same chunking. */
    const wasmBytes = fs.readFileSync(WASM_BIN);
    const wasmModule = new WebAssembly.Module(wasmBytes);
    const wasmImports = WebAssembly.Module.imports(wasmModule);
    assert.equal(
      wasmImports.length,
      0,
      `noctilio.wasm must be import-free, got: ${JSON.stringify(wasmImports)}`,
    );
    const instance = await WebAssembly.instantiate(wasmModule);
    const ex = instance.exports;
    for (const name of REQUIRED_EXPORTS) assert.ok(ex[name], `missing export: ${name}`);

    const memU8 = () => new Uint8Array(ex.memory.buffer);
    const memF32 = () => new Float32Array(ex.memory.buffer);
    const memDV = () => new DataView(ex.memory.buffer);
    const writeString = (s) => {
      const ptr = Number(ex.nw_scratch_ptr());
      const u8 = memU8();
      assert.ok(ptr + s.length + 1 <= u8.length, "scratch too small for path");
      for (let i = 0; i < s.length; i++) u8[ptr + i] = s.charCodeAt(i);
      u8[ptr + s.length] = 0;
      return { ptr, len: s.length };
    };

    assert.equal(ex.nw_is_initialised(), 0, "starts uninitialised");
    assert.equal(ex.nw_init(SAMPLE_RATE, CHUNK, 2), 0, "nw_init");
    assert.equal(ex.nw_is_initialised(), 1, "initialised after nw_init");
    assert.equal(Number(ex.nw_output_capacity()), 4096, "output capacity");
    ex.nw_meter_reset();

    /* PCM transport: the EXACT S16 tone values as F32 (s16 * 2^-15 is
     * exact in binary, so this matches the host WAV decode bit-for-bit).
     * The path transport stays exported but unimplemented on the web
     * build — assert it fails loudly instead of touching a filesystem. */
    const p = writeString("/work/tone.wav");
    /* NOT_IMPLEMENTED == 7: the path codec is stubbed out of the web
     * build (no filesystem), so a well-formed path load fails loudly. */
    assert.equal(ex.nw_track_load(0, p.ptr, p.len), 7, "nw_track_load is NOT_IMPLEMENTED on web");
    const pcmPtr = Number(ex.nw_scratch_ptr());
    assert.ok(pcmPtr + FRAMES * 8 <= memU8().length, "scratch fits the PCM staging");
    const pcm = new Float32Array(FRAMES * 2);
    for (let i = 0; i < FRAMES; i++) {
      const t = i / SAMPLE_RATE;
      const l = Math.round(AMP * 32767 * Math.sin(2 * Math.PI * FREQ_L * t));
      const r = Math.round(AMP * 32767 * Math.sin(2 * Math.PI * FREQ_R * t));
      pcm[i * 2] = Math.max(-32768, Math.min(32767, l)) / 32768;
      pcm[i * 2 + 1] = Math.max(-32768, Math.min(32767, r)) / 32768;
    }
    memF32().set(pcm, pcmPtr / 4);
    assert.equal(ex.nw_track_load_pcm(0, pcmPtr, FRAMES, SAMPLE_RATE, 2), 0, "nw_track_load_pcm");
    assert.equal(ex.nw_track_play(0), 0, "nw_track_play");

    const wasmOut = Buffer.alloc(FRAMES * 8);
    const outPtr = Number(ex.nw_output_ptr());
    let done = 0;
    while (done < FRAMES) {
      const n = Math.min(CHUNK, FRAMES - done);
      assert.equal(ex.nw_process(n), 0, `nw_process chunk @${done}`);
      /* Fresh view each chunk: the buffer is stable, but views must not
       * outlive a potential memory growth. */
      const chunkBytes = Buffer.from(memU8().slice(outPtr, outPtr + n * 8));
      chunkBytes.copy(wasmOut, done * 8);
      done += n;
    }

    /* 4. Sample-for-sample: byte-exact across the whole render. */
    assert.ok(wasmOut.equals(hostBytes), "WASM output differs from host output");
    console.log(`parity: ${sampleCount} samples (${FRAMES} stereo frames) match exactly`);

    /* 5. Meter readout vs the host harness (log10f may differ 1 ulp). */
    const mPtr = Number(ex.nw_scratch_ptr());
    assert.equal(ex.nw_correlation(mPtr), 0, "nw_correlation rc");
    assert.equal(ex.nw_levels(mPtr + 16), 0, "nw_levels rc");
    const f = memF32();
    const wCorr = f[mPtr / 4];
    const wRmsL = f[mPtr / 4 + 4];
    const wRmsR = f[mPtr / 4 + 5];
    const wPeakL = f[mPtr / 4 + 6];
    const wPeakR = f[mPtr / 4 + 7];
    for (const v of [wCorr, wRmsL, wRmsR, wPeakL, wPeakR]) assert.ok(Number.isFinite(v), "meter finite");
    assert.ok(wCorr >= -1 && wCorr <= 1, "correlation in range");
    assert.equal(Math.fround(wCorr), Math.fround(host.corr), "correlation exact (f32)");
    assert.equal(Math.fround(wPeakL), Math.fround(host.peakL), "peak L exact (f32)");
    assert.equal(Math.fround(wPeakR), Math.fround(host.peakR), "peak R exact (f32)");
    assert.ok(Math.abs(wRmsL - host.rmsL) < 2e-6, `rms L close (wasm ${wRmsL} host ${host.rmsL})`);
    assert.ok(Math.abs(wRmsR - host.rmsR) < 2e-6, `rms R close (wasm ${wRmsR} host ${host.rmsR})`);

    /* 6. S16 boundary: converters round-trip in the scratch region. */
    const sPtr = Number(ex.nw_scratch_ptr()) + 4096;
    const u8 = memU8();
    const dv = memDV();
    const s16 = [0, 16384, -16384, 32767, -32768, 12345, -12345, 1];
    s16.forEach((v, i) => dv.setInt16(sPtr + i * 2, v, true));
    ex.nw_s16_to_f32(sPtr + 64, sPtr, s16.length);
    const f32 = memF32();
    s16.forEach((v, i) => assert.equal(f32[(sPtr + 64) / 4 + i], v / 32768, `s16->f32[${i}]`));
    ex.nw_f32_to_s16(sPtr + 128, sPtr + 64, s16.length);
    s16.forEach((v, i) => assert.equal(dv.getInt16(sPtr + 128 + i * 2, true), v, `f32->s16[${i}]`));

    ex.nw_shutdown();
    assert.equal(ex.nw_is_initialised(), 0, "shut down cleanly");

    fs.rmSync(tmp, { recursive: true, force: true });
  });

  it("Albatross nw_transport_* exports follow the six-state table", async () => {
    /* Fresh instance: the transport is one module-level state value, and no
     * audio engine init is needed to exercise it. The sample-exact test above
     * is untouched; this one only checks the int32 transport surface. */
    assert.ok(fs.existsSync(WASM_BIN), `${WASM_BIN} not found — run: node scripts/build-noctilio-wasm.mjs`);
    const wasmModule = new WebAssembly.Module(fs.readFileSync(WASM_BIN));
    assert.equal(WebAssembly.Module.imports(wasmModule).length, 0, "transport module must be import-free");
    const ex = (await WebAssembly.instantiate(wasmModule)).exports;
    for (const name of REQUIRED_EXPORTS) assert.ok(ex[name], `missing export: ${name}`);

    const IDLE = 0, LOADING = 1, PLAYING = 2, PAUSED = 3, ENDED = 4, UNAVAILABLE = 5;
    const OK = 0, PARAM = 2; /* NOCTILIO_OK / NOCTILIO_ERR_PARAM */

    assert.equal(ex.nw_transport_init(), OK, "nw_transport_init");
    assert.equal(ex.nw_transport_status(), IDLE, "starts idle");
    assert.equal(ex.nw_transport_has_track(), 0, "idle has no track");
    assert.equal(ex.nw_transport_duration_ms(), -1, "idle duration is unknown");
    assert.equal(ex.nw_transport_error(), 0, "idle has no refusal code");

    /* loading -> play, with the canonical (release_id, track_no) key. */
    assert.equal(ex.nw_transport_load(42, 3, 100), OK, "nw_transport_load");
    assert.equal(ex.nw_transport_status(), LOADING, "loaded track is loading");
    assert.equal(ex.nw_transport_has_track(), 1, "loaded track is present");
    assert.equal(ex.nw_transport_release_id(), 42, "release_id readback");
    assert.equal(ex.nw_transport_track_no(), 3, "track_no readback");
    assert.equal(ex.nw_transport_position_ms(), 0, "load resets position");
    assert.equal(ex.nw_transport_duration_ms(), 100, "duration readback");
    assert.equal(ex.nw_transport_play(), OK, "nw_transport_play from loading");
    assert.equal(ex.nw_transport_status(), PLAYING, "loading -> playing");
    assert.equal(ex.nw_transport_position_ms(), 0, "play does not advance");

    /* playing -> pause, and a tick while paused is inert. */
    assert.equal(ex.nw_transport_tick(60), OK, "nw_transport_tick");
    assert.equal(ex.nw_transport_position_ms(), 60, "tick advances");
    assert.equal(ex.nw_transport_pause(), OK, "nw_transport_pause");
    assert.equal(ex.nw_transport_status(), PAUSED, "playing -> paused");
    assert.equal(ex.nw_transport_tick(10), OK, "tick in paused");
    assert.equal(ex.nw_transport_position_ms(), 60, "paused tick is a no-op");
    assert.equal(ex.nw_transport_play(), OK, "resume from paused");
    assert.equal(ex.nw_transport_status(), PLAYING, "paused -> playing");

    /* Nonsense args answer PARAM and leave the one state value untouched. */
    assert.equal(ex.nw_transport_tick(-1), PARAM, "negative tick refused");
    assert.equal(ex.nw_transport_seek(-1), PARAM, "negative seek refused");
    assert.equal(ex.nw_transport_load(42, 0, 100), PARAM, "track_no 0 refused");
    assert.equal(ex.nw_transport_load(42, 65536, 100), PARAM, "track_no overflow refused");
    assert.equal(ex.nw_transport_report_duration(-2), PARAM, "duration < -1 refused");
    assert.equal(ex.nw_transport_unavailable(65536), PARAM, "error overflow refused");
    assert.equal(ex.nw_transport_status(), PLAYING, "nonsense args did not change status");
    assert.equal(ex.nw_transport_position_ms(), 60, "nonsense args did not move");
    assert.equal(ex.nw_transport_duration_ms(), 100, "nonsense args did not change duration");
    assert.equal(ex.nw_transport_error(), 0, "nonsense args did not set a refusal code");

    /* Tick exactly to the end; ended ticks are inert, ended play restarts. */
    assert.equal(ex.nw_transport_tick(40), OK, "tick to duration");
    assert.equal(ex.nw_transport_status(), ENDED, "tick reaches ended");
    assert.equal(ex.nw_transport_position_ms(), 100, "ends exactly at duration");
    assert.equal(ex.nw_transport_tick(1), OK, "tick in ended");
    assert.equal(ex.nw_transport_position_ms(), 100, "ended tick is a no-op");
    assert.equal(ex.nw_transport_play(), OK, "play from ended");
    assert.equal(ex.nw_transport_status(), PLAYING, "ended -> playing");
    assert.equal(ex.nw_transport_position_ms(), 0, "ended play restarts at 0");

    assert.equal(ex.nw_transport_report_duration(-1), OK, "duration -1 is unknown");
    assert.equal(ex.nw_transport_duration_ms(), -1, "unknown duration readback");
    assert.equal(ex.nw_transport_report_duration(100), OK, "duration is reportable again");
    assert.equal(ex.nw_transport_duration_ms(), 100, "duration restored");

    /* UNAVAILABLE ignores play/pause/tick/seek; stop still clears it. */
    assert.equal(ex.nw_transport_unavailable(7), OK, "nw_transport_unavailable");
    assert.equal(ex.nw_transport_status(), UNAVAILABLE, "transport is unavailable");
    assert.equal(ex.nw_transport_error(), 7, "refusal code readback");
    assert.equal(ex.nw_transport_play(), OK, "play while unavailable");
    assert.equal(ex.nw_transport_pause(), OK, "pause while unavailable");
    assert.equal(ex.nw_transport_tick(10), OK, "tick while unavailable");
    assert.equal(ex.nw_transport_seek(10), OK, "seek while unavailable");
    assert.equal(ex.nw_transport_status(), UNAVAILABLE, "unavailable ignores all four verbs");
    assert.equal(ex.nw_transport_position_ms(), 0, "unavailable position unchanged");
    assert.equal(ex.nw_transport_stop(), OK, "nw_transport_stop");
    assert.equal(ex.nw_transport_status(), IDLE, "stop clears to idle");
    assert.equal(ex.nw_transport_has_track(), 0, "stop clears the track");
    assert.equal(ex.nw_transport_error(), 0, "stop clears the refusal code");
    assert.equal(ex.nw_transport_duration_ms(), -1, "stop restores unknown duration");
  });
});
