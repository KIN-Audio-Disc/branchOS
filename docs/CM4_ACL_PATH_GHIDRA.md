# CM4 ACL RX → Host Path — Ghidra Evidence Report

- Date: 2026-08-16
- Evidence source: LIVE Ghidra project `ap510l_cm4`, program
  `cm4_btdm_v1p4p0_raw.bin` (ARM Cortex-M4 LE, single `ram` space 0x0–0x6bfff).
  All addresses plain hex. Every claim below cites address + decompile/xref.
- Scope: where the controller relays inbound LE ACL data (host's ATT RX) to the
  host over IPC, and whether any host-side enable/arm gates it. READ-ONLY RE
  (project saved via `save_all_programs`; no renames/comments made).
- Companion docs: `docs/BLE_TRANSPORT_SPEC.md` (transport RE, §3.2 = CM4→host
  TX), `docs/MINIBLE_CONNECT_AUDIT.md` (F4/F7 — vendor 0x29/0x05/0x06 subevent
  numbering is HIL-derived).

---

## 0. Executive summary (evidence-first)

- The controller's **entire CM4→host TX funnel is one choke point**: the
  message pump `msg_pump_1100 @ 0x1e624` → priority lists → `req_handler_invoke
  @ 0x1ef3c` → (indirect handler vtable at RAM `0x3c111c`) → `h4tl_write
  @ 0x4e0cc` → `h4tl_buf_write @ 0x4d9a0` → `transport_write @ 0x50dc0` →
  `h4tl_tx_pkt_setup @ 0x4e09c` → shared slot `0x3c5e7c` (+ host signal via
  `ipc_mailbox_send_signal @ 0x4d4f8`). HCI events and ACL/ISO data both exit
  here. (Verified: h4tl/transport decompiles + spec §3.2.)
- **HCI events** (incl. the vendor 0x29 connect) are 0x1102/0x1103/0x1104
  messages framed by the pump as `[code][plen][payload]` and gated by the
  **HCI event masks at `0x3c1156+?` (DAT_0001e910 struct: +8 = event-mask
  bitmap, +0x10 = LE-meta subevent bitmap)** — masked events are dropped
  (`mem_free(node); return;` at pump `0x1e720`).
- **ACL/ISO data** to the host are **0x1106 messages produced exclusively by
  `queue_drain_to_msg @ 0x4204c`**, which pops chain-buffer records from the
  **global chain list at `0x3c1738`/`0x3c1740`** and frames them
  (record `+7` byte == `0x02` = ACL branch). The **producer that enqueues LL RX
  ACL payload into chain records is NOT identified** in this pass (no direct
  xref — all indirect), so the exact "what arms ACL RX per connection handle"
  point remains OPEN (see §6).
- **No ACL-specific "enable" VSC found in the two HCI dispatch tables** — the
  89-entry table `0x5bca8` holds only VSCs 0xFC74/0xFC77/0xFC1A; the 35-entry
  table `0x5bf70` holds 0xFC13/0xFC14/0xFC15/0xFC16. The data-path VSC
  **0xFC17 → `vendor_fc17 @ 0x560be` → `conn_data_path_cfg_set @ 0x39bbc`**
  exists but is dispatched from a third (unlocated) table, and the *reader* of
  the cfg byte it writes (conn ctx `+0x10d`, 0x14-byte path buffer `+0x114`)
  is not identified — OPEN.
- **Verdict: H1/H2/H3 cannot be fully discriminated yet.** The transport-level
  data path is intact and shared (events demonstrably reach the host, so the
  h4tl/IPC TX half works — the previous on-air success likely proved exactly
  that half). The ACL RX relay is *structurally present* (chain-list +
  `queue_drain_to_msg` + 0x1106 + pump) but its **RX-side producer/enabler is
  the unresolved seam**: no address has been found where a host command arms
  per-handle ACL RX, and no address has been found where the LL data PDU
  payload is copied into a chain record. That is the discriminating evidence
  still missing.

---

## 1. Findings table

| Q | Address | Function / decompile evidence | Answer | Implication |
|---|---|---|---|---|
| 1 — relay path (TX half) | `0x1e624` | `msg_pump_1100`: frames 0x1102/0x1103/0x1104 as `[code][plen][payload]` (`param_1[-2]=code, param_1[-1]=plen`), 0x1106 with 12-byte header; appends to priority lists `0x3c1138/0x3c1150/0x3c1172/0x3c11fc`; pops and calls `req_handler_invoke(pri, len, pkt, node, handler)` | Events AND data exit here | All host-bound traffic shares one funnel |
| 1 — relay path (TX half) | `0x1ef3c` | `req_handler_invoke`: `(**(code **)*puVar1)(...)` with `puVar1 = DAT_0001ef60` → handler vtable pointer at RAM `0x3c111c` (runtime-initialized, not statically in image) | Indirect dispatch to transport | Handler fn pointer is set up at runtime — its initializer is an OPEN trace point |
| 1 — relay path (TX half) | `0x4e0cc` | `h4tl_write` (log `"rwip_h4tl_write err %d"` @ `0x5e5f6`); `0xA869` signal-table slot 1 (`0x5cf90`) | CM4→host writer | Spec §3.2 |
| 1 — relay path (TX half) | `0x4d9a0` | `h4tl_buf_write`: pool check (`0x3c5d84+0x28`), `transport_write @ 0x50dc0`, memcpy, `transport_read @ 0x50dfa` | Buffer-alloc + submit | Max payload 0x400 per `tx_buf_enqueue @ 0x4e25c` |
| 1 — relay path (TX half) | `0x4e09c` | `h4tl_tx_pkt_setup`: writes payload to `0x3c5e7c`, `total`/`remaining` at `+6`/`+8`, flag=3 at `+0x40c` (`0x3c627c`) | Shared-slot framing | Host reads from fixed slot (spec §2) |
| 1 — relay path (data branch) | `0x4204c` | `queue_drain_to_msg`: **only producer of 0x1106 messages**; pops chain records from list `*(0x3c1738+8)`; record `+7==0x02` → ACL framing branch (`puVar6[1]=8`); calls `msg_pump_1100` | ACL data → host goes through chain records | **The ACL→host wire path exists** (record type byte 0x02 = HCI ACL per host enum) |
| 1 — relay path (chain pool) | `0x41fe4` / `0x42150` | `chain_buf_alloc` (creates linked chain, `list_append(DAT_00042048=0x3c1738, node)`), `chain_node_return` (refcount @ node+0xe, free when 0, `+0xf` gate) | Chain = data buffer pool for host-bound data | Refcount release path exists (host-side release → `chain_node_return`) |
| 2 — enable/gate (VSC scan) | `0x5bca8` | 89×8-byte HCI table (decoded, read_memory): OGF 0x08 cmds + VSCs **0xFC74@0x206d0, 0xFC77@0x26930, 0xFC1A@0x2e164** | No ACL-enable VSC here | The classic LE table has no data-path gate |
| 2 — enable/gate (VSC scan) | `0x5bf70` | 35×8-byte table (`hci_cmd_handler2 @ 0x26fe0`): classic stubs, LE conn/ISO cmds, VSCs **0xFC13@0x26fa4, 0xFC14@0x26f60, 0xFC15@0x28e8c, 0xFC16@0x26f24** | Still no 0xFC17/0xFC81/0xFC83 | 0xFC17/0xFC81/0xFC83 are dispatched from a THIRD table (not located — OPEN) |
| 2 — data-path VSC | `0x560be` | `vendor_fc17` (opcode 0xFC17): 0x1101 status reply, then `conn_data_path_cfg_set((byte)*param, *(param+1))` | 0xFC17 = per-conn data-path cfg write | Writes conn ctx `+0x10d` byte + resets `+0x114` 0x14-byte buffer (`conn_data_path_cfg_set @ 0x39bbc`). **Reader of +0x10d/+0x114 not found — OPEN.** miniBLE does NOT send 0xFC17 (grep radio_mini.c/miniBLE.c) |
| 2 — init comparison | `vendor/ambiq-sdk-5.2.0/devices/am_devices_510L_radio.c` | Host driver demuxes first byte: `0x01`=CMD, `0x02`=ACL, `0x04`=EVT, `0x05`=ISO (`am_devices_510L_radio.h:183-198`); `ipc_rx_task` routes `<= RADIO_END` to MODULE_RADIO cb (:532-543) | Host expects H4-type-prefixed packets | `hci_mini_radio_rx` demux matches (0x04/0x02/0x05); events arrive, so H4 prefix present on events; ACL absence is upstream of framing |
| 3 — 0x29 conn path | `0x25acc` | `conn_establish` (verified; commit cbb592a cited this address — CONFIRMED): `conn_slot_scan`, timing copy, `radio_chan_slot_clear`, state→9, then `msg_alloc(0x1103,0,0x3e,0x22)` + `*puVar11=0x29` + peer addr/interval + `msg_pump_1100`, then conn-start 0x14 | Vendor 0x29 Connection-Complete producer confirmed | Layout matches miniBLE.c:443-462 extraction (handle @ payload+2/3 = frame 4/5) |
| 3 — post-connect arm | (see §6) | After `conn_establish` fires, the slot is registered for radio timing, but **no flag/fifo arm for "ACL RX → host" was found inside `conn_establish` itself**; the data-side arm would live in the chain-record producer (unidentified) | OPEN | Cannot yet confirm whether a malformed/absent arm explains RX silence |
| 4 — subevent 0x06 | `0x81a8` | `conn_phy_mode_notify_send`: sends **0x1102** (param3 0x1d or 0x2d) — NOT an LE-meta 0x1103/0x3e subevent | PHY-change notify is 0x1102, not LE-meta 0x06 | The vendor LE-meta 0x06 "PHY-Update" producer was NOT found in this pass — the host's no-op absorption (miniBLE.c:465-466) cannot be confirmed or refuted from CM4 code; audit F7 caveat stands |
| 4 — subevent 0x05 | `0x2b06c` | `conn_data_len_evt_init`: builds 0x110 msg (record 9) — internal, sent at `conn_ctx_alloc`; not the LE-meta 0x05 subevent sender | Data-Length-Change subevent producer also not pinned | Same HIL-derived caveat |
| 4 — what IS sent as LE-meta | `0x553a0` | `conn_param_update_evt_send`: `msg_alloc(0x1103, conn, 0x3e, 6)`, `*puVar1 = 0xc` | LE-meta subevent **0x0c** is produced for conn-param-update | Vendor subevent numbering is non-standard (0x29 connect, 0x0c param-update); standard-map assumptions (0x03 conn-update, 0x06 PHY) do not hold 1:1 — do NOT assume 0x06 is a Remote-Conn-Param-Request on this controller |
| 1 — event gating (masks) | pump `0x1e624` (+0x8/+0x10 bitmaps @ DAT_0001e910 struct), drop at `0x1e720` | `if (uVar13 != 0) goto LAB_0001e720; mem_free(node); return;` — masked events dropped before TX | HCI event masks gate EVENTS only | If the host's Set Event Mask/LE Set Event Mask omitted a subevent bit, that event is dropped — but 0x29 arrives, so masks are not blocking the connect event. 0x1106 (data) is NOT mask-gated in the pump |
| 1 — flow control | `0x4e25c` | `tx_buf_enqueue`: 8-slot queue, drop-on-full (return 1), `tx_queue_drain @ 0x4e0f8` only sends when slot armed + `remaining==0` | TX queue is 8 deep, single-attempt | If the host stops re-arming (0xA868 signal), queued data/events drop after 8 — a plausible *secondary* cause of "RX silence" (spec §5) |

---

## 2. What the host must send / arm — verified vs unverified

**Verified (address-cited):**
1. Keep draining the event/ACL shared slot and re-signalling — the CM4 TX
   queue is 8 deep and drops silently on overflow (`tx_buf_enqueue @ 0x4e25c`,
   `h4tl_write` log-only error path @ `0x4e0cc`; spec §5). A stalled host drain
   WILL eventually produce "no ACL data" even with a healthy controller.
2. HCI event masks gate events at the pump (`0x1e624`, drop @ `0x1e720`);
   the host's masks must include the subevents it wants (0x29 arrives, so the
   current mask set is sufficient for connect).

