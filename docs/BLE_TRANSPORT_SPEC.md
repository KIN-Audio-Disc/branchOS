# BLE Transport Specification — CM4 BTDM v1.4.0 HCI wire protocol

Evidence source: Ghidra project `ap510l_cm4`, program `cm4_btdm_v1p4p0_raw.bin`
(single `ram` space, 0x0–0x6bfff). All addresses are CM4-address-space, plain hex.
Every claim below cites function name + address + decompile/bytes.
Status: 2026-08-13 — **RE-based, addresses verified against the image**.

Scope: rewrite target for `ports/miniBLE/radio_mini.c` (currently virtio-vring +
SHM-config handshake; **does not match the controller**).

---

## 0. Executive summary

- The controller's host interface is a **fixed-address, single-slot shared packet
  buffer** at `0x3c5e70` (payload at `0x3c5e7c`), NOT a vring and NOT
  SHM-configured. There is **no vring, no `0xA86E` SHM-config handshake, and no
  `0xA86F` response** anywhere in the 442 368-byte image.
- The only mailbox signal words in the entire image are **`0xA868`** and
  **`0xA869`** (each appears exactly once: `0x5cf70`, `0x5cf74`). `0xA86E`,
  `0xA86F`, `0xA870`, `0xA871` appear **zero** times (byte-search of the raw
  image). `radio_mini_init()`'s handshake can therefore **never succeed**: an
  unknown signal word hits the no-op fallback handler (stub at `0x58336`,
  `bx lr`), so no response is ever produced and the 100 000-iteration wait times
  out (`radio_mini.c:238-243`).
- `0xA86E` IS a real signal word of the *system* (SDK clock-manager) mailbox on
  the **host side** (`AM_HAL_CLKMGR_CONFIGURE_RFXTAL`, response `0xA86F`
  registered by `am_hal_clkmgr` — see `docs/BLE_BRINGUP_INVESTIGATION.md:60-70`),
  but the CM4 controller image contains neither constant — i.e. the controller
  never emits `0xA86F`, and `0xA86E` is not an HCI-transport signal here.

---

## 1. IPC signal dispatch (Q1)

### 1.1 Dispatcher

`ipc_mailbox_dispatch @ 0x4d544` — table-driven signal-word dispatcher:

```c
// decompile of 0x4d544 (anonymized):
iVar5 = *(int *)(param_1 + 0x10);          // handler table ptr
iVar1 = shared_arr_read_irq_safe(&local_24,1,...); // pop 1 word from D2M FIFO
piVar3 = DAT_0004d5b8;                     // = 0x5cf70 (signal-word table)
do { if ((*piVar3 == local_24) && (*(int *)(iVar5 + 4 + iVar1*4) != 0)) {
        pcVar4 = *(code **)(iVar5 + 4 + iVar1*4);   // handler
        uVar2  = *(undefined4 *)(iVar5 + 0x14 + iVar1*4); // per-signal arg
        (*pcVar4)(param_1, iVar1, uVar2, &local_20);  // (obj, idx, arg, &msg)
     } } while (iVar1++ != 4);
// fallback (unknown signal): pcVar4 = *(iVar5 + 0xc); iVar1 = 2; same call
```

- D2M FIFO read: `shared_arr_read_irq_safe @ 0x1da0` reads `*(0x40034000)`
  (register block base `0x40034000`, see §3.3).
- Signal-word table: `read_memory @ 0x5cf70` = `{0x0000A868, 0x0000A869,
  0xFFFFFFFF, 0xFFFFFFFF}`.
- Handler table `@ 0x5cf90` (thumb-bit stripped):

| slot | signal word | handler | arg |
|---|---|---|---|
| 0 | `0xA868` | `h4tl_rx_complete @ 0x4e198` (`0x4e199` thumb) | 0 |
| 1 | `0xA869` | `h4tl_write @ 0x4e0cc` (log string `"rwip_h4tl_write err %d" @ 0x5e5f6`) | `0x114` = 276 |
| 2 | `0xFFFFFFFF` | stub `0x58336` (`bx lr` no-op) — **unknown-signal fallback** | (unused) |
| 3 | `0xFFFFFFFF` | stub `0x58338` (`bx lr`) | (unused) |

