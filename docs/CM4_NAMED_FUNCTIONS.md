# CM4 named-function map (v1.4.0)

This is a reverse-engineering map of `cm4_btdm_v1p4p0_raw.bin` (SHA
`75fa468a4540aaa68ead5069a30a7a86f3835df3d9a63014caeb059c23bf6c9c`). Names
and comments were assigned in Ghidra from decompiled behaviour, not guessed
from strings. It replaces raw `FUN_****` reading with a call-graph map. The
stale `KIN-v2` project was replaced with a writable one at
`ghidra/ap510l_cm4.gpr`; the raw image was re-extracted from the EVB with the
same SHA, re-imported, named, commented and saved (1,678 functions). The v1.3
comparison image is in the same project. Three parallel passes covered the
mailbox core, system-request path and H4TL/events on disjoint function sets.

## IPC mailbox core

| Address | Name | What it does |
| --- | --- | --- |
| `0x4d544` | `ipc_mailbox_dispatch` | Pops one 32-bit mailbox word and dispatches through the mailbox object's config at `param_1+0x10` (handlers `+4+i*4`, contexts `+0x14+i*4`, fallback `+0xc/+0x1c`). |
| `0x4d4f4` | `ipc_signal_handler_register` | Registers signal index 0..3 through descriptor cell `0x4d540` and the table ring. |
| `0x1da0` | `ipc_fifo_pop_word` | Pops a word from the FIFO descriptor cell `0x1de8`; control word `+8`: bit16 empty, bits20–25 count. |
| `0x1dec` | `ipc_table_push_words` | Pushes into the 32-word table ring at `0x1e38` (`+4` slot, `+8` bit1 full, bits4–9 used). |
| `0x1e60` | `ipc_mark_pending` | Sets pending bit 0 or 1 at `DAT_1e8c+0x14`. |
| `0x515ec` / `0x515f4` | `irq_disable_save` / `irq_restore` | PRIMASK save/restore around FIFO/table operations. |
| `0x5cf70` | `ipc_signal_word_table` | Four u32: `0xA868`, `0xA869`, `0xFFFFFFFF`, `0xFFFFFFFF`. Only two live signals, no `0xA870`. |
| `0x4d5b8` | `ipc_signal_table` | **Pointer cell** to `0x5cf70`, not the table itself. |
| `0x1eefc` | `ipc_module_handler_table` | Pointer cell to the six-handler function table at `0x5a99c`. |

## Message pump and queue

| Address | Name | What it does |
| --- | --- | --- |
| `0x1e624` | `ipc_message_pump` | Internal dispatcher for message IDs `0x1100`–`0x1108`; updates connection flags, forwards messages, frees buffers. |
| `0x56220` / `0x561fe` | `ipc_msg_alloc` / `ipc_msg_alloc_raw` | Allocates a 12-byte header: `+2` type, `+4` module, `+6` opcode, `+0xa` size, `+0xc` payload. |
| `0x446b8` | `ipc_msg_queue_enqueue` | Enqueues `payload-0xc` at `DAT_446dc` under IRQ disable. |
| `0x44610` | `ipc_msg_pool_free` | Returns buffers to pool `DAT_446b4` (tag `0xF0` → `0xA5`). |
| `0x55f04` | `ipc_list_append` | Tail append. |
| `0x59472` | `cm4_memcmp` | Byte comparison for message pattern matching. |
| `0x1eec4` | `ipc_module_handler_dispatch` | Indirect dispatch through six handlers at `0x5a99c`. |
| `0x1ef3c` | `ipc_xfer_start` | Fills the internal transfer descriptor at `0x1ef60` and invokes its callback — not an endpoint bind. |

## System-request path

| Address | Name | What it does |
| --- | --- | --- |
| `0x57f6a` | `radio_system_request_handler` | SYS request entry. `param_1[0]` opcode: `0x00` SET_RSS_OPMODE, `0x01` READ_REG, `0x02` WRITE_REG, `0x03` READ_MEM, `0x04` WRITE_MEM, `0x05` SET_RFTRIM. State `+0x1a & 3`: `1` → register/memory path + `0x1103` reply + module close; `2` → opmode setter `0x3dd60`. Errors `0x42`/`0xc`. |
| `0x57bf4` | `radio_system_module_lookup` | Finds a module by SYS opcode/id byte `+0x16`. |
| `0x4abb0` | `ipc_module_lookup` | Indexes 0..2 in the module table; type byte `2` is wildcard. |
| `0x4abd4` | `ipc_module_table_ptr_tcm` | **Pointer word** `0x003c5cfc`, not the table itself; the three-entry descriptor table lives in RS-TCM. |
| `0x4ace8` / `0x4acec` | `ipc_module_buffers_ptr_tcm` / `ipc_module_state_ptr_tcm` | Per-module buffer pointers at `0x3c5d18` and module state at `0x3c5cfc`. |
| `0x57c20` | `radio_system_rsp_send` | Builds and pumps a `0x1103` response. |
| `0x4ac4c` | `radio_system_module_close` | Closes a module and frees its message resources. |
| `0x4dda0` | `radio_set_rss_opmode` | RSS opmode setter; writes mode `0x15` via `0x45794` to CM4-owned `0x400dc360`. |
| `0x58336` | `unknown_signal_noop` | Fallback for unrecognised signals — bare `return`. |

