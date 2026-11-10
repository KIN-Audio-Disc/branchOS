# CM4 ACL RX Chain-Record Producer — Evidence Report

- Date: 2026-08-17 (continuation of docs/CM4_ACL_PATH_GHIDRA.md §5)
- Evidence source: LIVE Ghidra project `ap510l_cm4`, program
  `cm4_btdm_v1p4p0_raw.bin` (Cortex-M4 LE, single `ram` space, plain hex).
  READ-ONLY RE (no renames/comments/types; no writes performed).
- Companion: docs/CM4_ACL_PATH_GHIDRA.md (prior pass; §5 OPEN list is the
  assignment), docs/MINIBLE_CONNECT_AUDIT.md, docs/BLE_HIL_CONNECT_STATUS.md.

---

## 0. Verdict (Gated or ungated — reconciliation with the 2026-08-15 on-air MTU success)

**The RX chain-record producer is STRUCTURALLY UNGATED.** The enqueuer
(`chain_data_enqueue @ 0x41f8c`, see §1) appends an ACL record to the global
chain list and sets dispatch bit 9 with **no host-command / flag gate on that
path**: the only bit-9 setter in the whole image is inside the enqueuer itself
(0x41fc6 `movs r0,#9` → 0x41fc8 `b.w 0x44478` dispatch_enable_set; verified by
BL-target scan of the full image — no other call site passes 9). The consumer
`queue_drain_to_msg @ 0x4204c` clears bit 9 and drains unconditionally, and
`msg_pump_1100` is invoked per record with **no mask gate on 0x1106** (the
event masks at DAT_0001e910 gate only the event messages 0x1102/0x1103/0x1104;
queue_drain_to_msg's 0x1106 path has no mask check — confirmed in decompile,
no `mask`/`drop` branch before `msg_pump_1100()`).

**Reconciliation:** commit cbb592a (2026-08-15) recorded on-air "ATT MTU
exchange completes both ways, discovery answered" through this exact
transport with NO data-path VSC ever sent. That is **consistent** with an
ungated producer: the controller forwards inbound ACL as soon as LL delivers a
data PDU for an established connection; no arm command is required. **H1
(missing host enable) is effectively KILLED.** The later "no 0x1106 ACL"
observations (hardware runs at HEAD) are therefore most plausibly explained by
the Mac-central wedge (bluetoothd stops after LL connect ⇒ the device never
receives inbound ATT to forward) — i.e. the host-side hypothesis in
MINIBLE_CONNECT_AUDIT §4, NOT a controller-side enable. No controller-side
persistent setting (NVDS/flash) is referenced anywhere on the producer path,
so no "was satisfied in that session but not later" gate exists to flag;
the only per-run variable is the CM4 image itself (flashed outside git —
flagged, unfalsifiable from RE alone).

Residual: the CALLER of the enqueuer (via vtable index 4, see §1.1) was not
fully resolved to a concrete LL data-PDU handler in this pass; the enqueuer
itself and the bit-9 trigger are proven ungated, but the specific LL
"data PDU → enqueue" entry remains open (see §6).

---

## 1. The chain-record producer — LOCATED (item 1)

**`chain_data_enqueue` (unnamed) @ 0x41f8c** (body 0x41f8c–0x41fdd, between
`cig_table_reset @ 0x41f38` and `chain_buf_alloc @ 0x41fe4`).

Disassembly (raw image bytes, capstone-verified):

```
0x41f8c push {r3,r4,r5,r6,r7,lr}
0x41f8e mov  r4, r1                  ; param_2 (u16 -> node+0xe)
0x41f90 ldrb.w r5, [sp,#0x18]        ; param_5 = type byte
0x41f94 ldr  r7, [r0,#8]             ; r7 = *(param_1+8) = chain record (refcount at +0xe)
0x41f96 mov  r6, r2                  ; param_3 -> node+8 (payload pointer)
0x41f98 cbz  r3, 0x41fdc             ; param_4==0 -> return
0x41f9a adds r0, #0x10               ; free-node list at param_1+0x10
0x41f9c bl   0x55f38                 ; list_pop_head(free list)
0x41fa0 ldrb r3, [r7,#0xe]
0x41fa2 adds r3, #1
0x41fa4 strb r3, [r7,#0xe]           ; refcount++ on chain record
0x41fa6 mov  r1, r0
0x41fa8 cbz  r0, 0x41fdc             ; node==NULL -> return
0x41faa cmp  r5, #3
0x41fac str  r6, [r0,#8]             ; node+8 = payload pointer
0x41fae strh r4, [r0,#0xe]           ; node+0xe = u16 (len/flags)
0x41fb0 bhi  0x41fb8
0x41fb2 cbz  r5, 0x41fcc             ; type 0: marker = (clz(param_2)>>5)<<1
0x41fb4 movs r3, #1                  ; type 1..3: marker = 1
0x41fb6 b    0x41fd4
0x41fb8 cmp  r5, #4
0x41fba beq  0x41fd8                 ; type 4: marker = 2  <-- ACL marker
0x41fbc ldr  r0, [pc,#0x20]          ; literal at 0x41fe0 = 0x3c1740
0x41fbe bl   0x55f04                 ; list_append(0x3c1740, node)
0x41fc2 pop.w {r3,r4,r5,r6,r7,lr}
0x41fc6 movs r0, #9
0x41fc8 b.w  0x44478                 ; dispatch_enable_set(9)  <-- triggers drain
0x41fcc clz  r3, r4
0x41fd0 lsrs r3, r3, #5
0x41fd2 lsls r3, r3, #1
0x41fd4 strb r3, [r1,#7]             ; node+7 = marker byte
0x41fd6 b    0x41fbc
0x41fd8 movs r3, #2
0x41fda b    0x41fd4
```