- `ipc_mailbox_send_signal @ 0x4d4f8` maps **index → signal word** through
  `DAT_0004d540` (= `0x5cf70`): index 0 → `0xA868`, index 1 → `0xA869`; indices
  2/3 → `0xFFFFFFFF` (invalid). It pushes via
  `ll_timer_irq_buf_write @ 0x1dec` → writes to `*(0x40034000 + 4)` (M2D FIFO).
- `ipc_mailbox_descriptor_install @ 0x4d4b4` copies the 40-byte table from
  `*(obj+0x10)` to `0x3c5d84` at boot (literal `0x3c5d84` at `0x4d4f4`), then
  `ll_timer_enable_states @ 0x1e90` (writes `3` to `0x40034000+0xc`).
- `ipc_mailbox_check @ 0x1090` compares write/read indices at `0x3c0be0+0x20` /
  `+8` and, when non-equal, sets PendSV (`0xE000ED04 | 0x10000000`). Called from
  `nmi_handler @ 0x51528` (idle/NMI park path).

### 1.2 Verdict on the SHM-config handshake — CONFIRMED ABSENT

Byte search of the whole image (`artifacts/radio/cm4_btdm_v1p4p0_raw.bin`):
`0xA86E`, `0xA86F`, `0xA870`, `0xA871` → **0 occurrences**; `0xA868` → 1
(`0x5cf70`); `0xA869` → 1 (`0x5cf74`). `radio_mini_init()`'s
`mbox_write(0xA86E); mbox_write(4); ...; wait 0xA86F` (`radio_mini.c:214-243`)
can never complete: the CM4 dispatches `0xA86E` to the no-op fallback, sends
nothing back, and the host times out returning `-2`.

---

## 2. Shared buffer layout (Q2)

Fixed compile-time addresses (values embedded in the image data section):

| Address | Contents | Evidence |
|---|---|---|
| `0x3c5e68` | u32 TX-queue **tail** ptr (node list) | `DAT_0004e168` (=`0x3c5e68`) read in `tx_queue_drain @ 0x4e108` |
| `0x3c5e6c` | u32 TX-queue **head** ptr | `DAT_0004e168+4` (`piVar1[1]`) in `tx_queue_drain` |
| `0x3c5e70` | **shared packet struct** (see below) | `DAT_0004e164`, `DAT_0004e210`, `DAT_0004e0c8` all = `0x3c5e70` |
| `0x3c5e7c` | **payload buffer** (struct +0xc, 0x400 bytes) | `DAT_0004e170`, `DAT_0004e0c4` = `0x3c5e7c` |
| `0x3c627c` | byte flag (struct +0x40c; set to `3`) | `h4tl_tx_pkt_setup @ 0x4e0bc` |
| `0x3c6280` | completion-callback struct `{.., +8: cb, +0xc: arg}` | `DAT_0004e174`, `DAT_0004e214` = `0x3c6280`; `h4tl_rx_complete @ 0x4e1a4` (`strd r2,r7,[r3,#8]` = stores cb/arg at `0x3c6288/0x3c628c`) |
| `0x3c5d84` | pool/ipc table (descriptor_install copy target; pool-size field at `+0x28` read by `h4tl_buf_write @ 0x4d9a2`) | §1.1, §3.2 |
| `0x3c5e98` | transport object (first word = device vtable) | `transport_write/read/release` (`0x50dc0/0x50dfa/0x50e64`) via `DAT_0004d9f8` |

### Packet struct at `0x3c5e70` (byte offsets)