The sole reference to `radio_system_request_handler` is dispatch-table entry
`(0x57f6b, 0x206a)` at `0x5cf04`; there is no direct caller or host-facing
register. It is reached only when the CM4's own message pump dispatches
internal id `0x206a`. The `0x206c` passed to `ipc_msg_alloc` is an immediate,
not an address (confirmed by `movw r2,#0x206c` at `0x57fbe`).

## H4TL fixed slot and connection events

Flash constants: `0x4e0c4 = 0x3c5e7c` (payload),
`0x4e0c8 = 0x4e164 = 0x4e210 = 0x3c5e70` (slot), `0x4e168 = 0x3c5e68` (TX
queue head), `0x4e174 = 0x4e214 = 0x3c6280` (callback contexts: `+8` callback,
`+0xc` arg).

Slot at `0x3c5e70`:

| Offset | Field |
| --- | --- |
| `+0x00` | source/HCI buffer pointer |
| `+0x04` | u8 HCI type |
| `+0x06` | u16 total length |
| `+0x08` | u16 remaining |
| `+0x0a` | u16 copied offset |
| `+0x0c..+0x40b` | payload[0x400] (base `0x3c5e7c`) |
| `+0x40c` | ready flag `0x3c627c`: `0` idle, `3` TX-ready |

- `h4tl_write @0x4e0cc` allocates/copies/commits via `0x4d9a0` → `0x50dfa` and
  tail-calls its `r2` callback; staging is `0x4e09c` driven by `0x4e0f8`.
- `h4tl_rx_complete @0x4e198` starts a packet when remaining is zero, else
  copies to `0x3c5e7c+offset`, decrements remaining, advances offset, clears
  the slot/flag at completion, then calls `0x4e0f8`/`0x4e178` and the
  `0x3c6280` callback. Completion uses BASEPRI `0x20` (`0x4f358`), not mailbox
  signals.
- This surface never touches `0xA868`/`0xA869`; those xrefs belong to the
  mailbox dispatch core.

HCI/event messages into the internal pump:

| Address | Name | Message |
| --- | --- | --- |
| `0x53020` | `ipc_msg_send_1100` | opcode + status byte + 6-byte address |
| `0x522bc` | `ipc_msg_send_1101` | opcode + one status byte |
| `0x71ec` | `ipc_msg_send_1102_evt` | opcode `8`/`0x59`, event byte, index `+0x80`, status |
| `0x7734` | `ipc_msg_send_1102_conn` | opcode `0x36`, reason byte + address from `conn+0x76/+0x7a` |
| `0x7834` | `le_conn_event_dispatch` | fans out from `0x787c/0x78e8/0x7a18/0x5314a`; opcodes `6`/`9`, reasons `0x23/0x05/0x29/0x2b/0x5d/0x5e/0x53` |

## Call graph (depth 2, named nodes)

```text
ipc_mailbox_dispatch -> ipc_mark_pending
                     -> ipc_fifo_pop_word -> irq_disable_save / irq_restore
ipc_signal_handler_register -> ipc_table_push_words

ipc_message_pump -> ipc_msg_alloc -> ipc_msg_alloc_raw
                 -> ipc_msg_queue_enqueue -> ipc_list_append
                 -> ipc_msg_pool_free
                 -> cm4_memcmp
                 -> ipc_xfer_start
                 -> ipc_module_handler_dispatch
callers: ipc_msg_send_1100, ipc_msg_send_1101, ipc_msg_send_1102_evt,
         ipc_msg_send_1102_conn, le_conn_event_dispatch,
         radio_system_rsp_send, radio_system_request_handler

radio_system_request_handler -> radio_system_module_lookup -> ipc_module_lookup
                             -> radio_system_rsp_send
                             -> radio_system_module_close
                             -> ipc_msg_alloc
                             -> ipc_message_pump

h4tl_write -> 0x4d9a0 -> 0x50dfa / 0x50dc0 / 0x59402
h4tl_rx_complete -> 0x4e0f8 -> 0x4e09c / 0x59402 / 0x50d42
                 -> 0x4e178 -> 0x4f358
```

## What this confirms

1. The signal table has only `0xA868` / `0xA869`; no `0xA870` handler and no
   `am_ipc`/`rpmsg`/`virtio`/`endpoint`/`remoteproc` string exists in the image.
2. The internal message bus is a callback handoff, not an OpenAMP RPMsg bind —
   the host's endpoint-bind wait cannot complete.
3. The system-request path is reached only from internal id `0x206a`; the H4TL
   slot is CM4-private and completion uses BASEPRI, not mailbox signals. No
   host-accessible entry point exists for either path.

See `docs/BLE_DIAG_REPORTS/2026-12-15-radio-status-2.md` for the live failure
evidence and `docs/BLE_OWNERSHIP_PLAN.md` for the ownership boundary.
