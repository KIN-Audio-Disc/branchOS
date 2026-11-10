# BLE Transport — HOST-SIDE (CM55) Wire Protocol to the CM4 BLE Controller

Status: 2026-08-13 — extracted from the SDK + firmware sources that the currently
working Cordio BLE build actually links (`cmake/Bluetooth.cmake` compiles
`ipc_rpmsg_static_vrings.c`, `am_devices_510L_radio.c`,
`hci_drv_510L_radio.c`, `hci_vs_510L_radio.c` — see
`cmake/Bluetooth.cmake:45,79-81`). Every claim cites file:line + symbol.
This is the companion to `docs/BLE_TRANSPORT_SPEC.md` (CM4-side Ghidra RE); it
resolves that document's OPEN "vring vs fixed buffer" fork from the host side.

> Short version of the verdict: **the host drives an OpenAMP RPMsg static-vring
> transport in the shared SRAM** whose base is the linker-placed symbol
> `g_pui32IpcShm` (`vendor/nsx-ambiq-sdk/modules/nsx-ble/src/ns_ble.c:34`),
> observed live at `0x20080100` (size `0x3020`)
> (`docs/BLE_BRINGUP_INVESTIGATION.md:927`,
> `docs/BLE_RADIO_RECOVERY.md:85`). The CM4's `0x3c5e70` packet struct is a
> **CM4-private** h4tl buffer in the CM4's own `0x3c000000`-based SRAM, *not*
> the host-facing wire buffer. There is no fixed-buffer path on the host.

---

## A. Host shared-memory address and static-vring layout

### A.1 The address is a linker-placed symbol, not a constant

- The KIN firmware declares the shared window as a global array in the
  CM55/application image:
  `AM_SHARED_RW uint32_t g_pui32IpcShm[AM_DEVICES_510L_RADIO_IPC_SHM_DEFAULT_SIZE / sizeof(uint32_t)] __attribute__((aligned(32)))`
  (`vendor/nsx-ambiq-sdk/modules/nsx-ble/src/ns_ble.c:34`).
- It is handed to the radio driver verbatim:
  `sIpcShm = { .ui32IpcShmAddr = (uint32_t)g_pui32IpcShm, .ui32IpcShmSize = sizeof(g_pui32IpcShm) }`
  (`ns_ble.c:35-39`) → `am_devices_510L_radio_ipc_shm_init(&sIpcShm)`
  (`ns_ble.c:800`), which stores it into the backend config:
  `g_sIpcBackend.shm_addr = psIpcShm->ui32IpcShmAddr; g_sIpcBackend.shm_size = psIpcShm->ui32IpcShmSize;`
  (`vendor/ambiq-sdk-5.2.0/devices/am_devices_510L_radio.c:1639-1640`).
- `AM_SHARED_RW` maps to GCC section `.shared`
  (`vendor/ambiq-sdk-5.2.0/mcu/apollo510L/hal/am_hal_global.h:138`). The KIN
  linker places `.shared` in `SHARED_SRAM` (`ORIGIN 0x20080000, LENGTH 0x1c0000`)
  — `build/kin/ap510l_ble_reserved.ld:12` — inside the `.shared` output section
  (`build/kin/ap510l_ble_reserved.ld:158-169`).
- So the address is **not** a fixed constant: it is wherever the linker put
  `g_pui32IpcShm`. Observed live on the working hardware:
  `g_sIpcBackend at 0x20000658 → shm_addr = 0x20080100, shm_size = 0x3020`
  (`docs/BLE_BRINGUP_INVESTIGATION.md:927`); confirmed again in
  `docs/BLE_RADIO_RECOVERY.md:85-86`
  (`shm_addr = 0x20080100, shm_size = 0x3020, buffer_size = 704`). The current
  `build/kin` map places it at `0x20184220` (`.shared 0x20184220 0x3020`,
  `g_pui32IpcShm` — `build/kin/ap510dl_template.map:10797-10804`). Both are in
  the same `SHARED_SRAM` window (`0x20080000..0x20240000`).

### A.2 Sizes (macros that produce 0x3020)

- `AM_DEVICES_510L_RADIO_IPC_SHM_DEFAULT_SIZE = IPC_SHM_SIZE(AM_DEVICES_510L_RADIO_IPC_BUF_NUM, RPMSG_BUFFER_SIZE)`
  with `AM_DEVICES_510L_RADIO_IPC_BUF_NUM = 8`
  (`vendor/ambiq-sdk-5.2.0/devices/am_devices_510L_radio.h:99-101`).