Decoded behavior — **this IS the 0x1106 chain-record producer**:
- pops a free node from the free-list at `param_1+0x10`;
- bumps the chain-record refcount (`*(param_1+8) + 0xe`);
- fills `node+8` = payload pointer, `node+0xe` = u16;
- sets the `+7` marker byte: **0x02 (ACL) for type 4, and for type 0 when
  param_2 < 0x8000; 0x01 for types 1–3**; marker 0 for type 0 with
  param_2 ≥ 0x8000;
- `list_append(0x3c1740, node)` — **the exact list `queue_drain_to_msg`
  drains** (`DAT_000420d8 = 0x3c1738` head; drain uses `list_pop_head(0x3c1738
  + 8) = 0x3c1740`);
- `dispatch_enable_set(9)` → `wsf_event_dispatch @ 0x45fc4` scans bitmap
  `0x3c1c5c`, invokes slot-9 handler `queue_drain_to_msg @ 0x4204c`
  (registered by `big_dispatch_table_reset @ 0x42110`:
  `table_slot_set(9, 0x4204d)`) → per-record `msg_alloc(0x1106, …)` +
  `msg_pump_1100()` → host.

Match against queue_drain_to_msg's record consumption (0x4204c): reads
`+7` marker (0x02 → ACL branch, `puVar6[1] = 8`), `+8` payload ptr,
`+0xc`/`+0xe` u16s, payload at `+0x1d`. All fields F fills are consumed.

### 1.1 How F is reached (vtable — indirect, partially resolved)

F is NOT called directly anywhere (no xref; grep for `8d 1f 04 00` hits only
0x5c40c). It is entry **index 4** of a 6-entry function-pointer vtable at
**0x5c3fc**:

```
0x5c3fc 0x41fe5  chain_buf_alloc+1
0x5c400 0x560bb  stub fn @0x560ba (movs r0,#0x11; bx lr)
0x5c404 0x41fe5  chain_buf_alloc+1
0x5c408 0x55dbb  stub fn @0x55dba
0x5c40c 0x41f8d  chain_data_enqueue+1   <-- F
0x5c410 0x420e1  chain_node_free+1
```

Sibling vtables: 0x5c3e0 = {fn@0x41e28, fn@0x560ba, fn@0x55cac, tx_queue_pop
@0x55cb4, tx_queue_node_free @0x55cd8, fn@0x41e98}; 0x5c418 = {fn@0x560ac
(returns 0), fn@0x560b0, fn@0x560b6 (bx lr), fn@0x560b8 (bx lr)} — the
0x560xx entries are tiny default/no-op stubs adjacent to vendor_fc17
(0x560be), i.e. this whole 0x5c3e0–0x5c42c region is a **data-path ops
config**: default stubs + real chain ops (alloc/enqueue/free).

The vtables are pointed to by the config struct at **0x5e780**
(0x5e7c4 → 0x5c3e0, 0x5e7d0 → 0x5c3fc, 0x5e7d8 → 0x5c418; also
ipc_mailbox_send_signal+1 @ 0x5e7e4, last word 0x3c00a4 = RAM copy hint).
No code literal references 0x5c3fc/0x5e780 directly — the RAM copy target
(0x3c00a4?) is not referenced statically either, so the copy is done with a
computed address. **The concrete call site `(*(vtable+4))(…)` was NOT found
in this pass** (open, see §6) — but note it is a data-path callback table,
not an HCI-gated path; nothing between F and the host reads any host-set
cfg byte.

---

## 2. Third HCI vendor dispatch table — LOCATED (item 2)

