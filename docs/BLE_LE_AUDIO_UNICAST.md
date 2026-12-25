# BLE LE Audio Unicast (CIS) — Engineering Spec

**Scope:** what it takes to reach *working* LE Audio unicast (Connected Isochronous
Stream / CIS) on the KIN BLE peripheral stack: the BTDM v1.4.0 controller
(Ghidra project `ap510l_cm4`, `artifacts/radio/cm4_btdm_v1p4p0_raw.bin`) plus
the standalone `ports/miniBLE/` LE host.

**Status:** host-test level implemented; firmware wiring not done. The
standalone `ports/miniBLE/` host now carries a **simplified subset** of the LE
Audio host layer — an ASE state machine with ASCS v1.0 §3.6 Control Point
opcode/response-code dispatch (CP responses transmitted as indications, Sink
ASE notifications after state changes), CIG lifecycle tracking, an ISO SDU
ring fed by the HCI ISO (0x05) radio path, and an LC3 codec vtable — plus
host-tested classic BR/EDR host components (L2CAP-classic, SDP client, AVDTP,
AVRCP target, SBC, A2DP sink). All of it is exercised by `tests/test_miniBLE.c`
and **none of it is linked into the firmware image yet**. The LE Audio layer
rides on miniBLE, which is the target runtime host — the Cordio → miniBLE
migration is in progress (see [BLE_MIGRATION.md](BLE_MIGRATION.md)). What is
still missing is firmware data-path wiring: the full ASCS
v1.0 §3.6 edge cases (Config ASE and Start, reconfiguration from later states,
server-initiated Receiver Start Ready, codec/metadata validation), the CIG
lifecycle in the runtime host, LC3 encode/decode on the M55, and firmware
routing of ISO SDUs from the ring into the audio pipeline. This document is
the engineering plan for closing that gap.

**Companion docs:** [BLUETOOTH.md](BLUETOOTH.md) (stack diagram + readiness
summary), [STATUS.md](STATUS.md) (controller RE feature surface),
[ROADMAP.md](ROADMAP.md) (Phase 3), [BLE_MIGRATION.md](BLE_MIGRATION.md)
(Cordio → miniBLE host migration), [BLE_BRINGUP_INVESTIGATION.md](BLE_BRINGUP_INVESTIGATION.md)
(transport bring-up history).

---

## 1. Current state inventory

### 1.1 What exists today in `ports/miniBLE/`

