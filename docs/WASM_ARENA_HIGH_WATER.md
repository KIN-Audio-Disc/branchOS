---
kind: report
---

# WASM linear arena high-water measurement (telemetry only)

**STATUS: runtime high water NOT YET MEASURED — pending owner flash.** This change
adds counters and a read procedure only. No probe was opened, no device was
flashed, and no runtime byte count is claimed here.

## What changed

`platform/wasm/wamr/wamr_platform.c` now keeps two `uint32_t` counters beside the
first-fit free list (`platform/wasm/wamr/wamr_platform.c:46-55`):

- `s_arena_committed_bytes` — arena bytes committed by live blocks, counted as
  `sizeof(wasm_arena_block_t) + block->size` (header **and** payload), using the
  16-byte block header defined at `platform/wasm/wamr/wamr_platform.c:37-44`.
- `s_arena_high_water_bytes` — the largest value the committed counter has
  reached since `arena_init`.

Updates happen only after a successful `arena_alloc`
(`platform/wasm/wamr/wamr_platform.c:124-134`) and after a successful
`arena_free` (`platform/wasm/wamr/wamr_platform.c:152-158`); the peak is never
reduced. `arena_resize` goes through those same two paths
(`platform/wasm/wamr/wamr_platform.c:175-180`), so a grow by alloc/copy/free
nets out in the current counter while leaving the transient overlap in the
peak. Both counters are set to zero on first init
(`platform/wasm/wamr/wamr_platform.c:66-71`); they are bounded by the 512 KiB
arena (`platform/wasm/wamr/wamr_platform.c:31`), and the updates saturate at
that bound rather than overflowing. Allocation, free, coalescing, `memset`,
magic values, alignment, arena size and WAMR configuration are untouched
(`platform/wasm/wamr/wamr_platform.c:86-98`, `:100-141`, `:143-173`).

The named, externally linked queries are
`wasm_arena_committed_bytes(void)` and `wasm_arena_high_water_bytes(void)`
(`platform/wasm/wamr/wamr_platform.c:57-64`). They are declared in the same
translation unit; no public header was added. The host read procedure below
reads the counter symbols directly, because calling a C function through a
debugger is not part of the safe BLE diagnostic path.

**No host-compilable counter test was added.** A host syntax-only compile of
this platform file fails on its platform-only dependencies first
(`platform_internal.h`, `nsx_mem.h`, then the Ambiq device header):
`cc -fsyntax-only -Ithird_party/wamr/core/iwasm/include
-Ithird_party/wamr/core/shared/platform/include
-Ithird_party/wamr/core/shared/platform/darwin
platform/wasm/wamr/wamr_platform.c` →
`platform/wasm/wamr/wamr_platform.c:6:10: fatal error: 'nsx_mem.h' file not found`.
Making it host-testable would need stubs for those layers or a second copy of
the allocator; both are out of this change's contract, so no duplicate model
was written and the runtime number stays pending.

## Static upper bound — arithmetic, not a measurement

| Quantity | Value | Basis |
|---|---:|---|
| WASM page | 65,536 B | `MEMORY_PAGE_SIZE = 0x10000` at `third_party/wamr/core/iwasm/include/wasm_c_api.h:633` |
| Pinned guest initial / max pages | 2 / 2 (fixed) | `src/generated/guest_wasm.inc:21-22`, sha256 at `:19`, bytes 45,278 at `:18`; re-derived by `tools/check_generated.py` |
| One guest instance, linear-memory payload | 2 × 65,536 = **131,072 B** | page size × pinned pages |
| Two instances during hot reload | 2 × 131,072 = **262,144 B** | new instance is created before the old is destroyed (`src/wasm_engine.c:607-631`); arena rationale at `platform/wasm/wamr/wamr_platform.c:27-29` |
| Arena | **524,288 B** | `platform/wasm/wamr/wamr_platform.c:31-35` |
| Static headroom inside the arena | 524,288 − 262,144 = **262,144 B** | arithmetic on the rows above |

The pinned creative guest requests a zero-byte app heap
(`src/creative_guest.c:552-558`, `src/creative_guest.h:50-51`), so its linear
memory stays at the pinned 2/2 pages. Uncertainties in the bound: block
headers (at least 2 × 16 B for two live blocks, more if splits occur;
`platform/wasm/wamr/wamr_platform.c:37-44`, `:108-117`) and WAMR bookkeeping
outside `os_mmap` — runtime metadata is served from a separate 224 KiB pool
(`platform/wasm/wamr/wamr_platform.c:12-18`, `src/wasm_engine.c:17`, `:41`).
The separate `wasm_engine` loader instantiates with a 32 KiB app heap
(`src/wasm_engine.c:19`, `:607-608`); that is a different module path and is
not part of this pinned-guest bound. None of these uncertainties has been
measured on hardware by this change.

## Static bound vs measured high water

The **static upper bound** is a worst-case number derived from pinned module
limits: it says what *cannot be exceeded* by the pinned guest's linear memory,
not what the device ever used. The **measured high water** is the largest
`s_arena_committed_bytes` observed on a specific flashed image after a
specific boot/hot-reload sequence. It is the runtime fact and can be smaller
than the bound (only one instance ever live, no growth, different payload
path) or larger than the 262,144 B payload bound only through counted headers,
splits or another `os_mmap` caller. The bound must never be reported as the
measurement, and the measurement is currently **pending**.