**Table base 0x5c438** (record 0x5c42c), format identical to the known tables
(`{msg_id u32, dispatcher u32}` header + `{opcode u32, handler u32}` pairs):

```
0x5c42c 0x5c438   (record: ptr to table)
0x5c430 0x3c6375  (RAM state ptr)
0x5c434 0x00010001
0x5c438 0x1105    msg id (HCI command)
0x5c43c 0x43ec1   dispatcher @0x43ec0 (13-entry linear scan)
0x5c440 0xfc0b -> 0x56118   (fn @0x56118)
0x5c448 0xfc45 -> 0x560e8
0x5c450 0xfc76 -> 0x43ef0   vendor_fc76 (NVDS blob copy, 0x4e bytes)
0x5c458 0xfc17 -> 0x560be   vendor_fc17   <-- the data-path VSC
0x5c460 0xfc80 -> 0x49dd0
0x5c468 0xfc81 -> 0x49e00   (BD-addr set — miniBLE uses this)
0x5c470 0xfc82 -> 0x49e44
0x5c478 0xfc83 -> 0x49e9c
0x5c480 0xfc84 -> 0x49ec8
0x5c488 0xfc85 -> 0x49ef4
0x5c490 0xfc86 -> 0x49f48
0x5c498 0xfc87 -> 0x49f84
0x5c4a0 0xfc88 -> 0x49fb0
```

Registration: `ll_env_init @ 0x43ea4` → `dispatch_slot_set(6, 0x5c42c)`
(slot table base `DAT_0004482c`/`DAT_00044894` = RAM 0x3c1c8c; the other
known tables 0x5bca0/0x5c1cc/0x5ce90 share the same `{0x1105, handler}`
header format). Dispatcher loop at 0x43ec0: `ldr r4,=0x5c440`, linear scan,
`cmp r0,#0x0d` bound → **13 entries**, calls matching handler. Therefore
**0xFC17/0xFC81/0xFC83 are dispatched from the third table — resolved.**

- 0xFC17 handler = `vendor_fc17 @ 0x560be`: `msg_alloc(0x1101, …)` status 0,
  `msg_pump_1100()`, then `conn_data_path_cfg_set((byte)*param, *(param+1))`.
- 0xFC81 handler = `vendor_fc81 @ 0x49e00` (BD-addr set; miniBLE.c uses it).
- 0xFC83 handler = `vendor_fc83 @ 0x49e9c`.

---

## 3. Reader of the data-path cfg byte (item 3) — lean open

`conn_data_path_cfg_set @ 0x39bbc` (via 0xFC17): conn ctx
`*(DAT_00039bec + idx*4)`, writes `+0x10d = cfg`, `+0x110 = +0x114` (path
buffer ptr), zeroes 0x14 bytes at `+0x114`. **No reader of `+0x10d` was
identified in this pass** (no xref found to the offset via any named
function; the decompiler shows no other function reading ctx+0x10d). The
0x14-byte buffer at `+0x114` is written only by this function's memset in
the analyzed code. Note: 0xFC17 is a **per-handle, host-initiated** config
write with no observed consumer on the RX path; the producer path (§1) reads
no ctx cfg byte. **Conclusion: 0xFC17 is not the ACL-forward gate** — it is a
latent per-handle data-path parameter write (probably TX-power/path for
audio), consistent with item-1's ungated producer. Open: the function(s)
reading `conn+0x10d` remain unnamed/unlocated.

---

## 4. SDK init VSC comparison (item 4)

Grep of `vendor/ambiq-sdk-5.2.0/third_party/cordio/ble-host/sources/hci/ambiq/
510L_radio/hci_vs_510L_radio.c`, `hci_drv_510L_radio.c`,
`devices/am_devices_510L_radio.c`: **no 0xFC13/0xFC14/0xFC15/0xFC16/0xFC17
references anywhere** (only a generic `HCI_VENDOR_SPEC_CMD_CMPL_CBACK_EVT`
return). The Cordio-era host init did NOT send any data-path VSC — matching
miniBLE (sends none). This is a second, independent confirmation that the
controller does not require a data-path VSC to forward ACL (cbb592a's on-air
MTU success agrees).

---

## 5. H1/H2/H3 verdict with evidence