| Layer | Item | Location | Notes |
|---|---|---|---|
| HCI ISO primitives | `hci_le_set_cig_params` (0x204B) | `hci_mini.c` | Encodes CIG-level + per-CIS params from `hci_cig_params_t` / `hci_cis_params_t`; host-tested |
| HCI ISO primitives | `hci_le_create_cis` (0x204D) | `hci_mini.c` | Encodes `hci_cis_conn_t` (CIS_Handle ↔ ACL_Handle) pairs; host-tested |
| HCI ISO primitives | `hci_le_remove_cig` (0x204E) | `hci_mini.c` | One-byte CIG_ID; host-tested |
| HCI ISO primitives | `hci_le_accept_cis_request` (0x204F) / `hci_le_reject_cis_request` (0x2050) | `hci_mini.c` | Host-tested |
| HCI ISO primitives | `hci_le_setup_iso_data_path` (0x2052) / `hci_le_remove_iso_data_path` (0x2053) | `hci_mini.c` | LC3 coding format `HCI_CODING_FORMAT_LC3` (0x06) defined; host-tested |
| HCI ISO primitives | `hci_le_create_bis` (0x2051) | `hci_mini.c` | Broadcast TX path — **not used for unicast sink** |
| GATT | PACS service (0x1850) registered | `le_audio_services.c` | Sink PAC (mono, Front-Left, 48 kHz, 10 ms, 40 octets), Source PAC (empty), Available/Supported Audio Contexts (Media) |
| GATT | ASCS service (0x184E) registered | `le_audio_services.c` | Sink ASE (0x2BC4), Source ASE (0x2BC5), ASE Control Point (0x2BC6) — all present as attributes |
| LE Audio host | ASE state machine subset | `le_audio_services.c` | `ase_transition(state, opcode)` + `handle_ase_ctrl_pt()`: **ASCS v1.0 Table 3.5 seven-state model** (Idle 0x00, Codec Configured 0x01, QoS Configured 0x02, Enabling 0x03, Streaming 0x04, Disabling 0x05, Releasing 0x06), **Table 3.6 Control Point opcodes** (Config ASE 0x01 — used for both codec and QoS config, discriminated by state; Disable ASE 0x03; Release ASE 0x04; Update Metadata 0x05; Start 0x06; Stop 0x08; Config ASE and Start 0x02 / Receiver Start Ready 0x07 → Op Code Not Supported with Number_of_ASEs = 0xFF per §3.6.1.3), **Table 3.7 response codes**, Config-QoS param parse (Codec Configured → QoS Configured on acceptance), CP response transmitted as an ATT indication, Sink ASE notifications after every state change. Sink-only chain Idle → Codec Configured → QoS Configured → Enabling → Streaming → Disabling → Releasing → Idle (Enabling → Streaming driven by the LE CIS Established event). Public API: `le_audio_ase_get_state()` / `set_state()` / `get_cis_params()` / `get_sdu_interval()`. **ASCS v1.0 §3.6 simplified subset — the full edge cases (reconfiguration from later states, server-initiated Receiver Start Ready, codec/metadata content validation, real CIS teardown in Disabling/Releasing) remain open** (see §1.2); host-tested |
| LE Audio host | ASE Control Point write path | `le_audio_services.c` | `write_ase_ctrl_pt()` memcpy's into `s_ase_ctrl_pt[64]` (grown from 20 — a Config ASE PDU with codec + QoS + metadata can exceed 20 octets; no silent truncation of conformant writes) then dispatches to `handle_ase_ctrl_pt()`; registered as the GATT write callback for ASCS 0x2BC6. Host-tested through the ATT write path in `tests/test_miniBLE.c` |
| LE Audio host | CIG lifecycle tracking | `mini_cig.c/h` | `mini_cig_init()` / `add_cis()` / `lookup_by_id/ase/cis()` / `remove_cis()` / `teardown_ordered()`; static no-malloc table (1 CIG × 2 CIS); CIG_ID → CIS_Handle → ACL_Handle → ASE bookkeeping. Host-tested |
| LE Audio host | ISO SDU ring + LE Meta ISO events | `mini_iso.c/h` | `mini_iso_handle_le_meta()` handles 0x1A (CIS Request → auto-accept via `hci_le_accept_cis_request`), 0x1B (CIS Established → marks CIG-layer CIS established **and drives the sink ASE Enabling → Streaming** per ASCS §3.6.2), 0x1C (CIS Terminated → removes CIS). `mini_iso_handle_acl_iso()` + `mini_iso_get_next_sdu()` SDU ring (4 × 256 B, no malloc), fed by the HCI ISO (0x05) branch of `hci_mini_radio_rx()`. Host-tested |
| LE Audio host | LC3 codec vtable | `lc3.c/h`, `iso_codec.h` | `iso_codec_ops_t` (init / feed_iso_frame / next_pcm_block / reset); LC3 decoder for 48 kHz / 10 ms / mono; auto-bound via constructor `iso_codec_bind()` → `g_iso_codec`. Host-tested |
| GATT | 128-bit UUIDs, long reads/writes, indications, notify | `gatt_mini.c` | Foundation only; the ASE logic lives in `le_audio_services.c` on top |
| Security | Legacy SMP Just Works + LESC DHKey hook | `smp_mini.c` | `compute_confirm` / `compute_stk` with TK=0; `smp_mini_handle_le_meta()` has a DHKey Complete hook, but **no P-256/DHKey exchange** — LE Secure Connections remain absent |
| Classic BR/EDR | L2CAP Classic | `l2cap_classic.c/h` | Connection-oriented channels + signaling for SDP/AVDTP/AVCTP PSMs; `l2cap_classic_init/process_acl/connect/disconnect/send/find_by_psm`; routed from `miniBLE.c` ACL path (CID 0x0001). Host-tested |
| Classic BR/EDR | SDP client | `sdp_client.c/h` | Service discovery (Service Search/Attr PDUs); `sdp_discover_services`, `sdp_find_a2dp_sink`, `sdp_find_avrcp_target`. Host-tested |
| Classic BR/EDR | AVDTP 1.3 | `avdtp.c/h` | Signaling: Discover / Get Capabilities / Set Configuration / Open / Start / Suspend / Close / Abort + SBC config; `avdtp_init/process_data/send_*`; routed from `miniBLE.c` ACL path (CID 0x0019). Host-tested |
| Classic BR/EDR | AVRCP Target | `avrcp_target.c/h` | Get Capabilities, Get Player Status, Set Absolute Volume, notifications; `avrcp_target_init/process_data/send_*`; routed from `miniBLE.c` ACL path (CID 0x0017). Host-tested |
| Classic BR/EDR | SBC codec | `sbc.c/h` | `sbc_decoder_init`, `sbc_decode` (core of ISO 14496-3 / A2DP SBC). Host-tested |
| Classic BR/EDR | A2DP Sink | `a2dp_sink.c/h` | SDP → Set Config → Open → Start → Streaming state machine; `a2dp_sink_init/start/stop/process_media/get_info`. Host-tested |

### 1.2 What is still missing (the real LE Audio work)

