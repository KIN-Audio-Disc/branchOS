# gyrfalcon — the hardware acceleration seam (platform side)

Status: **platform-side plan, not library code.** Nothing in this document
belongs inside `gyrfalcon/`. It records what the vendor stack on this machine
actually provides, so the library's boundary is designed with the accelerator in
mind rather than retrofitted later.

Evidence: `AP510DL/AmbiqSuite_5.2.0/AmbiqSuite_5.2.0` — the **only** SDK copy
here that contains display/GPU content (verified: `mcu/{apollo330P,apollo510,apollo510L}`,
`devices/`, `third_party/ThinkSi/`, `boards/.../examples/graphics/`;
`VERSION.txt` = `release_sdk5p2p0-66487dd10`). The other four copies are
Apollo3-era AmbiqSuite 2.4.2 or stubs, and have no GPU.

## What exists

| Component | Version | Where |
|---|---|---|
| NemaGFX | 1.4.17 (2025-07) | `third_party/ThinkSi/NemaGFX_SDK/` |
| NemaDC (display controller) | 1.3.7 (2024-10) | `third_party/ThinkSi/NemaGFX_SDK/` |
| NemaGFX Extensions | — | `third_party/ThinkSi/NemaGFX_Extensions/` |
| Prebuilt GPU core | — | `config/apollo510*_nemagfx/gcc/bin/lib_nema_apollo510*_nemagfx.a` (1.7 MB) |

**The GPU core ships as binaries**: headers plus `.a`/`.lib`, no source for the
core. Headers of interest: `tsi/NemaGFX/{nema_graphics,nema_core,nema_cmdlist,
nema_raster,nema_blender,nema_font,nema_matrix3x3,nema_matrix4x4,nema_hal}.h`
and `tsi/NemaDC/{nema_dc,nema_dc_hal,nema_dc_jdi}.h`.

Licences: Ambiq `AM-BSD-EULA.txt` (BSD-3-clause style); ThinkSilicon
`docs/licenses/ThinkSi-license.txt` — MIT-equivalent, **redistributable in
binary form**. Both compatible with what this repo already does.

## The three constraints that decide the architecture

1. **The vendor HAL allocates.** `config/apollo510_nemagfx/nema_hal.c:454`
   calls `tsi_malloc()`; `:297` initialises `tsi_malloc_init_pool_aligned()`.
   gyrfalcon is no-heap by rule, and its `-ffreestanding` build has no allocator
   at all.
   **Consequence: NemaGFX can never live inside the library.** It sits one layer
   up, in the platform, consuming gyrfalcon's packed output.
2. **The GPU is linear, with an explicit stride — no tiling.**
   `nemadc_layer_t.stride` (`nema_dc.h:242`), `nemadc_stride_size(format,width)`
   (`:404`). That is exactly the shape `c_quantize_to(c, pack, dst, dst_stride,
   dither)` now produces, which is why the packer refactor mattered.
3. **The GPU's formats are RGB565 / RGBA8888 / TSC4 / TSC6** —
   `nema_graphics.h:62-88` (`NEMA_RGBA8888 0x01`, `NEMA_RGB565 0x04`,
   `NEMA_TSC4 0x12`, `NEMA_TSC6 0x16`). Nothing in the vendor examples uses
   RGB222. The panel itself is 6-bit parallel, so **TSC6** is the
   hardware-aligned packing; RGB222 stays the correct *software* wire format
   until the panel is driven by NemaDC.

## The seam

```
   gyrfalcon (library, no heap, no vendor code)
        │  c_quantize_to(pack, dst, dst_stride, dither)
        ▼
   platform layer (owns the heap, the GPU, the panel)
        │  nemadc_layer_t { format, stride, ... }
        ▼
   NemaDC ──► panel (JDI 6-bit parallel)
```

Two things the library already gives the platform, and one it should not try to:

- **Already right:** a packing enum with RGB565 and RGBA8888, written through a
  caller-supplied destination pointer and stride. No library change is needed to
  hand the GPU a buffer.
- **Already right:** `dirty_lines` + `c_dirty_lines()` / `c_dirty_rect()`, which
  is a *subset* of what NemaDC wants (`nemadc_mip_setup(..., int
  partial_regions, ...)`, up to **16** `(start,end)` line pairs —
  `NemaDC/nema_dc_jdi.h:91`; plus `nemadc_jdi_send_one_frame(int starty)` at
  `:97`). The platform can do better than the library's line bitmap, and should.
- **Do not add:** a GPU backend, a `gyrfalcon_gpu.c`, or an "accel hook" in the
  library. The library's job ends at a packed buffer and a change set.

## Panel driver reality check

`devices/am_devices_dc_jdi_sharp.{c,h}` is a JDI/Sharp memory-LCD driver built
on NemaDC, and it exists specifically for this panel family:
`am_devices_dc_jdi_sharp_timer_start()` drives the VA/VCOM square waves
(`.h:112`) with `SHARP_VA_VCOM_TIMER 7` / `SHARP_VA_VCOM_FREQUENCY 60`
(`.h:68-69`), matching the LS012B7DD06A datasheet's fVCOM requirement.
The interface is parallel 6-bit (`DISP_INTERFACE_JDI`,
`config/apollo510_nemagfx/nema_sys_defs.h:107`; `JDI_DATAMODE_SHARP 0xA0`,
`NemaDC/nema_dc_jdi.h:46`). Two traps:

- `mcu/apollo510/hal/am_hal_dcu.h` is the **Debug Control Unit**, not a display
  controller. Nothing to do with this path.
- The transfer path is **not** SPI: MSPI/QSPI examples are for other panels.
  This one is the parallel JDI path with its own BCK/GCK/GSP/HST/BSP timing.

## What to do when

**Now (done):** library emits RGB565/RGBA8888 through a caller buffer and
stride, with a pinned golden per packing. Nothing else is blocked on hardware.

**Next, platform repo:** one `gyrfalcon-platform` consumer that takes the packed
buffer, maps it to `nemadc_layer_t`, and uses `nemadc_mip_setup` with more than
one region. That is the first place the two sides meet, and it needs no library
change.

**Later, only if measurement demands it:** a GPU path for the expensive verbs
(the CD plate at 21 ns/px, gradient fills). Decide with numbers from
`gyrfalcon-bench` on the device, not on this host.

**Explicitly not planned:** GPU-backed `c_*` verbs inside the library. If
someone proposes one, the answer is this document.