- `RPMSG_BUFFER_SIZE = 704`
  (`vendor/ambiq-sdk-5.2.0/third_party/open-amp/apps/ipc_service/include/ipc/rpmsg_config.h:21-28`,
  704 = 16-byte rpmsg header + 688 payload, 32-byte aligned).
- `CONFIG_IPC_SERVICE_STATIC_VRINGS_MEM_ALIGNMENT = 32` = `VDEV_STATUS_SIZE`
  (`rpmsg_config.h:17`,
  `vendor/ambiq-sdk-5.2.0/third_party/open-amp/apps/ipc_service/backends/ipc_rpmsg_static_vrings.h:149`),
  `VRING_COUNT = 2`, `MEM_ALIGNMENT = 32`
  (`vendor/ambiq-sdk-5.2.0/third_party/open-amp/apps/ipc_service/include/ipc/ipc_static_vrings.h:27,35`).
- `IPC_SHM_SIZE(8, 704)` evaluates to `0x3020`
  (`ipc_rpmsg_static_vrings.h:173-176`; helpers `vq_ring_size()`/`shm_size()`
  at `ipc_rpmsg_static_vrings.h:229-238`):
  `0x3020 = ROUND_UP(VDEV_STATUS_SIZE,32)` (0x20)
  `+ shm_size(8,704)`, where `shm_size = VRING_COUNT ×
  (vq_ring_size(8,704)=ROUND_UP(8×704,32)=0x1600 +
  ROUND_UP(vring_size(8,32)=0xE6,32)=0x100) = 2×0x1700 = 0x2E00`.
  In runtime layout (A.3) that is: status 0x20 + RX/TX buffer areas
  2×0x1600=0x2C00 + RX/TX vrings 2×0x100=0x200 = 0x3020.
- Descriptor count is derived, not hard-coded: `vr_shm_configure()`
  calls `optimal_num_desc(conf->shm_size, conf->buffer_size)`
  (`backends/ipc_rpmsg_static_vrings.c:239`; formula
  `ipc_rpmsg_static_vrings.h:240-252`); with 0x3020/704 this yields
  `num_desc = 8` (power-of-two floor of (0x3020−0x20)/1500 = 8.19 → 8).

### A.3 Layout (addresses shown for the live base 0x20080100)

`vr_shm_configure()` computes (`backends/ipc_rpmsg_static_vrings.c:235-274`):

| Region | Host address (live build) | Size | Source |
|---|---|---|---|
| **STATUS** reg (`vr->status_reg_addr = conf->shm_addr`) | `0x20080100` | 0x20 (32) | `:275` |
| **Buffer pool** (`vr->shm_addr = ROUND_UP(shm_addr+VDEV_STATUS_SIZE, 32)`; `vr->shm_size`) | `0x20080120` | 0x2E00 region (0x2C00 of it RX/TX buffers, 0x200 vrings at the tail) | `:269-270`; `rpmsg_virtio_init_shm_pool(..., vr->shm_addr, vr->shm_size)` inside `ipc_rpmsg_init()` called from `open()` `:536-541` |
| **RX VRING** (`vr->rx_addr = shm_addr + VRING_COUNT×vq_ring_size`) | `0x20082D20` | 0x100 (vring(8,32)=0xE6 rounded up to 32) | `:272` |
| **TX VRING** (`vr->tx_addr = ROUND_UP(rx_addr+vring_size, 32)`) | `0x20082E20` | 0x100 | `:273` |
| Total window | `0x20080100..0x20083120` | 0x3020 | matches scan range `docs/BLE_BRINGUP_INVESTIGATION.md:932` |

Buffer pool contents: the single pool (`shpool.base = vr->shm_addr`,
`rpmsg_virtio_shm_pool_get_buffer` carves `buffer = base + size - avail`
— `vendor/ambiq-sdk-5.2.0/third_party/open-amp/lib/rpmsg/rpmsg_virtio.c:78-89`)
holds 16 × 704-byte buffers (two halves of 8×704 = 0x1600 each — "RX BUFS"
then "TX BUFS", per the layout comment in `vr_shm_configure`,
`backends/ipc_rpmsg_static_vrings.c:245-268`). The host pre-queues 8 of them
as RX buffers into its receive vring
(`rpmsg_virtio.c:913-935`, `vqbuf.len = r2h_buf_size`,
`virtqueue_add_buffer(...rvq...)`) and draws the rest on demand for TX
(`rpmsg_virtio.c:203-211`).