**Unverified / OPEN (the actual discriminator for H1):**
- Whether any VSC or connection-phase ack arms ACL RX per handle. Candidate
  VSCs 0xFC13/0xFC14/0xFC15/0xFC16/0xFC17 exist; **0xFC17's data-path cfg byte
  (`conn_data_path_cfg_set @ 0x39bbc`, conn ctx `+0x10d`, 0x14-byte buffer
  `+0x114`) has no identified reader** — the function that consumes the cfg
  byte / path buffer is the gating function if one exists. miniBLE sends none
  of 0xFC13–0xFC17 (grep `ports/miniBLE/` — only 0xFC81 BD-addr and 0xFC1A tx
  power family usage in vendor path). Whether the Cordio-era SDK init sent one
  of these is a host-side git/SDK question (see `hci_drv_510L_radio.c` /
  `hci_vs_510L_radio.c` in `vendor/ambiq-sdk-5.2.0/` — not part of this RE
  pass).

---

## 3. Verdict on H1 / H2 / H3

- **H1 (forwarding gated by a host command the init omits): NOT PROVEN, still
  possible.** The data-path VSC 0xFC17 exists and writes a per-conn cfg byte
  (`vendor_fc17 @ 0x560be` → `conn_data_path_cfg_set @ 0x39bbc`), but its
  consumer is unidentified and 0xFC17 is not in either located dispatch table.
  No other ACL-enable opcode was found in the two decoded HCI tables.