| off | size | field | written by |
|---|---|---|---|
| +0x00 | u32 | `dst` — armed marker / destination (nonzero = slot armed) | `h4tl_rx_complete @ 0x4e1f2` (`str r0,[r4]`); cleared at `0x4e1d6` |
| +0x04 | u8 | `len_byte` | `h4tl_rx_complete @ 0x4e1f4` (`strb r1,[r4,#4]`) |
| +0x06 | u16 | `total` length | `h4tl_tx_pkt_setup @ 0x4e0ba` (`strh r4,[r3,#6]`) |
| +0x08 | u16 | `remaining` | `h4tl_tx_pkt_setup @ 0x4e0b8`; decremented in `h4tl_rx_complete @ 0x4e1be` |
| +0x0a | u16 | read `offset` | `h4tl_tx_pkt_setup @ 0x4e0b4` (=0); advanced in `h4tl_rx_complete @ 0x4e1c4` |
| +0x0c | u8[0x400] | payload = **`0x3c5e7c`** | `h4tl_tx_pkt_setup` via `memcpy(0x3c5e7c, payload, len)` (`0x4e09e-0x4e0ac`) |
| +0x40c | u8 | flag (set to `3` = H4 event-type / ready marker) | `h4tl_tx_pkt_setup @ 0x4e0bc`; cleared to 0 at `0x4e1d8`/`0x4e1f6` |

Disassembly evidence (`h4tl_tx_pkt_setup @ 0x4e09c`):
```
0x04e0b4: strh r2, [r3, #0xa]    ; offset = 0
0x04e0b6: movs r2, #3
0x04e0b8: strh r4, [r3, #8]      ; remaining = len
0x04e0ba: strh r4, [r3, #6]      ; total = len
0x04e0bc: strb.w r2, [r3, #0x40c]; flag = 3
```
with `r0 = payload` (0x3c5e7c), `r3 = 0x3c5e70`, `r4 = len`.

**This is a single fixed double-use slot, not a vring, not a ring, not a
double-buffer.** Max payload = 0x400 = 1024 bytes
(`tx_buf_enqueue @ 0x4e25c`: `if (0x400 < len) return 1;`).

---

## 3. Framing (Q3)

### 3.1 Host → CM4 (HCI commands)

- Channel A: host writes command bytes into payload `0x3c5e7c` and signals
  **`0xA868`** (or `0xA869`) through the D2M FIFO. The CM4 pops the signal word
  (`shared_arr_read_irq_safe`, 1 word) and runs the matching handler.
- `h4tl_rx_complete @ 0x4e198` — the `0xA868` handler — copies `len` bytes from
  `0x3c5e7c + offset` to the destination (`memcpy` at `0x4e1b6`), decrements
  `remaining` (`0x4e1be`), advances `offset` (`0x4e1c4`), and on
  `total == offset` resets the slot (`dst=0, total=0, remaining=0, flag=0`),
  drains the TX queue (`tx_queue_drain @ 0x4e0f8`) and invokes the read-done
  callback stored at `0x3c6288/0x3c628c`.
- **Length fields are the packet struct's own `total`/`remaining` u16s at
  `+6`/`+8`** — there is no 16-byte RPMsg header on the wire and no separate
  length word in the FIFO (the FIFO carries only the 32-bit signal word).