Vring ↔ virtqueue mapping (host = `ROLE_HOST = VIRTIO_DEV_DRIVER`):
`vq_setup()` binds `rvrings[0].vaddr = tx_addr`, `rvrings[1].vaddr = rx_addr`
(`vendor/ambiq-sdk-5.2.0/third_party/open-amp/apps/ipc_service/lib/ipc_static_vrings.c:87-113`,
`RPMSG_VQ_0 = 0 /* TX */` `:12`, `RPMSG_VQ_1 = 1 /* RX */` `:13`); for the driver role
`rvq = vrings_info[0].vq`, `svq = vrings_info[1].vq`
(`rpmsg_virtio.c:884-886`). Therefore, from the **host's** viewpoint:

- **host receive** (`rvq`, `virtqueue_notification` target — `ipc_receive()`
  uses `VIRTQUEUE_ID_HOST = 0`, `backends/ipc_rpmsg_static_vrings.c:288-294`)
  = vring at **`0x20082E20`** (the "TX VRING" in the layout diagram, i.e. the
  remote's TX ring);
- **host send** (`svq`) = vring at **`0x20082D20`** (the remote's RX ring).

### A.4 Is `0x3c5e70` the CM4 alias of the host vring? — NO

- `0x3c5e70` sits in the CM4's private RAM region (`0x3c000000`-based: console
  hook `0x3c0000`, mailbox cb table `0x3c5cbc`, protocol handler table
  `0x3c5d3c`, wake byte `0x3c6bf6` — `docs/BLE_BRINGUP_INVESTIGATION.md:537-540`).
  The CM4-side RE describes `0x3c5e70` as the h4tl fixed packet struct fed by
  the CM4's own TX functions (`h4tl_tx_pkt_setup` memcpy's the payload to
  `0x3c5e7c` — `docs/BLE_TRANSPORT_SPEC.md` §2), i.e. a **CM4-internal h4tl
  queue**, not shared memory.
- The host never writes `0x3c5e70`: the only host-side shared-memory pointer in
  the linked transport is `g_sIpcBackend.shm_addr`
  (`am_devices_510L_radio.c:1639`), and live bring-up observed the CM4
  replying **into the shared RX buffer** that the host scans at
  `0x20080100..0x20083120` (`docs/BLE_BRINGUP_INVESTIGATION.md:932`).
- Host-side aliasing fact: the CM55 and the CM4 share one IPC register block,
  `CM55IPC_BASE = 0x40034000`
  (`vendor/ambiq-sdk-5.2.0/CMSIS/AmbiqMicro/Include/apollo510L.h:27477`), which
  is exactly the CM4-side D2M/M2D block the CM4 spec found at `0x40034000`
  (`docs/BLE_TRANSPORT_SPEC.md` §3.3). The CM4-side `0x3c5e70` has no
  `0x2008xxxx` counterpart; nothing in the host image references it.

---

## B. RPMsg framing the host uses

### B.1 The 16-byte header

`struct rpmsg_hdr { uint32_t src; uint32_t dst; uint32_t reserved; uint16_t len; uint16_t flags; }`
(`vendor/ambiq-sdk-5.2.0/third_party/open-amp/lib/rpmsg/rpmsg_internal.h:46-59`).
The host fills it in `rpmsg_virtio_send_offchannel_nocopy()`
(`vendor/ambiq-sdk-5.2.0/third_party/open-amp/lib/rpmsg/rpmsg_virtio.c:436-448`):

| field | value | source |
|---|---|---|
| `src` | `ept->addr` — host endpoint address, `RPMSG_RESERVED_ADDRESSES(1024) + bitmap-index` (`rpmsg_get_address`, `lib/rpmsg/rpmsg.c:28-40`, `RPMSG_RESERVED_ADDRESSES=1024` `lib/include/openamp/rpmsg.h:34`) | `rpmsg_send_nocopy` → `rpmsg_send_offchannel_nocopy(ept, ept->addr, ept->dest_addr, ...)` (`lib/include/openamp/rpmsg.h:541-551`) |
| `dst` | `ept->dest_addr` — the CM4 endpoint address learned from the name-service announcement (`rpmsg_virtio_rx_callback` sets `ept->dest_addr = rp_hdr->src` on first message, `rpmsg_virtio.c:598-603`; host endpoint advertised with the NS `dest`, `advertise_ept` → `rpmsg_create_ept(..., RPMSG_ADDR_ANY, dest, ...)`, `backends/ipc_rpmsg_static_vrings.c:118-135`) | ditto |
| `reserved` | 0 (also carries buffer-index while a TX payload buffer is held, but is zeroed at send) | `rpmsg_virtio.c:447` |
| `len` | HCI packet byte count (H4 type byte + payload) | `rpmsg_virtio.c:446`; payload len = `ui32NumBytes` passed by `am_devices_510L_radio_write` |
| `flags` | 0 | `rpmsg_virtio.c:448` |