- **H2 (forwarding fine, waits on an event/trigger): POSSIBLE — the trigger
  would be the chain-record producer.** The relay machinery (chain list
  `0x3c1738` → `queue_drain_to_msg @ 0x4204c` → 0x1106 → pump) exists; whether
  it is armed per-connection (and by which LL state — e.g. first data PDU, a
  PHY/param flow, or a host command) is the unresolved seam. No address shows
  the LL data PDU payload being copied into a chain record.
- **H3 (broken/disabled at a specific address): NOT PROVEN.** No disabled flag,
  dead fifo, or missing registration was found at a specific address. The
  transport TX half is demonstrably alive (host receives events). The 2026-08-15
  capture most plausibly proved the outbound half (host→controller ATT/TX
  responses, which share the same radio path as the controller's own TX) plus
  the event path — inbound-ACL RX forwarding is exactly the half with the
  unidentified producer, so the capture may indeed have left inbound RX unproven.
- **Bottom line:** the missing evidence is one function: the **producer that
  enqueues RX ACL data into the chain list `0x3c1738`** (and whether it is
  gated by a host command or an LL state). Until that function is located
  (J-Link trace of `queue_drain_to_msg`/`chain_buf_alloc` on a live connect, or
  a breakpoint on `0x4204c`), H1 vs H2 cannot be discriminated.

---

## 4. Also verified (context)

- `conn_establish @ 0x25acc` — address CONFIRMED (function body 0x25acc–0x25c81;
  commit cbb592a's citation is accurate).
- Host demux expectation: first byte `0x02`=ACL (`am_devices_510L_radio.h:185`);
  `queue_drain_to_msg`'s record `+7` byte uses `0x02` as the ACL marker — the
  two sides agree on the type value.
- 10 `FUN_*` functions remain in the live project (list_functions): 0x1aa4,
  0x6e04, 0x7b70, 0xfe90, 0x2772c, 0x27fd8, 0x4a518, 0x4db68, 0x515a0,
  0x52754 — minor drift vs the "0 FUN_*" claim in AGENTS.md/STATUS.md
  (noted, out of scope).

---

## 5. OPEN items (not guessed — listed for the next pass)

1. **Producer of chain records for RX ACL data** (writes record `+7=0x02`,
   payload @ `+0x1d`, then appends to list `0x3c1738`). All xrefs to
   `queue_drain_to_msg @ 0x4204c`, `chain_buf_alloc @ 0x41fe4`,
   `chain_node_return @ 0x42150` are indirect (none found) — the caller is a
   function pointer (likely a radio/message dispatch table, e.g. the
   "system/ISO table opcode 0x0221" seen at `iso_rx_pkt_dispatch @ 0x4b7ac`).
2. **Third HCI vendor dispatch table** holding 0xFC17/0xFC81/0xFC83 (the two
   located tables at `0x5bca8`/`0x5bf70` do not contain them).
3. **Reader of the data-path cfg byte** (conn ctx `+0x10d`) and the 0x14-byte
   path buffer (`+0x114`) written by `conn_data_path_cfg_set @ 0x39bbc`.
4. **Producer of LE-meta subevent 0x06 (PHY-Update)** — none found; the host's
   no-op absorption (miniBLE.c:465-466) is still HIL-derived, and on this
   controller conn-param-update uses vendor subevent 0x0c (not standard 0x03),
   so standard subevent mapping must not be assumed.
5. **Initializer of the request-handler vtable** at RAM `0x3c111c`
   (`req_handler_invoke`'s `DAT_0001ef60` first word) — the indirect hop
   between the pump and `h4tl_write` is runtime-initialized.
6. Runtime verification plan (device-side, discriminating H1/H2): breakpoint
   on `queue_drain_to_msg @ 0x4204c` during a live connect — if it never fires
   while the central sends ATT, the producer/arm is the gap (H1/H2); if it
   fires but no ACL reaches the host, the fault is in the 0x1106→h4tl framing
   or host drain (H3 secondary).