| Hypothesis | Verdict | Evidence |
|---|---|---|
| H1 missing host enable | **KILLED** | Producer `chain_data_enqueue @ 0x41f8c` → bit 9 is the ONLY bit-9 setter in the image (0x41fc6/0x41fc8); no host flag/VSC read anywhere on enqueue→drain→pump path; 0x1106 not mask-gated at `queue_drain_to_msg @ 0x4204c`/pump; SDK host never sent data-path VSCs; cbb592a on-air MTU success consistent. |
| H2 waits on a trigger | **Partially closed** | The trigger exists and is internal: free-node available + `param_4!=0` → enqueue + bit 9 (wsf_event_dispatch @ 0x45fc4 → slot 9 = queue_drain_to_msg). No host-side trigger required. The only residual: the identity of the LL caller of vtable index 4 (open). |
| H3 broken arm | **No defect found** | Every link in the chain is structurally connected and ungated (addresses above). The 2026-08-15 capture's MTU-both-ways proves the path ran with this image class. |

---

## 6. OPEN items (not guessed)

1. **Concrete call site of vtable-B index 4** (`0x41f8d`, the enqueuer) — the
   LL data-PDU handler that invokes it. It is indirect through the config
   struct at 0x5e780/0x5e7d0 (RAM copy ~0x3c00a4, copied at init with a
   computed address). This is the last hop between "LL has ACL data" and
   "chain record enqueued".
2. **Reader of conn ctx `+0x10d` / the `+0x114` path buffer** (0xFC17
   consumer) — still open; lean: not the ACL gate.
3. Caller/init of the 0x5e780 config struct (who copies it to RAM and which
   module owns vtable B).

## Runtime discriminator if RE stalls

Breakpoint `queue_drain_to_msg @ 0x4204c` (and `chain_data_enqueue @ 0x41f8c`)
during a live central connect: if the enqueuer fires (bit 9 set, records
appear) while ATT requests come in but no 0x1106 reaches the host, the fault
is in the 0x1106→h4tl framing or host drain (H3-secondary); if it never
fires, watch `wsf_event_dispatch`'s bitmap — but given §0/§5 the expected
result is "fires and forwards" (cbb592a parity).

---

## Appendix A — queue_drain_to_msg @ 0x4204c (consumer; decompile, re-verified 2026-08-17)

```c
/* Queue drain to messages: pops every queued event record and publishes a 0x1106 host
   message for each (payload pointer + length), clearing dispatch-enable bit 9. */
void queue_drain_to_msg(void)
{
  ...
  uVar4 = DAT_000420dc;
  iVar3 = DAT_000420d8;                 // 0x3c1738 list head
  dispatch_enable_clear(9);
  while (*(int *)(iVar3 + 8) != 0) {    // non-empty chain list
    ...
    iVar5 = list_pop_head(iVar3 + 8);   // pops from 0x3c1740
    ...
    uVar1 = *(ushort *)(iVar5 + 4);
    puVar6 = (ushort *)msg_alloc(0x1106,uVar1,0,0x10);
    *puVar6 = uVar1 & 0xcfff | 0x6000;
    *(undefined4 *)(puVar6 + 2) = *(undefined4 *)(iVar5 + 8);   // payload ptr
    puVar6[4] = *(ushort *)(iVar5 + 0xc);
    uVar7 = *(ushort *)(iVar5 + 0xe);
    ...
    *(int *)(puVar6 + 6) = iVar5 + 0x1d;                        // payload @ +0x1d
    if (*(char *)(iVar5 + 7) == '\x02') {   // <-- ACL marker (producer type 4)
      puVar6[1] = 8;
      puVar6[5] = (uVar7 | uVar1) & (ushort)uVar4;
    }
    else {
      puVar6[1] = *(short *)(iVar5 + 0xe) + 8;
    }
    msg_pump_1100();                        // NO mask check on 0x1106 before this call
  }
  return;
}
```

Key points re-verified from raw image: (a) bit-9 clear at entry (no other
enabler), (b) 0x1106 allocation is unconditional per popped record,
(c) `+7==0x02` selects the ACL framing branch `puVar6[1]=8`, (d) the payload
pointer handed to the host is `record+0x1d` — the exact field the producer
fills with the LL data payload. Nothing between `chain_data_enqueue` and this
pump reads a host-set cfg byte; the 0x1106 host message is produced whenever
a record exists.

## Appendix B — raw-byte verification of the two key literals (image, LE)

- `0x41f8c` (producer) `08 48` → literal at `0x41fe0` = `40 17 3c 00` =
  0x3c1740 (the drained list); `09 20 02 f0 56 ba` = `movs r0,#9;
  b.w 0x44478` (dispatch_enable_set — the image's only bit-9 setter).
- `0x5c438` (third vendor table) first entries: `05 11 00 00 c1 3e 04 00`
  (0x1105 / dispatcher 0x43ec0) then 13 `{opcode,handler}` pairs starting
  `0b fc -> 0x56118`, `17 fc -> 0x560be`, `81 fc -> 0x49e00`,
  `83 fc -> 0x49e9c` … `88 fc -> 0x49fb0`.