The NS-announcement endpoint is `RPMSG_NS_EPT_ADDR = 0x35`
(`lib/include/openamp/rpmsg.h:33`); those NS frames use the same header
(`struct rpmsg_ns_msg`, `rpmsg_internal.h:72-82`).

### B.2 Endpoint names

- Host endpoint name: **`"am_ipc"`** — `g_sIpcEptCfg = { .name = "am_ipc", .cb = { .bound = ipc_ept_bound, .received = ipc_ept_recv } }`
  (`am_devices_510L_radio.c:259-265`). It is registered with
  `ipc_service_register_endpoint(ipcCb.instance, &ipcCb.ept, ipcCb.eptCfg)`
  (`am_devices_510L_radio.c:839-843`). (Both `NUM_ENDPOINTS = 2` slots —
  `CONFIG_IPC_SERVICE_BACKEND_RPMSG_NUM_ENDPOINTS_PER_INSTANCE`,
  `rpmsg_config.h:16-17`.)
- There is **no** `"hci"` / `"rpmsg-hci"` endpoint. All HCI traffic (and all
  Ambiq system traffic) rides the single `"am_ipc"` endpoint; the H4 first byte
  discriminates (see C).

### B.3 Buffer/payload sizes

`IPC_BUFFER_MAX_SIZE = RPMSG_BUFFER_SIZE - RPMSG_HDR_SIZE = 704 - 16 = 688`
(`am_devices_510L_radio.c:75-76`); `am_devices_510L_radio_write` rejects
`ui32NumBytes > 688` (`am_devices_510L_radio.c:1321-1324`). The Cordio HCI
driver caps its own TX buffer at 512 (`HCI_DRV_MAX_TX_PACKET`,
`hci_drv_510L_radio.c:136`).

---

## C. Exact HCI byte layout the host writes/reads

### C.1 Host → CM4 (commands/ACL)

`hciDrvWrite(uint8_t type, uint16_t len, uint8_t *pData)` builds a standard H4
packet in `g_ui8HciTxBuf`:
`g_ui8HciTxBuf[0] = type; memcpy(&g_ui8HciTxBuf[1], pData, len);`
then `am_devices_510L_radio_write(g_ui8HciTxBuf, len + 1)`
(`hci_drv_510L_radio.c:264-271`). The `type` byte is Cordio's H4 type
(`HCI_CMD_TYPE 0x01` for commands, `HCI_ACL_TYPE 0x02`, `HCI_SYNC_TYPE 0x03`,
`HCI_ISO_TYPE 0x05`), so on the wire:

```
[16-byte rpmsg_hdr] [0x01 | opcode_lo | opcode_hi | plen | params...]   (HCI Command)
[16-byte rpmsg_hdr] [0x02 | hdl_lo | hdl_hi | flags | dlen_lo | dlen_hi | data...] (ACL)
```

`am_devices_510L_radio_write` copies that buffer into the RPMsg TX payload
(`am_devices_510L_radio.c:1315-1350`): `ipc_service_get_tx_buffer` →
`memcpy(tx_data, pui8Data, ui32NumBytes)` → `ipc_service_send_nocopy`
(backed by `rpmsg_send_nocopy`, `backends/ipc_rpmsg_static_vrings.c:470-484`).

The CM4 dispatches on that first byte: the Ambiq IPC packet-type enum in the
first payload byte is the H4 type itself — `0x01 BT_HCI_CMD`, `0x02 BT_HCI_ACL`,
`0x03 BT_HCI_SCO`, `0x04 BT_HCI_EVT`, `0x05 BT_HCI_ISO`, plus Ambiq system
packets at `0xE0+` (`vendor/ambiq-sdk-5.2.0/devices/am_devices_510L_radio.h:181-198`).

### C.2 CM4 → host (events) — H4 0x04 prefix is present on the wire

- The host RX path (`ipc_ept_recv`, `am_devices_510L_radio.c:449-503`)
  queues the shared-memory buffer; `ipc_rx_task` reads `packet_type = *buf->data`
  and dispatches `<= 0x10` (radio module) to the registered radio callback
  (`am_devices_510L_radio.c:506-597`).
- That callback is `hciDrvRxCallback(data, size)` (`hci_drv_510L_radio.c:147`),
  which feeds the **whole buffer including the H4 type byte** to Cordio:
  `hciTrSerialRxIncoming(psReadBuffer->pui8Data, psReadBuffer->ui16Length)`
  (`hci_drv_510L_radio.c:338`). So the host reads back:
  `[16-byte rpmsg_hdr] [0x04 | code | plen | params...]` (HCI Event) and
  `[0x05 ...]` (ISO) — the H4 type is part of the RPMsg payload, and
  `hciTrSerialRxIncoming` parses it (`hci_drv_510L_radio.c` includes
  `hci_tr_apollo.h`; `hciTrSerialRxIncoming` is the Cordio H4 parser).