## Owner-gated read procedure (NOT run by this change)

The probe steps require the owner's elevated hardware access
(`AGENTS.md`, "J-Link hardware access"). Both tools below drive J-Link and are
owner-run (`tools/cm4_readmem.py:1-12`, `tools/wasm_hot_reload.py:1-6`).

1. Flash the image built from this tree; use that **same** ELF and its `.map`
   for symbol resolution (`tools/devtools.py:141-159`). Example addresses from
   the gate build were `s_arena_high_water_bytes` = `0x2001b4ac` and
   `s_arena_committed_bytes` = `0x2001b4b0` (`arm-none-eabi-nm -n
   build/gcc-debug/ap510dl_template`); re-resolve them for the flashed build,
   never reuse these numbers.

   ```
   cd /Volumes/SanDisk/KIN/FIRMWARE/AP510DL_TEMPLATE
   python3 -c 'import sys; sys.path.insert(0,"tools"); from devtools import symbol_address; e="build/gcc-debug/ap510dl_template"; [print(n, hex(symbol_address(e,n))) for n in ("s_arena_committed_bytes","s_arena_high_water_bytes")]'
   ```

2. Read both counters as 32-bit little-endian words through the safe CM4
   READ_MEM service (`tools/cm4_readmem.py:46-55`, `:63-85`):

   ```
   python3 tools/cm4_readmem.py --addr <committed-addr> --size 4 --no-recover --serial <serial> --elf build/gcc-debug/ap510dl_template
   python3 tools/cm4_readmem.py --addr <high-water-addr> --size 4 --no-recover --serial <serial> --elf build/gcc-debug/ap510dl_template
   ```

   `--no-recover` matters: the default path issues `SYSRESETREQ` after the read
   (`tools/cm4_readmem.py:164-168`), which would reboot the image and zero the
   counters (`platform/wasm/wamr/wamr_platform.c:70-71`). Decode the four bytes
   printed by the driver as one little-endian `uint32_t`.

3. Exercise the reload path with the pinned 45,278-byte module
   (`assets/creative/leafos-adopt.wasm`, sha256 at
   `src/generated/guest_wasm.inc:19`):

   ```
   python3 tools/wasm_hot_reload.py assets/creative/leafos-adopt.wasm --elf build/gcc-debug/ap510dl_template --serial <serial>
   ```

   The tool stages the module in `g_wasm_debug_mailbox`, issues `SYSRESETREQ`
   and waits for mailbox state 3 (`tools/wasm_hot_reload.py:56-70`, `:92-95`);
   firmware consumes the mailbox and reports success
   (`src/wasm_engine.c:656-675`). Therefore the counters are zero again at the
   start of this boot cycle: read them **after** the reload has completed, not
   before it, and mark the recorded number with that boot/reload sequence.

4. Repeat step 2 after the reload and record both words. An optional baseline
   read immediately after boot (step 2 before step 3) shows the boot-only
   commitment, but that baseline is discarded by the reload reset.

## What the result would mean

- A measured high water near the 262,144 B payload bound plus counted headers
  would confirm the two-instance rationale and keep the 524,288 B arena
  justified.
- A measured high water well below that bound would show the pinned guest uses
  less than the worst case; shrinking `WASM_LINEAR_ARENA_BYTES` would still be
  a separate, owner-approved change with its own gate, not part of this record.
- A measured high water approaching the 524,288 B arena would be a reason to
  investigate additional `os_mmap` callers or growth paths
  (`platform/wasm/wamr/wamr_platform.c:305-320`) before changing any budget.

This is **not** the noctilio RAM accounting: the 256 KiB (= 262,144 B) policy
budget is defined once for noctilio's static RAM plus configured buffers in
`kin-engines/noctilio/tests/noc_budget.cmake:1-4` (decision record in
`kin-engines/noctilio/docs/NOCTILIO_ARCHITECTURE.md:240-256`). Its numerical
coincidence with two 2-page WASM instances is not a shared pool and not a cap
on this arena. Likewise, the device audit's unallocated SHARED_SRAM
(1,835,008 − 1,256,460 = 578,548 B, from the `make ci` transcript below) is a
whole-image availability figure; it does not measure this arena's usage.

## Gate evidence

`cd /Volumes/SanDisk/KIN/FIRMWARE/AP510DL_TEMPLATE && make ci` — exit 0
(`PIPE_EXIT=0`). Relevant lines from the transcript:

```
100% tests passed, 0 tests failed out of 64
IMAGE SYMBOL CHECK OK: 46 required symbol(s) present, 3 recorded gap(s) still absent, 3366 symbol(s) defined in ap510dl_template
python3 tools/check_memory.py build/gcc-debug/ap510dl_template build/gcc-debug/ap510dl_template.bin
MRAM image             527944 /  2031616 bytes ( 26.0%)
DTCM static (TCM)      227184 /   245760 bytes ( 92.4%)
Shared SRAM           1256460 /  1835008 bytes ( 68.5%)
Stack allocation         4100 /    12288 bytes ( 33.4%)
Linker-managed heap     14476 bytes available
```

The built map contains `.text.wasm_arena_committed_bytes`,
`.text.wasm_arena_high_water_bytes`, `.bss.s_arena_high_water_bytes` and
`.bss.s_arena_committed_bytes` (from
`build/gcc-debug/ap510dl_template.map`). These prove the telemetry is linked;
they are **not** runtime measurements.