- OPEN: the exact byte layout of the *command* inside `0x3c5e7c` (H4 type byte +
  opcode + params vs raw params) is not directly visible from the CM4 side
  (the only in-image writers of the payload are the CM4's own TX functions).
  `radio_mini.c` currently prepends a 16-byte `rpmsg_hdr` (`src`/`dst`/`len`/
  `reserved`/`flags`) — **no evidence for that header exists in the CM4 image**
  (no occurrence of the rpmsg header struct constants; the pool reserves
  `0x10` bytes per buffer, see §3.2, but that is an internal pool property).

### 3.2 CM4 → host (HCI events)

- Events are produced by `rwip_h4tl_write` = `h4tl_write @ 0x4e0cc` (log string
  `"rwip_h4tl_write err %d" @ 0x5e5f6`):
  `h4tl_buf_write @ 0x4d9a0` validates `len <= pool_size(0x3c5d84+0x28) - 0x10`
  (0x10 = 16-byte per-buffer reserve), allocates from the transport pool
  (`transport_write @ 0x50dc0`), `memcpy`s the event, and submits
  (`transport_read @ 0x50dfa`).
- The event is then queued via `tx_buf_enqueue @ 0x4e25c` (8 slots × 0xc-byte
  nodes at `DAT_0004e320`; node = {next, buf, len u16, busy u8}) and written
  out one-at-a-time by `tx_queue_drain @ 0x4e0f8` → `h4tl_tx_pkt_setup`
  (payload → `0x3c5e7c`, `total`/`remaining` = len, `offset` = 0, flag = **3**)
  then `tx_buf_release @ 0x4d9fc` → `transport_release @ 0x50e64`
  (failure logs `"h4tl_rx: ipc release failed %d" @ 0x5e60d`).
- The host therefore reads the event from `0x3c5e7c` with `total`/`remaining`
  at `+6`/`+8` and the ready flag `3` at `+0x40c` (`0x3c627c`).
- **Signal words to the host**: the CM4's only signal-send path is
  `ipc_mailbox_send_signal @ 0x4d4f8` → M2D FIFO `*(0x40034000+4)`, and its only
  valid indices are 0 (`0xA868`) and 1 (`0xA869`). OPEN: which exact index the
  CM4 uses per event-completion is set inside the (indirectly called)
  transport callbacks, which we have not fully traced (see §6 OPEN).

### 3.3 Mailbox FIFO registers (CM4 view)

| Register | Meaning | Evidence |
|---|---|---|
| `0x40034000` | D2M data (host→CM4), read | `DAT_00001de8` = `0x40034000`; `shared_arr_read_irq_safe @ 0x1da0` reads `*DAT_00001de8` |
| `0x40034004` | M2D data (CM4→host), write | `DAT_00001e38` = `0x40034000`; `ll_timer_irq_buf_write @ 0x1dec` writes `*(DAT_00001e38+4)` |
| `0x40034008` | status (count/free fields bits 20–25, 4–9) | read in both primitives (`DAT_00001de8[2]`, `DAT_00001e38[8]`) |
| `0x4003400c` | control/state (`&3`) | `ll_timer_state_set @ 0x1e50`, `ll_timer_enable_states @ 0x1e90` |

(Note: the CM55-side view used by `radio_mini.c` is `0x4002F000`; the CM4
peripheral base is `0x40034000`. The D2M/M2D semantics are identical.)

---

## 4. Init sequence (Q4)

- The CM4 boot performs `init_table_walk(3)`/`(4)` from
  `os_scheduler_start @ 0x4eee4`; the init section containing
  `ipc_mailbox_descriptor_install` (`0x59658` = ptr `0x4d4b5`) installs the
  signal/handler table and enables mailbox states. **No host-side handshake is
  required** — there is no "register shared memory" step anywhere; the buffer
  addresses are compile-time constants in the firmware.
- The controller-side wake/queue machinery is self-contained
  (`radio_ctrl_thread @ 0x454`, `wsf_event_dispatch`, `ipc_mailbox_check` in the
  idle/NMI path).
- Practical host sequence: (1) after CM4 is out of reset, write HCI command
  bytes to `0x3c5e7c`, set `total`/`remaining` (`+6`/`+8`) = len, `offset` = 0;
  (2) push signal word `0xA868` into D2M FIFO `0x40034000`; (3) poll M2D FIFO
  `0x40034004` for the CM4's signal, then read the event payload from
  `0x3c5e7c`.
- OPEN: exact host-side preconditions (e.g. whether the CM4 must first
  initialize the radio PHY before accepting commands) are outside the transport
  evidence and should be validated on hardware.

---

## 5. TX buffer-full behavior (Q5) — CONFIRMED single-attempt drop

- `tx_buf_enqueue @ 0x4e25c`: if all 8 queue slots are busy (`node+10` flag
  nonzero for all 8), returns `1` — the packet is **dropped, no retry, no
  queue**.
- `h4tl_write @ 0x4e0cc` → `h4tl_buf_write @ 0x4d9a0`: on any error
  (pool full / invalid len / transport closed) returns the error and
  `h4tl_write` only logs `"rwip_h4tl_write err %d"` (`0x5e5f6`) — **no retry**.
- `tx_queue_drain @ 0x4e0f8` only sends when `packet.dst != 0` (slot armed) and
  `remaining == 0`; otherwise it silently returns and the event stays queued
  (up to 8). If the host never re-signals after reading an event, the queue
  fills and later events are dropped.
- **Host-side consequence**: the host must drain the event slot promptly and
  re-arm it (signal `0xA868`) before the CM4 queue (8 deep) overflows; a paced
  drain is mandatory (see `docs/BLE_BRINGUP_INVESTIGATION.md:459` — a 40×
  `0xA868` flood desyncs the transport).

---

## 6. "Work pending" predicate (Q6)

Correct host-side "CM4→host data pending" condition for the real transport:

- **Primary**: flag byte at `0x3c627c` (struct `0x3c5e70 + 0x40c`) == `3`
  (event written by `h4tl_tx_pkt_setup`, cleared only when the CM4 re-arms).
- **Secondary**: `remaining` u16 at `0x3c5e78` (struct `+8`) != 0, or
  `offset` at `+0xa` < `total` at `+6`.
- `radio_mini.c` currently compares `s_shm.rx_used_ring[1] !=
  s_shm.rx_avail_ring[1]` (ring *elements*, `radio_mini.c:259`) — there is no
  vring in the controller at all, so this predicate is meaningless against real
  hardware.

---

## 7. What `radio_mini.c` must change

1. **Delete the virtio vring + SHM-config handshake**
   (`radio_mini.c:32-117`, `s_shm`, `vring_*`, `radio_mini_init`'s
   `0xA86E` + 5-word config + `0xA86F` wait, `radio_mini.c:214-243`). It can
   never succeed (§1.2).
2. **Use fixed addresses instead of a configured SHM pointer**: command/event
   payload `0x3c5e7c` (max 1024 bytes), length words at `0x3c5e70+6/+8`,
   offset `+0xa`, ready flag `0x3c627c` (§2).
3. **Signal protocol**: send only `0xA868`/`0xA869` (32-bit word) through the
   D2M FIFO; wait for the CM4's M2D signal (`0xA868`/`0xA869`) instead of
   `0xA86F` (§1, §3.3).
4. **Framing**: drop the 16-byte `rpmsg_hdr` prefix (`radio_mini.c:130-150`)
   unless hardware validation shows otherwise — no such header exists in the
   controller image (§3.1 OPEN).
5. **Flow control**: never burst more than one in-flight event; re-arm only
   after reading the previous event (§5). Replace the ring-index
   `radio_mini_work_pending()` with the flag/`remaining` check (§6).
6. Keep the register block as-is but **fix the base/offsets to the CM4-side
   map**: D2M data `0x40034000`, M2D data `0x40034004` (§3.3; CM55 base
   `0x4002F000` may be a different bus view — validate on hardware).
7. `radio_mini_sys_send`/`set_tx_power`: the system channel (opcodes 0x00–0x05,
   `radio_system_request_handler @ 0x57f6a`) exists but its wire format
   (0x1100-series messages, msg pump `FUN_0001e624`) is a separate subsystem —
   OPEN for miniBLE integration.

---

## 8. OPEN items (not guessed)

1. Exact command byte layout inside `0x3c5e7c` from the host's perspective
   (§3.1) — the CM4 image does not show a host-side writer; recommend a logic
   analyzer / SDK `am_devices_510L_radio` cross-check.
2. Which of `0xA868`/`0xA869` the CM4 emits on event-complete vs
   command-ack (transport callbacks are indirect; `transport_msg_cb
   @ 0x51188` / `transport_ioctl_rw @ 0x510ca` are the trace points to pin
   this down).
3. Whether the `+0x40c` flag value `3` is an H4 event-type tag or a generic
   ready marker (both interpretations are consistent with current evidence).
4. System-channel (RFXTAL/RSS/READ_MEM) wire format for `radio_mini_sys_send`.
5. Host-side preconditions before first command (§4 OPEN).

---

## 9. Cross-check against SDK + bring-up history (review, 2026-08-13)

Independent of the RE above, two corroborations and one open discrepancy:

**Confirmed — signal words.** `vendor/ambiq-sdk-5.2.0/mcu/apollo510L/hal/am_hal_ipc_mbox.h:90-120`
enum, decoded: `0xA868`=M2D (Master→Device, host→CM4), `0xA869`=D2M
(Device→Master, CM4→host), `0xA86E`=RFXTAL_CONFIG_REQ, `0xA86F`=RFXTAL_CONFIG_RSP,
`0xA870`=IPC_SHM_CONFIG_REQ, `0xA871`=IPC_SHM_CONFIG_RSP. The live signal table at
`0x5cf70` = `{0xA868, 0xA869, -1, -1}` (read_memory verified) matches. So
`radio_mini.c`'s `0xA86E` handshake is doubly wrong: `0xA86E` is a host-side
clock-manager request, not a transport signal, and the CM4 implements no SHM-config
handshake at all.

**OPEN — buffer layout (vring vs fixed slot).**
`docs/BLE_BRINGUP_INVESTIGATION.md` (live-hardware GDB bring-up) records a
*different* CM4 path: `rpmsg_mbox_rx_callback @ 0x50962` + `rpmsg_vring_work_handler
@ 0x5096e`, a mailbox cb table, and the host-side OpenAMP RPMsg static vrings at
`g_sIpcBackend.shm_addr = 0x20080100` (size `0x3020`). That is the transport the
current Cordio firmware links (`cmake/Bluetooth.cmake`: `ipc_rpmsg_static_vrings.c`,
`am_devices_510L_radio.c`, `hci_drv_510L_radio.c`). This spec's fixed packet struct at
`0x3c5e70`/`0x3c5e7c` (CM4 SRAM) is therefore either (a) the CM4's *internal* h4tl
queue, with the host-facing wire transport being the RPMsg vring at `0x20080100`, or
(b) an alternate raw-HCI path. Static RE cannot distinguish these. **Do not rewrite
`radio_mini.c` to the fixed-buffer model until a J-Link hardware probe resolves
which buffer the host actually drives.** The signal words are settled; the data
buffer address is the gating unknown.


| Item | Address | Evidence |
|---|---|---|
| signal words | `0x5cf70` | `read_memory` = `{0xA868,0xA869,-1,-1}`; xrefs from `ipc_mailbox_dispatch @ 0x4d56c`, `ipc_mailbox_send_signal @ 0x4d502` |
| handler table | `0x5cf90` | `0x4e199`(rx_complete), `0x4e0cd`(h4tl_write), `0x58337`, `0x58339` |
| no `0xA86E/6F/70` | whole image | byte search: 0 occurrences each |
| packet struct | `0x3c5e70` | ptrs at `0x4e164/0x4e210/0x4e0c8` = `0x3c5e70` |
| payload | `0x3c5e7c` | ptrs at `0x4e170/0x4e0c4` = `0x3c5e7c` |
| flag +0x40c | `0x3c627c` | `h4tl_tx_pkt_setup @ 0x4e0bc` `strb.w r2,#3,[r3,#0x40c]` |
| TX queue | `0x3c5e68/6c` | `tx_queue_drain @ 0x4e108-0x4e118` |
| callback struct | `0x3c6280` | `h4tl_rx_complete @ 0x4e1a4` `strd r2,r7,[r3,#8]` |
| pool/transport | `0x3c5d84`, `0x3c5e98` | `h4tl_buf_write @ 0x4d9a2/0x4d9c2`; `transport_* @ 0x50dc0+` |
| max payload 0x400 | — | `tx_buf_enqueue @ 0x4e25c` |
| drop-on-full | `0x4e25c` | 8 slots busy → return 1 |
| no-retry write | `0x4e0cc` | `"rwip_h4tl_write err %d"` log-only path |
| D2M read reg | `0x40034000` | `DAT_00001de8`; `shared_arr_read_irq_safe @ 0x1da0` |
| M2D write reg | `0x40034004` | `DAT_00001e38`; `ll_timer_irq_buf_write @ 0x1dec` |
| PendSV on pending | `0xE000ED04` | `ipc_mailbox_check @ 0x1090` |
| system requests | `0x57f6a` | `radio_system_request_handler` (opcodes 0x00–0x05) |

Prior-art cross-references (host-side observations, consistent with this spec):
`docs/BLE_BRINGUP_INVESTIGATION.md` (§4 mailbox cb table `0x3c5cbc`, §"flood
probe desyncs the RPMsg vring", RFXTAL `0xA86E`/`0xA86F` host-side SDK
registers); `docs/RE_ISO_RADIO_PATH.md` §6 (0x5cf58/0x5cf70 region noted as
uninterpreted descriptor list).