- Note: HCI commands are also answered **asynchronously** (no per-command
  sync): `am_devices_510L_radio_write_sync` is only for Ambiq SYS packets
  (`am_devices_510L_radio.c:1353-1388`), and the header comment explicitly says
  BT HCI command synchronization is the host stack's job
  (`am_devices_510L_radio.h:470-486`).

---

## D. Mailbox signal sequence (exact words)

Signal-word enum (`vendor/ambiq-sdk-5.2.0/mcu/apollo510L/hal/am_hal_ipc_mbox.h:90-120`):

| word | enum | host meaning |
|---|---|---|
| `0xA868` | `AM_HAL_IPC_MBOX_SIGNAL_MSG_M2D` | host→CM4 "packet queued in vring — kick" |
| `0xA869` | `AM_HAL_IPC_MBOX_SIGNAL_MSG_D2M` | CM4→host "packet queued in vring — kick" |
| `0xA870` | `AM_HAL_IPC_MBOX_SIGNAL_MSG_IPC_SHM_CONFIG_REQ` | host→CM4 SHM-config request |
| `0xA871` | `AM_HAL_IPC_MBOX_SIGNAL_MSG_IPC_SHM_CONFIG_RSP` | CM4→host SHM-config response |

### D.1 Host writes `0xA868` after every send

`g_sIpcBackend = { .role = ROLE_HOST, .mbox_data_send = AM_HAL_IPC_MBOX_SIGNAL_MSG_M2D (0xA868), .mbox_data_rcv = AM_HAL_IPC_MBOX_SIGNAL_MSG_D2M (0xA869), .mbox_send = &ipc_mbox_send, .mbox_init = &ipc_mbox_init, .buffer_size = RPMSG_BUFFER_SIZE }`
(`am_devices_510L_radio.c:241-250`).

Send path: `rpmsg_virtio_enqueue_buffer` → `virtqueue_kick(svq)` →
`virtio_notify_cb` (`backends/ipc_rpmsg_static_vrings.c:279-285`) →
`conf->mbox_send(conf->mbox_data_send)` → `ipc_mbox_send(0xA868)` →
`am_hal_ipc_mbox_data_write(&data_buf, 1)` (`am_devices_510L_radio.c:628-632`)
→ `CM55IPC->M2DDATA = data` (`vendor/ambiq-sdk-5.2.0/mcu/apollo510L/hal/am_hal_ipc_mbox.c:385-396`,
register `0x40034000+0x00`). **Exactly one word, `0xA868`.**

### D.2 Host reads `0xA869` to learn an event arrived

- `ipc_mbox_init()` registers the D2M handler:
  `am_hal_ipc_mbox_handler_register(AM_HAL_IPC_MBOX_SIGNAL_MSG_D2M /*0xA869*/, ipc_mbox_handler, NULL)`
  (`am_devices_510L_radio.c:640-642`), invoked from `open()` via
  `conf->mbox_init()` (`backends/ipc_rpmsg_static_vrings.c:525`).
- ISR path: `IPC_PEND_MSG_IRQn = 17` (`apollo510L.h:100`) →
  `hal_ipc_pend_msg_isr` → `am_hal_ipc_mbox_msg_handler()`
  (`vendor/ambiq-sdk-5.2.0/mcu/apollo510L/hal/am_hal_global.c:215-219`)
  → pops 1 word from `CM55IPC->D2MDATA` (`0x40034000+0x04`)
  (`am_hal_ipc_mbox.c:529-535`, `:303-330`) → `am_hal_ipc_mbox_service(word)`
  dispatches by signal word to `ipc_mbox_handler` (`am_hal_ipc_mbox.c:632-658`).
- `ipc_mbox_handler` sets the `IPC_MBOX_ISR_KICK` event
  (`am_devices_510L_radio.c:599-624`) → `ipc_rx_task` calls
  `ipc_receive(ipcCb.instance)` (`am_devices_510L_radio.c:506-518`) →
  `virtqueue_notification(vq[VIRTQUEUE_ID_HOST])`
  (`backends/ipc_rpmsg_static_vrings.c:288-294`) → `rpmsg_virtio_rx_callback`
  → endpoint `received` callback → `ipc_ept_recv`
  (`am_devices_510L_radio.c:449-503`) → HCI callback.