| Missing piece | Spec anchor | What exists instead today |
|---|---|---|
| Full ASCS §3.6 edge cases | ASCS v1.0 §3.6 | The host subset in `le_audio_services.c` uses the **correct ASCS Table 3.6 opcodes**, the **seven-state Table 3.5 model** and **Table 3.7 response codes** (with the §3.6.1.3 Number_of_ASEs = 0xFF collapse for Op Code Not Supported / Invalid ASE ID), but it is still a simplification: **Config ASE and Start (0x02) is not implemented** (responds Op Code Not Supported with Number_of_ASEs = 0xFF), Config ASE is rejected from states after QoS Configured (full ASCS allows reconfiguration from more states), the server-initiated **Receiver Start Ready (0x07)** flow is not used (Enabling → Streaming is driven directly by LE CIS Established), codec/metadata content is not validated (no Invalid Codec / Invalid Codec Configuration / Invalid Metadata responses), and Disabling/Releasing are terminal host-model states with no real CIS teardown — Release completes Releasing → Idle immediately, whereas real ASCS holds Releasing until the CIS is disconnected |
| CP response / ASE notification flow vs full ASCS §3.6.1.3–3.6.1.4 | ASCS v1.0 §3.6.1.3–4 | The CP response **is** now transmitted as an ATT indication on the Control Point and the Sink ASE **is** notified after each state change, but: the indication/notification are sent unconditionally (gatt_mini's send paths do not gate on CCCD and do not track the Handle Value Confirmation), and the Sink ASE notification carries only the state octet, not the full ASE value (config/metadata) |
| CIG lifecycle in the runtime | BT Core Vol 4 Part E §5.4 | `mini_cig.c` exists and is host-tested, but is **not linked into the firmware image yet** (the runtime host is Cordio while the miniBLE migration is in progress — see [BLE_MIGRATION.md](BLE_MIGRATION.md)); nothing in the runtime drives CIG creation/teardown |
| LC3 on the M55 / DSP path | BT Core Vol 4 Part E §5.2 (codec ID 0x06) | The `iso_codec_ops_t` vtable exists and `lc3.c` decodes 48 kHz / 10 ms / mono on the host, but there is no codec → PCM → `aic3204_write()` chain in the firmware; `feed_iso_frame` / `next_pcm_block` are never called by the runtime. (HCI ISO 0x05 packets are now routed to the SDU ring at the host layer — the remaining work is firmware wiring of that ring into the audio pipeline, plus ISO-SDU fragmentation/reassembly in `mini_iso_handle_acl_iso()`, which today treats the whole payload as one SDU) |
| Scan results surfaced | — | `hci_evt_handler` still has no `HCI_LE_ADV_REPORT` case (not needed for the peripheral/sink role, but it means a miniBLE-based source path cannot discover peers today) |
| LE Secure Connections | BT Core Vol 4 Part H §2.3.5 | `smp_mini_handle_le_meta()` has a DHKey Complete hook, but there is no P-256/DHKey exchange — pairing stays legacy Just Works |
| BASS service table | BASS v1.0 | UUID (0x184F) + characteristic constants defined in `le_audio_services.h`, but **no service table is registered**; irrelevant to unicast CIS, relevant only if broadcast is ever pursued |

Additional gaps that touch the unicast path even before audio flows:

- **Source ASE is kept permanently Idle and rejected with direction-not-supported.** KIN is a sink-only device (no capture; `s_source_pac` is empty). The Source ASE characteristic stays permanently Idle; the Control Point rejects every opcode targeting source ASE IDs with `ASE Direction Not Supported` (0x04) — previously it returned the generic `INVALID_ASE_ID`.

### 1.3 Controller capability (for context)

The BTDM v1.4.0 controller exposes the ISO host-HCI opcodes through its
host-facing table at `0x5bca8` (89 entries): `le_set_cig_params` 0x204B,
`le_create_cis` 0x204D, `le_remove_cig` 0x204E, `le_accept_cis_request` 0x204F,
`le_reject_cis_request` 0x2050, `le_setup_iso_data_path` 0x2052,
`le_remove_iso_data_path` 0x2053. LE 1M/2M/Coded PHY, extended adv, and
periodic adv are all present. See `docs/STATUS.md` → "BTDM v1.4.0 controller —
RE feature surface".

**Critical framing caveat:** BIG sync commands (0x2068–0x206F) are **not**
host-HCI opcodes. They live in the controller's ISO/system table at `0x5ce50`
(slot dispatch / RAM system requests). `hci_mini.c` keeps
`hci_le_big_create_sync` / `hci_le_big_terminate_sync` **for reference only and
must not be sent to the host HCI path.** Unicast CIS is unaffected by this
caveat — the CIS opcodes above are genuine host-HCI opcodes.

---

## 2. CIS connection flow

Host-side sequence for KIN in the **peripheral (sink)** role. Steps that name a
specific `hci_mini` function are the exact call; the wire layouts of every ISO
command are in [Appendix A](#appendix-a-iso-command-wire-layouts).

### 2.1 Reference flow (KIN owns the CIG)

This is the full sequence when the device itself drives the ISO side. It is the
sequence the primitives were built for and the one host tests should exercise.

1. **Advertising** — `mini_ble_adv_start()`:
   `hci_le_set_adv_params` (0x2006, adv type 0 = connectable undirected),
   `hci_le_set_adv_data` (0x2008), `hci_le_set_adv_enable` (0x200A).
2. **ACL connect** — central connects. `hci_evt_handler` receives
   `HCI_EVT_LE_META` / `HCI_LE_CONNECTION_COMPLETE` (0x01) (or Enhanced 0x0A),
   calls `conn_add()`, raises `MINI_BLE_EVT_CONNECTED`. Handle the
   `HCI_LE_LTK_REQUEST` (0x09) subevent during encryption as today.
3. **GATT discovery of ASCS** — the client discovers primary services
   (0x2800): PACS 0x1850 at base 0x0010, ASCS 0x184E at base 0x0020. It reads
   Sink PAC (0x2BC9) to learn capabilities, Available/Supported Audio Contexts
   (0x2BCD/0x2BCE), and the Sink ASE (0x2BC4) — which reads Idle (0x00).
4. **ASE Control Point Config opcode** — client writes the ASE Control Point
   (0x2BC6) with opcode 0x01 (`Config ASE`) + ASE ID + codec config. **This is
   where the ASE state machine runs** — the host layer in
   `le_audio_services.c` dispatches the ASCS Table 3.6 opcodes and advances the
   sink ASE (Section 3). On success the device sends an ATT **indication** on
   the Control Point with the per-ASE response codes (ASCS §3.6.1.3) and
   notifies the Sink ASE characteristic with the new state (ASCS §3.6.1.4).
5. **LE Set CIG Parameters** — `hci_le_set_cig_params(&cig)` (0x204B) with a
   `hci_cig_params_t` matching the negotiated config: `cig_id`, 10 000 µs SDU
   interval, sequential packing, unframed, 20 ms max transport latency, and one
   `hci_cis_params_t` (mono, `max_sdu_c_to_p` 40, PHY 1M or 2M, burst 1). The
   Command Complete carries the assigned `CIG_ID` and per-CIS `CIS_Handle`s —
   **this is where CIG bookkeeping must begin** (Section 4).
6. **LE Create CIS** — `hci_le_create_cis(1, &conn)` (0x204D) with
   `hci_cis_conn_t { .cis_handle = <from step 5>, .acl_handle = <from step 2> }`.
7. **LE Setup ISO Data Path** — `hci_le_setup_iso_data_path(cis_handle,
   HCI_ISO_PATH_DIR_INPUT, HCI_ISO_PATH_HCI, HCI_CODING_FORMAT_LC3, 0, 0,
   delay_3, codec_cfg, codec_cfg_len)` (0x2052). For a sink the direction is
   **input** (0x00) — data flows controller → host. Path ID 0 = HCI.
8. **CIS Established event handling** — `HCI_LE_CIS_ESTABLISHED` (0x1B):
   parse status + Connection_Handle; on success drive the ASE Enabling →
   Streaming transition (the host subset in `mini_iso.c` does this directly)
   and (if the sink is ready) send the ASCS `Receiver Start Ready` (opcode
   0x07) notification on the Control Point — the server-initiated 0x07 flow
   is not implemented in the host subset.
9. **ISO data reception routing** — HCI ISO packets (type 0x05) arrive on the
   CIS handle. `hci_mini_radio_rx()` now has an `HCI_PKT_ISO` (0x05) case: it
   parses the Connection_Handle (PB flag masked like ACL) and
   Data_Total_Length and hands the payload to `mini_iso_handle_acl_iso()` →
   the SDU ring (Section 5). Still open at the host layer: ISO-SDU
   fragmentation/reassembly (a frame split across HCI packets via the PB
   flag) and the firmware path from the ring to the LC3 decoder → PCM →
   audio service.

### 2.2 Realistic peripheral-sink variant (central owns the CIG)

In the common arrangement (phone/desktop is the LE Audio **source**), the
central is the CIG owner and sends LE Set CIG Parameters / LE Create CIS
itself. KIN's host sequence is then:

1–4. Same as 2.1 (advertise, ACL connect, GATT discovery, ASE Config).
5. **LE CIS Request event** — controller raises `HCI_LE_CIS_REQUEST` (0x1A)
   carrying `CIS_Handle` + `ACL_Handle`. miniBLE's `hci_evt_handler` forwards
   unhandled LE Meta subevents to `mini_iso_handle_le_meta()`, which consumes
   0x1A (host-tested).
6. **Accept/Reject** — `mini_iso_handle_le_meta()` currently **auto-accepts**
   every CIS request via `hci_le_accept_cis_request(cis_handle)` (0x204F).
   Rejection — `hci_le_reject_cis_request(cis_handle, reason)` (0x2050) when no
   ASE is in a startable state — is not yet wired.
7. **LE Setup ISO Data Path** — same as 2.1 step 7.
8–9. Same as 2.1 steps 8–9 (CIS Established + ISO RX).

The 0x204F/0x2050 accept/reject encoders exist and are host-tested; the 0x1A
event case that triggers them now exists in `mini_iso_handle_le_meta()`
(host-tested) and drives 0x204F. The accept path is unconditional today — the
ASE-state gating that decides accept-vs-reject is part of the full ASCS §3.6
work. Note the CIS handle is **not an ACL handle** — see Section 4.

### 2.3 Key events the event handler must learn

| HCI LE Meta subevent | Opcode | Purpose |
|---|---|---|
| LE CIS Request | 0x1A | Controller asks the host to accept/reject a CIS (central-initiated flow) |
| LE CIS Established | 0x1B | CIS is up; carries sync delay, transport latency, PHY, PDU sizes, ISO interval |
| LE CIS Terminated | 0x1C | CIS went down; carry reason + final sync/latency stats |

Plus HCI ISO data packets (HCI packet type 0x05 — now routed to the SDU ring
by `hci_mini_radio_rx()`) and `HCI_EVT_DISCONNECT` (0x05) when the CIS handle
is disconnected. Today `mini_iso_handle_le_meta()` parses 0x1A (CIS Request →
accept) and 0x1B/0x1C (CIS Established / Terminated) at the **CIG-layer level**
(marking/removing the `mini_cis_t` slot); 0x1B additionally drives the sink
ASE Enabling → Streaming transition (ASCS §3.6.2). `HCI_EVT_DISCONNECT` on a CIS
handle is not special-cased (distinct from the LE Meta 0x1C path).

---

## 3. ASE state machine spec

Per ASCS v1.0 §3.6. This section specifies the **Sink ASE** state machine. A
simplified subset of it is already implemented in `le_audio_services.c` (see
§1.1); this section is the full ASCS behavior the subset does not yet provide.
KIN exposes sink ASEs only.

### 3.1 States

ASCS v1.0 Table 3.5 defines **seven** ASE_State values (verified against the
authoritative Zephyr BAP implementation, `bt_bap_ep_state`). There is no
"Configuring" state and no state 0x07:

| State | Value | Meaning |
|---|---|---|
| Idle | 0x00 | No config, no CIS; the ASE is available for configuration |
| Codec Configured | 0x01 | Codec ID + sampling freq + frame duration + channel count + octets per frame accepted |
| QoS Configured | 0x02 | SDU interval, framing, PHY, max SDU, max transport latency accepted; CIS not yet established |
| Enabling | 0x03 | Start accepted; the server is configuring the ASE / CIS establishment in progress |
| Streaming | 0x04 | CIS established; ISO data flowing |
| Disabling | 0x05 | Stop/Disable accepted; ISO data path being torn down |
| Releasing | 0x06 | Release accepted; ASE will return to Idle once the CIS is disconnected |

### 3.2 Control Point opcodes

| Opcode | Name | Direction |
|---|---|---|
| 0x01 | Config ASE | client → server |
| 0x02 | Config ASE and Start | client → server |
| 0x03 | Disable ASE | client → server |
| 0x04 | Release ASE | client → server |
| 0x05 | Update Metadata | client → server |
| 0x06 | Start | client → server |
| 0x07 | Receiver Start Ready | **server → client** (sink uses this) |
| 0x08 | Stop | client → server |

> **Implementation note:** the state machine in `le_audio_services.c` uses
> exactly the ASCS Table 3.6 opcode values and the seven-value Table 3.5
> state model. The host subset implements Config ASE (0x01, for both the
> codec and QoS config steps), Disable ASE (0x03), Release ASE (0x04), Update
> Metadata (0x05), Start (0x06) and Stop (0x08); Config ASE and Start (0x02)
> and the server-initiated Receiver Start Ready (0x07) are recognized but not
> implemented — both respond Op Code Not Supported (0x01) with
> Number_of_ASEs = 0xFF (ASCS §3.6.1.3).

### 3.3 Sink ASE transitions

ASCS v1.0 §3.6.2 sink flow over the seven Table 3.5 states. The implemented
host subset in `le_audio_services.c` follows this flow for the transitions it
implements; the deviations (immediate Releasing → Idle, terminal
Disabling/Releasing with no real CIS teardown, no reconfiguration from later
states) are called out inline.

```
   Config ASE (0x01) codec   Config ASE (0x01) QoS   Start (0x06)
Idle ───────────────────► Codec Configured ───────► QoS Configured ──► Enabling
                                                                          │
                                                LE CIS Established (0x1B)│
                                                                          ▼
   Disable ASE (0x03)                                             Streaming
   ───────────────────────────────────────────────────────────► Disabling
                                                                          │
   Stop (0x08)                                                           │
   ───────────────────────────────────────────────────────────► Releasing
                                                                          │
   Release ASE (0x04) — real ASCS holds Releasing until the CIS is       │
   disconnected, then completes to Idle                                  ▼
                                                                       Idle
```

Rules:

- **Config ASE (0x01)** is the only transition out of Idle for the sink path.
  A Config ASE with codec fields moves Idle → Codec Configured; a Config ASE
  with QoS fields moves Codec Configured → QoS Configured. (0x02 "Config ASE
  and Start" would collapse both into one write but is not implemented here —
  it responds Op Code Not Supported.)
- **Start (0x06)** from QoS Configured moves the ASE to Enabling (CIS setup in
  progress). The ASE stays in Enabling until the CIS is established.
- **Enabling → Streaming** fires when the CIS is up. The implemented host
  subset drives it directly from LE CIS Established (HCI LE Meta 0x1B) in
  `mini_iso.c`; it does not use the server-initiated **Receiver Start Ready
  (0x07)** flow.
- **Disable ASE (0x03)** from Streaming moves the ASE to Disabling (ISO data
  path being torn down). In the host subset Disabling is terminal — there is
  no real CIS teardown, so the ASE cannot return to QoS Configured. Real ASCS
  returns the ASE to QoS Configured once the data path is torn down.
- **Stop (0x08)** from Disabling moves the ASE to Releasing. In the host
  subset this is the only way out of Disabling (real ASCS uses Stop plus CIS
  teardown to reach QoS Configured for the source path).
- **Release ASE (0x04)** from Releasing returns the ASE to Idle. **Immediate
  simplification:** real ASCS holds the ASE in Releasing until the CIS is
  disconnected (LE CIS Terminated / HCI Disconnect), then completes to Idle.
  The host subset has no CIS teardown, so Releasing → Idle completes on the
  Release opcode itself.
- **Update Metadata (0x05)** is valid in Codec Configured, QoS Configured,
  Enabling and Streaming; the ASE stays in its state. From any other state →
  Invalid ASE State (0x06).
- **Invalid input** — unknown opcode, Config ASE and Start (0x02), Receiver
  Start Ready (0x07) from the client, a wrong ASE ID, or a config the device
  cannot honour must produce an ASE Control Point response with an error code
  and no state change. Response codes 0x01 (Op Code Not Supported) and 0x02
  (Invalid ASE ID) additionally collapse the response to Number_of_ASEs = 0xFF
  with no per-ASE list (ASCS §3.6.1.3).

### 3.4 What KIN should expose

- **Sink only.** One Sink ASE (matching the `s_sink_pac` placeholder in
  `le_audio_services.c`): Media context (0x0002), mono (1 channel), 48 kHz,
  10 ms frames, 40 octets per codec frame, 1 codec frame per SDU, Front-Left
  location. The Source ASE characteristic is a placeholder and should be either
  dropped or left permanently Idle with the Control Point rejecting source-ASE
  Config writes.
- **Codec ID LC3 (0x06)** in every Config ASE the device accepts; company/vendor
  codec IDs zero.
- **Responses:** every accepted opcode produces a Control Point response
  notification; every ASE state change produces a Sink ASE notification with
  the new `ASE_State` octet and (in QoS Configured, Enabling, Streaming,
  Disabling) the associated config/metadata. The existing `GATT_PERM_NOTIFY`
  on the Sink ASE and the `0x2902` CCCDs are already registered.

---

## 4. CIG lifecycle

### 4.1 Data structures (no malloc)

The CIG layer uses a static, pre-allocated table keyed by CIG, with per-CIS
state. **This layer now exists** in `mini_cig.c/h` (see §1.1); the layout below
is the original proposal and matches the code closely, with two differences:
the code tracks CIS/CIG lifecycle through `mini_cis_state_t` /
`mini_cig_state_t` enums (Idle / Configuring / Established / Disconnecting /
Teardown) rather than plain `state` + `in_use` flags, and it keeps the
`cis_handle` in the CIS slot. The `hci_cis_conn_t` wire pair used by
`le_create_cis` is built from the table at connect time. Proposed layout:

```c
#define MINI_CIG_MAX      1      /* one active CIG is enough for a sink */
#define MINI_CIS_PER_CIG  2      /* headroom; sink realistically needs 1 */

typedef struct {
    uint8_t  cis_id;             /* from hci_cis_params_t.cis_id */
    uint16_t cis_handle;         /* assigned by LE Set CIG Parameters cmd complete */
    uint16_t acl_handle;         /* from LE Connection Complete */
    uint8_t  ase_id;             /* Sink ASE index this CIS serves */
    uint8_t  path_in_configured; /* LE Setup ISO Data Path (input) done */
    uint8_t  path_out_configured;
    uint8_t  state;              /* mirrors the ASCS ASE state (Section 3.1) */
    bool     in_use;
} mini_cis_t;

typedef struct {
    uint8_t  cig_id;
    uint8_t  num_cis;
    mini_cis_t cis[MINI_CIS_PER_CIG];
    bool     in_use;
} mini_cig_t;
```

### 4.2 Handle mapping

- **ACL handle** comes from `HCI_LE_CONNECTION_COMPLETE` and is tracked today in
  miniBLE's `s_conns[]` (`conn_add`/`conn_remove`).
- **CIS handles** are assigned by the controller in the `LE Set CIG Parameters`
  Command Complete and carried by `LE CIS Request` / `LE CIS Established` /
  `LE CIS Terminated`. They are **independent of ACL handles** — do not feed a
  CIS handle into the ACL `conn_add()`/`conn_remove()` helpers. The
  `mini_cis_t.acl_handle` field is the join: `hci_cis_conn_t {.cis_handle,
  .acl_handle}` is exactly the mapping `le_create_cis` needs.
- The CIG layer must also be told which `CIS_Handle` belongs to which `ASE_ID`
  (the ASCS Control Point works in ASE IDs; HCI works in CIS handles). The
  join happens at Start time: the device knows its single sink ASE, so the
  mapping is 1:1 for a mono sink; keep the `ase_id` field anyway.

### 4.3 Lifecycle

1. **Create:** `hci_le_set_cig_params` → on Command Complete success, record
   `cig_id`, `num_cis`, and each `cis_handle` into a `mini_cig_t`.
2. **Establish:** `hci_le_create_cis` with the recorded handles; on
   `LE CIS Established` mark the CIS active and move the ASE to Streaming.
3. **Stream:** ISO packets flow on `cis_handle` (Section 5).
4. **Teardown** (in order):
   a. Client writes `Release ASE` (0x04) → ASE → Releasing.
   b. `hci_le_remove_iso_data_path(cis_handle, HCI_ISO_PATH_DIR_INPUT)` (0x2053)
      — or `hci_disconnect(cis_handle, reason)` (0x0406) which also terminates
      the CIS.
   c. `HCI_LE_CIS_TERMINATED` (0x1C) or `HCI_EVT_DISCONNECT` (0x05) on the CIS
      handle → free the `mini_cis_t` slot, ASE → Idle.
   d. When the last CIS of the CIG is gone: `hci_le_remove_cig(cig_id)`
      (0x204E) → free the `mini_cig_t` slot.
5. **CIS request rejection:** the acceptor path (Section 2.2) uses
   `hci_le_reject_cis_request` with a BT error reason (e.g., 0x0D
   `Rejected Due To No Suitable Channel Or Resources`) when no ASE is in a
   startable state.

---

## 5. LC3 integration notes

The LC3 codec is a **Phase 3 audio-DSP-side concern** (`src/audio_service.c`
territory). This section specifies only the interface miniBLE needs.

### 5.1 Interface miniBLE needs from the codec

A codec ops vtable (mirroring the `player_audio_ops_t` pattern already used for
the MP3 player) so the ISO layer is codec-agnostic and host-testable. **This
vtable now exists** in `iso_codec.h` and is implemented by `lc3.c` (auto-bound
via a constructor calling `iso_codec_bind()`):

```c
typedef struct {
    void (*init)(void);                                      /* lc3_decoder_init */
    int  (*feed_iso_frame)(uint16_t conn_handle,
                           const uint8_t *sdu, uint16_t len); /* one LC3 frame per SDU */
    int  (*next_pcm_block)(int16_t *out, uint16_t max_samples); /* 480 mono @ 48 kHz/10 ms */
    void (*reset)(void);
} iso_codec_ops_t;
```

`lc3.c` implements a minimal LC3 decoder for the PAC placeholder configuration
(48 kHz / 10 ms / mono: 40 octets → 480 PCM samples). What does not exist yet
is any runtime caller: `feed_iso_frame` / `next_pcm_block` are never invoked
from the firmware path (see §5.2), and there is no encoder (the source path is
unused for a sink).

### 5.2 ISO data path (the remaining HCI plumbing)

1. `hci_mini_radio_rx()` has an `HCI_PKT_ISO` (0x05) case: it parses
   `Connection_Handle` (2, bits 12-15 = PB/TS flags, masked like ACL),
   `Data_Total_Length` (2), and routes the payload to
   `mini_iso_handle_acl_iso()` → the SDU ring. **Done at host-test level.**
2. An ISO reassembly buffer sized to `max_sdu_c_to_p` (40 octets for the
   placeholder config) accumulates fragments when a frame is split across HCI
   packets (PB flag 0b10 = start, 0b01 = continuation). **Still open:** the
   current `mini_iso_handle_acl_iso()` treats the entire payload as one SDU —
   it does **not** implement PB-flag fragmentation.
3. Completed SDUs go to the codec vtable: `iso_codec_ops.feed_iso_frame()`
   per SDU, then `next_pcm_block()` drains decoded PCM (480 mono samples per
   10 ms frame) to the audio service via the existing codec backend vtable
   (eventually `aic3204_write()` through `codec_backend_*` in
   `src/audio_service.c`). Neither vtable call is made by the runtime today.
4. **Timing:** LC3 frames are 10 ms; the audio task tick is 2.67 ms
   (48 kHz / 128 frames). The handoff must be a ring buffer, not
   block-aligned — 10 ms is 3.75 ticks. The DSP budget constraint (< 64 KiB
   SRAM) covers a small SDU ring (e.g., 4 × 40 B) + PCM ring (e.g., 4 × 480
   samples × 2 B).
5. No malloc: all buffers static, sized at init from the negotiated config
   (the PAC placeholder is the worst case miniBLE must support).

### 5.3 Application events

`miniBLE.h`'s `mini_ble_evt_type_t` has BR/EDR events
(`MINI_BLE_EVT_BR_EDR_*`) but still **no ISO/CIS events**. Add (or route via a
separate ISO callback) `MINI_BLE_EVT_CIS_ESTABLISHED`,
`MINI_BLE_EVT_CIS_TERMINATED`, and a raw ISO-frame callback for the codec path,
so `app_runtime` can bind the stream to the audio service.

---

## 6. Testing plan

### 6.1 Host tests (no hardware) — extend `tests/test_miniBLE.c`

> **Status:** the ASCS Control Point write path (via ATT write to 0x2BC6 —
> full sink flow Config → Start → Disable → Stop → Release with per-step Sink
> ASE read-back, CP response indication and Sink ASE notification asserts),
> invalid-transition response codes, Update Metadata, the >20-octet Config ASE
> PDU, HCI ISO (0x05) radio routing, CIG add/remove/lookup, ISO SDU ring, CIS
> Request accept hook, codec vtable bind, and the SMP LESC DHKey hook are all
> covered by the current green suite. Still to add: the full state-machine
> table against every legal §3.3 transition (including the unimplemented
> Config ASE and Start and the server-initiated Receiver Start Ready), and
> fragmented-SDU reassembly through the radio path (PB-flag handling).

The mock radio (`tests/host/stubs/radio_mini_mock.c`) is already wired for HCI
command/event injection and ACL capture; the ISO HCI encoding tests already
cover 0x204B/0x204D/0x204E/0x204F/0x2050/0x2051/0x2052/0x2053. Add:

- **ASE Control Point opcode dispatch:** inject an ATT Write to the ASE Control
  Point (handle 0x0028) carrying `Config ASE` (0x01) + codec fields; assert the
  Sink ASE state read back through the Sink ASE attribute advances (Idle →
  Codec Configured → QoS Configured) and error cases leave it unchanged, and
  that the CP response indication (opcode + per-ASE response codes) and the
  Sink ASE notification (new state octet) are both transmitted. Covered for
  the full sink flow (`Config ASE` 0x01 codec + QoS, `Start` 0x06, `Disable
  ASE` 0x03, `Stop` 0x08, `Release ASE` 0x04, `Update Metadata` 0x05) and for
  invalid opcode/ASE-ID/state-change cases (assert the Table 3.7 error code +
  no state change + no notification), including the §3.6.1.3
  Number_of_ASEs = 0xFF collapse on the Op-Code-Not-Supported / Invalid-ASE-ID
  responses.
- **State machine table test:** drive every legal transition in Section 3.3 and
  assert the resulting `ASE_State` octet read back through the Sink ASE handle.
  The implemented transitions (Idle → Codec Configured → QoS Configured →
  Enabling → Streaming → Disabling → Releasing → Idle) are covered, and the
  unimplemented `Config ASE and Start` (0x02) and `Receiver Start Ready` (0x07)
  paths are covered as Op Code Not Supported with Number_of_ASEs = 0xFF.
- **CIG command encoding:** already present for set_cig_params/create_cis/
  remove_cig/accept/reject; add the acceptor-path event handling — inject
  `HCI_LE_CIS_REQUEST` (0x1A) and assert `hci_le_accept_cis_request` /
  `hci_le_reject_cis_request` bytes go out with the event's handle.
- **CIS Established/Terminated parsing:** inject `HCI_LE_CIS_ESTABLISHED`
  (0x1B) and `HCI_LE_CIS_TERMINATED` (0x1C) events; assert the CIG layer
  updates the CIS state and (for 0x1B) drives Enabling → Streaming.
- **ISO packet routing:** inject an HCI packet of type 0x05 through
  `hci_mini_radio_rx()`; assert the SDU lands in `mini_iso_get_next_sdu()` with
  the right CIS handle. Covered. Still open: asserting the SDU reaches the
  codec `feed_iso_frame` callback, and fragmented-SDU reassembly (PB flag)
  before delivery.

### 6.2 Hardware — extend `make ble-hil-test`

- **Control-plane (Bleak, no audio peer needed):** host-side script connects +
  pairs, discovers PACS/ASCS, reads Sink PAC, writes `Config ASE`, `Start`,
  `Stop`, `Release` through the ASE Control Point, and asserts the Sink ASE
  notifications arrive with the expected states. This validates the full ASCS
  surface against the real controller's GATT.
- **Data-plane (requires a real LE Audio source):** a phone/desktop with LE
  Audio (or a BLE audio dongle) acts as source; KIN pairs, the source discovers
  PACS/ASCS, configures a CIG/CIS, and the device decodes LC3 frames to PCM.
  Assert: CIS Established, ISO packet counts on the RX path, decoded PCM
  reaching the AIC3204 output (audible or metered). This is the true
  end-to-end gate and cannot run without a source peer.

---

## 7. Explicit non-goals

- **BIG broadcast receive.** Blocked at the controller: BIG sync commands are
  ISO/system-table (0x5ce50 slot dispatch / RAM system requests), not host-HCI
  opcodes. The `hci_le_big_create_sync` / `hci_le_big_terminate_sync` encoders
  are reference-only and must never be sent over the host HCI path.
- **BIG broadcast transmit.** `hci_le_create_bis` (0x2051) exists, but no
  broadcast source path is in scope for this spec.
- **BR/EDR as a firmware runtime.** miniBLE now carries host-tested classic
  host components (L2CAP-classic, SDP client, AVDTP, AVRCP target, SBC, A2DP
  sink) for exploration, but the M55 firmware host is LE-only (Cordio today;
  miniBLE is the migration target — see [BLE_MIGRATION.md](BLE_MIGRATION.md))
  and none of those components are linked into the image; classic audio
  (A2DP/HFP) as a device feature is not on the roadmap.
- **PAST / CTE.** 0x207B–0x207F are not implemented in miniBLE; not needed for
  unicast CIS.
- **LE Secure Connections for miniBLE.** `SMP_AUTH_SC` is a define plus a
  DHKey Complete hook in `smp_mini_handle_le_meta()`, but there is no
  P-256/DHKey exchange. Pairing stays legacy Just Works.
- **PAwR.** Supported by the installed controller (feature bits 43/44; host LE handlers `0x2082..0x2086`). See `docs/STATUS.md` and `docs/STREETPASS_ADAPTER.md`.

---

## Appendix A — ISO command wire layouts

As encoded by `hci_mini.c` and asserted by `tests/test_miniBLE.c`. All
multi-byte values little-endian. **Note:** the `hci_cis_params_t` struct
comment in `hci_mini.h` says "13 bytes on the wire", but the encoder writes
**11 bytes** per CIS (verified: 0x204B packet length = 2 + 15 + 11 = 28 in
`test_hci_le_set_cig_params`). The 13 is stale; 11 is correct.

### A.1 LE Set CIG Parameters (0x204B) — `hci_le_set_cig_params`

15-byte header, then `num_cis` × 11-byte CIS blocks (max 8):

| Offset | Field | Source struct field |
|---|---|---|
| 0 | CIG_ID (1) | `hci_cig_params_t.cig_id` |
| 1–3 | SDU_Interval_C_To_P (3, µs) | `sdu_interval_c_to_p` |
| 4–6 | SDU_Interval_P_To_C (3, µs) | `sdu_interval_p_to_c` |
| 7 | Worst_Case_SCA (1) | `worst_case_sca` |
| 8 | Packing (1) | `packing` (0 sequential / 1 interleaved) |
| 9 | Framing (1) | `framing` (0 unframed / 1 framed) |
| 10–11 | Max_Transport_Latency_C_To_P (2) | `max_transport_latency_c_to_p` |
| 12–13 | Max_Transport_Latency_P_To_C (2) | `max_transport_latency_p_to_c` |
| 14 | Num_CIS (1) | `num_cis` |

Per-CIS block (11 bytes), from `hci_cis_params_t`:

| Offset | Field | Source struct field |
|---|---|---|
| 0 | CIS_ID (1) | `cis_id` |
| 1–2 | Max_SDU_C_To_P (2) | `max_sdu_c_to_p` |
| 3–4 | Max_SDU_P_To_C (2) | `max_sdu_p_to_c` |
| 5 | Max_PDU_C_To_P (1) | `max_pdu_c_to_p` |
| 6 | Max_PDU_P_To_C (1) | `max_pdu_p_to_c` |
| 7 | PHY_C_To_P (1) | `phy_c_to_p` |
| 8 | PHY_P_To_C (1) | `phy_p_to_c` |
| 9 | Max_Burst_C_To_P (1) | `max_burst_c_to_p` |
| 10 | Max_Burst_P_To_C (1) | `max_burst_p_to_c` |

### A.2 LE Create CIS (0x204D) — `hci_le_create_cis`

`num_cis` (1) then `num_cis` × 4-byte pairs from `hci_cis_conn_t` (max 16):
CIS_Handle (2), ACL_Handle (2).

### A.3 LE Remove CIG (0x204E) — `hci_le_remove_cig`

CIG_ID (1).

### A.4 LE Accept CIS Request (0x204F) / LE Reject CIS Request (0x2050)

Accept: CIS_Handle (2). Reject: CIS_Handle (2), Reason (1).

### A.5 LE Setup ISO Data Path (0x2052) — `hci_le_setup_iso_data_path`

| Offset | Field |
|---|---|
| 0–1 | Connection_Handle (2) |
| 2 | Path_Direction (1) — 0 input / 1 output |
| 3 | Path_ID (1) — 0 = HCI |
| 4 | Coding_Format (1) — `HCI_CODING_FORMAT_LC3` 0x06 |
| 5–6 | Company_ID (2) — 0 for LC3 |
| 7–8 | Vendor_Codec_ID (2) — 0 for LC3 |
| 9–11 | Controller_Delay (3) |
| 12 | Codec_Configuration_Length (1) |
| 13+ | Codec_Configuration |

### A.6 LE Remove ISO Data Path (0x2053) — `hci_le_remove_iso_data_path`

Connection_Handle (2), Path_Direction (1).