So: **host signals commands with 0xA868; the CM4 signals events with 0xA869**
(which the host reads as a D2M FIFO word at `0x40034004`).

### D.3 SHM-config mailbox words

`ipc_shm_config_req()` writes a 4- or 5-word frame whose **word0 = 0xA870**:
`{ AM_HAL_IPC_MBOX_SIGNAL_MSG_IPC_SHM_CONFIG_REQ, cfgLen, g_sIpcBackend.shm_addr, g_sIpcBackend.shm_size [, g_sIpcBackend.buffer_size] }`
via `am_hal_ipc_mbox_data_write(&ipcShmCfg[0], ui32CfgLength)`
(`am_devices_510L_radio.c:733-770`), and registers
`0xA871 → ipc_shm_config_rsp_handler` (sets `g_bIpcShmCfgCmp = true`)
(`am_devices_510L_radio.c:756-759, 650-654`).

---

## E. End-to-end init sequence on the host

Called from `ns_ble_generic_init()` (`ns_ble.c:792-...`):

1. `am_devices_510L_radio_ipc_shm_init(&sIpcShm)` (`ns_ble.c:800`) — sets
   `g_sIpcBackend.shm_addr/shm_size` (`am_devices_510L_radio.c:1632-1643`).
2. MPU setup for the shared window: `sMPUCfg` (region 6, RW_NONPRIV, XN,
   base/limit = the `g_pui32IpcShm` range) + write-back attributes
   (`ns_ble.c:40-58`), applied via `am_hal_mpu_attr_configure`,
   `am_hal_mpu_region_clear`, `am_hal_mpu_region_configure`, dcache
   invalidate, `am_hal_mpu_enable` (`ns_ble.c:802-823`).
3. `HciDrvRadioBoot(1)` (`hci_drv_510L_radio.c:194-208`) →
   `am_devices_510L_radio_init()` (`am_devices_510L_radio.c:1114`):
   - `NVIC_SetPriority(IPC_PEND_MSG_IRQn / IPC_ERR_IRQn)` (`:1120-1123`);
   - `am_hal_pwrctrl_rss_bootup()` (`:1127-1141`) → powers the RSS and calls
     `am_hal_pwrctrl_rss_mbox_init_wait()` → `am_hal_ipc_mbox_init()` +
     enables the IPC IRQs
     (`vendor/ambiq-sdk-5.2.0/mcu/apollo510L/hal/am_hal_pwrctrl.c:644-678`);
   - creates `g_sTxSem`/`g_sTxSyncSem`, registers the SYS RX callback
     (`:1143-1166`);
   - `ipc_init()` (`am_devices_510L_radio.c:818-...`):
     a. `ipc_rx_task` created (`:833-835`);
     b. **`ipc_shm_config_req()` — unconditional** (`:837-843`): sends
        `0xA870` + shm addr/size (+704 if the CM4 image reports
        BLE-only>v1.2.0 or BTDM via `ipc_shm_buf_size_configurable_check`,
        `:660-731`), then **busy-waits 500 ms (50000×10 µs) for the 0xA871
        response**; on timeout returns `AM_DEVICES_510L_RADIO_STATUS_TIMEOUT`
        and `ipc_init()` fails (`:770-782, 843-849`);
     c. `ipc_service_open_instance()` (`:845-852`) → `open()`:
        `vr_shm_configure()` + `ipc_static_vrings_init()` + `mbox_init()`
        (registers the 0xA869 handler) + `ipc_rpmsg_init()` (host config,
        h2r=r2h=704)
        (`backends/ipc_rpmsg_static_vrings.c:500-546`,
        `lib/ipc_rpmsg.c:69-86`);
     d. `ipc_service_register_endpoint(..., "am_ipc")` (`:853-858`),
        then `xSemaphoreTake(ipcCb.boundSem, portMAX_DELAY)` waits for the
        NS bind (`:860-862`; bound → `bound_cb` → `rpmsg_send(ept, "", 0)`
        handshake, `backends/ipc_rpmsg_static_vrings.c:189-197`).
   - RF trim + `am_devices_510L_radio_set_rss_opmode(NP|NP_XO)` (SYS request
     over the same vring via `am_devices_510L_radio_write_sync`)
     (`am_devices_510L_radio.c:1168-1210`).

### E.1 Is the 0xA870 handshake required? Yes — it is a hard gate

The handshake is **not** tolerated/ignored on the host: `ipc_shm_config_req()`
returns TIMEOUT if the 0xA871 response never arrives, and that error propagates
out of `ipc_init()` → `am_devices_510L_radio_init()` →
`HciDrvRadioBoot()` → `ns_ble_generic_init()` returns failure (`radioBootStatus
!= AM_HAL_STATUS_SUCCESS` → `NS_STATUS_FAILURE`, `ns_ble.c:826-833`). There is
no "static-vring path without handshake" in this code: the handshake *precedes*
vring init, and both are required.

This collides head-on with `docs/BLE_TRANSPORT_SPEC.md` §0/§1.2, which reports
that the Ghidra image `cm4_btdm_v1p4p0_raw.bin` contains **no** 0xA870/0xA871
(byte search). Two facts reconcile the contradiction for this repo:

- The live hardware transport **works** with this exact host code: HCI flows
  both ways (`docs/BLE_RADIO_RECOVERY.md:85-88` — command-completes 134→274
  with the vring config intact), and the bring-up doc's own CM4 symbol table
  records a Zephyr-style IPC path on the controller that *does* handle the
  mailbox events: `ipc_platform_drain_events @ 0x4d69c` = "0xa86a/6c/6e/70
  handlers" and `rpmsg_mbox_rx_callback @ 0x50962` / `rpmsg_vring_work_handler
  @ 0x5096e` (`docs/BLE_BRINGUP_INVESTIGATION.md:528-529,533-540`). A CM4 that
  answers 0xA870 (→0xA871) and then runs vring work is exactly what the host
  protocol below requires.
- Therefore the Ghidra `cm4_btdm_v1p4p0_raw.bin` analyzed by the CM4-side spec
  is **not** the controller the current Cordio host build talks to (or its
  signal table/RE reading misses the 0xA870 handler). **This is the fork
  resolution: the host code path is unambiguous — RPMsg static vrings + 0xA870
  handshake — and it demonstrably runs against the on-board controller.**

OPEN (needs a J-Link probe to settle definitively): which exact controller
image revision is flashed on the hardware, and whether its 0xA870/0xA871
handlers match the SDK's protocol (5-word config with buffer_size). The host
side will not proceed without the 0xA871 response either way.

---

## F. Step-by-step: send command X, receive event Y

All addresses for the live-observed base `0x20080100` (substitute the current
link-time address of `g_pui32IpcShm` otherwise).

### F.1 Host sends HCI command X (e.g. `HCI_LE_Set_Adv_Enable`)

1. Cordio calls `hciDrvWrite(type=0x01, len, params)`; buffer built:
   `g_ui8HciTxBuf = { 0x01, opcode[1:0], plen, params... }`
   (`hci_drv_510L_radio.c:264-271`).
2. `am_devices_510L_radio_write(buf, len+1)` (`am_devices_510L_radio.c:1315`):
   - `ipc_service_get_tx_buffer()` → `rpmsg_get_tx_payload_buffer`
     (`backends/ipc_rpmsg_static_vrings.c:619-645`): allocates a 704-byte
     buffer from the shared pool (first TX use: `0x20080120 + k*0x2C0`, k≥8,
     since buffers 0..7 are pre-queued for RX); header reserved field = idx.
   - `memcpy(payload, buf, len+1)` — HCI bytes land at `buffer + 0x10`.
   - `ipc_service_send_nocopy()` → `rpmsg_send_nocopy` →
     `rpmsg_virtio_send_offchannel_nocopy`:
     header written at `buffer+0`: `src=0x400+bit` (host ept),
     `dst=<CM4 am_ipc addr>`, `len=len+1`, `reserved=0`, `flags=0`
     (`rpmsg_virtio.c:422-446`); then
     `rpmsg_virtio_enqueue_buffer` → `virtqueue_add_buffer(svq,...)`
     (avail ring of the vring at **`0x20082D20`**) → `virtqueue_kick(svq)`.
3. Kick → `virtio_notify_cb` → `ipc_mbox_send(0xA868)` →
   `CM55IPC->M2DDATA (0x40034000) = 0xA868`
   (`am_devices_510L_radio.c:628-632`; `am_hal_ipc_mbox.c:385-396`).
   The CM4 pops 0xA868 from its D2M FIFO and drains the vring at `0x20082D20`.

### F.2 Host receives HCI event Y (e.g. `LE Adv Set Terminated`/command-complete)

1. CM4 writes the event into one of the pre-queued RX buffers
   (pool buffer `0x20080120 + n*0x2C0`): `[rpmsg_hdr][0x04 | code | plen | params]`
   and returns it via the used ring of the vring at **`0x20082E20`**; then
   pushes `0xA869` into `CM55IPC->D2MDATA` (`0x40034004`).
2. `IPC_PEND_MSG_IRQn` fires → `hal_ipc_pend_msg_isr` →
   `am_hal_ipc_mbox_msg_handler` pops `0xA869` → `ipc_mbox_service(0xA869)` →
   `ipc_mbox_handler` (`am_devices_510L_radio.c:599-624`) sets the kick event.
3. `ipc_rx_task` calls `ipc_receive()` → `virtqueue_notification(vq[0])` on the
   vring at `0x20082E20` → `rpmsg_virtio_rx_callback` → `ept_cb`
   (`backends/ipc_rpmsg_static_vrings.c:199-232`) → `ipc_ept_recv`
   (`am_devices_510L_radio.c:449-503`): buffer held + queued in `g_sIpcRxQueue`,
   `IPC_DATA_RX_PROC` set.
4. `ipc_rx_task` dispatches on `*data == 0x04` (≤ `..._RADIO_END`) to
   `hciDrvRxCallback` (`am_devices_510L_radio.c:531-543`), which queues
   `{data, size}` and sets `BLE_TRANSFER_NEEDED_EVENT`
   (`hci_drv_510L_radio.c:147-190`).
5. `HciDrvHandler` runs `hciTrSerialRxIncoming(data, size)` (H4 parse, 0x04
   prefix) (`hci_drv_510L_radio.c:338`), then
   `am_devices_510L_radio_release_ipc_rx_buf(data)` returns the buffer to the
   vring (held-counter decrement + `virtqueue_kick(rvq)` back to the CM4)
   (`hci_drv_510L_radio.c:339-345`; `rpmsg_virtio.c:325-349`).

### F.3 Flow-control rule the host enforces

The RX buffer is single-hold: `hciDrvRxCallback` returns FALSE (do not
release) until the WSF handler consumed it (`hci_drv_510L_radio.c:189-190,
339-345`); the CM4-side spec's "8-slot TX queue, drop-on-full" behavior
(`docs/BLE_TRANSPORT_SPEC.md` §5) means the host must drain promptly — the
vring pool gives the host 8 RX + up to 8 TX buffers, so a paced drain is still
mandatory.

---

## Verdict (the fork, resolved)

- **The host drives an OpenAMP RPMsg static-vring transport** (two virtqueues,
  8 descriptors each, 704-byte buffers) located in the shared SRAM window at
  the linker-placed `g_pui32IpcShm` — live `0x20080100`/`0x3020`
  (`docs/BLE_BRINGUP_INVESTIGATION.md:927`; current `build/kin` map
  `0x20184220`). Wire layout: status reg at base+0, buffer pool at +0x20,
  host-send vring at +0x2D20, host-recv vring at +0x2E20 (A.3).
- **It does not drive any fixed `0x3c5e70` buffer**: that address is CM4-private
  SRAM (A.4); no host symbol references it; the host's only data-plane pointer
  is `g_sIpcBackend.shm_addr` (`am_devices_510L_radio.c:1639`).
- **The 0xA870/0xA871 SHM-config handshake runs unconditionally on this
  firmware and is a hard gate**: without the response, init aborts (E.1). The
  on-board controller therefore implements the handshake and the vring path —
  the `cm4_btdm_v1p4p0_raw.bin` analyzed in `docs/BLE_TRANSPORT_SPEC.md` is a
  different/incomplete controller image, and that spec's fixed-buffer
  conclusion does not describe the transport the current Cordio build uses.
- **What `radio_mini.c` must implement** (host role): (1) a shared window
  declared with `AM_SHARED_RW`/`__attribute__((section(".shared")))`, sized
  `IPC_SHM_SIZE(8, 704)`, address passed via
  `am_devices_510L_radio_ipc_shm_init`-equivalent; (2) the static-vring
  geometry of `vr_shm_configure()` with `num_desc=8`, `MEM_ALIGNMENT=32`,
  `buffer_size=704`; (3) the 0xA870 4/5-word mailbox handshake and 0xA871 wait;
  (4) kick-with-0xA868 / receive-on-0xA869 mailbox protocol at
  `CM55IPC` `0x40034000`/`0x40034004`; (5) RPMsg payloads whose first byte is
  the H4 type (0x01 cmd / 0x02 ACL / 0x04 evt / 0x05 ISO, 0xE0+ SYS) — exactly
  what `am_devices_510L_radio.c` + `hci_drv_510L_radio.c` do. A fixed
  `0x3c5e70`-style single-slot buffer is **not** the host wire protocol.

OPEN items (would be settled by a J-Link probe, out of scope of host source):
(a) exact flashed controller image + its 0xA870 handler conformance;
(b) the CM4 endpoint's numeric src address seen in NS announcements (host
learns it dynamically); (c) the `+0x40c flag==3` semantics in the CM4-side
h4tl struct, which is irrelevant to the host vring path.
