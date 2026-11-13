# runtime — the sketch contract, and only the contract

**No implementation lives here, deliberately.**

`AGENTS.md` §2: *no vendor SDK code inside libraries — `platform/` only, behind
shims.* WAMR is vendor code. So the wasm engine that hosts a sketch lives in
`platform/`, and this folder carries only what leafOS is willing to promise a
sketch — the interface the platform implements.

## The contract

| Concern | Contract |
|---|---|
| Tick the guest | the platform runs `draw(tick)` once per logical tick, before `present` |
| Deliver input | queued events drain in order immediately before `draw`; gestures arrive as **exports** (`on_rotate`/`on_tap`/`on_hold`) |
| Isolate | a per-tick **instruction budget**; memory bounded by a fixed guest heap plus an arena sized for two instances |
| Resources | the guest declares `(id, kind, format, LOD[])`; the platform validates ranges in two passes, copies payloads out during the call, decodes, streams — the guest only ever sees an `id` |
| Replace | `reload_begin` / `reload_write` / `reload_commit`, with magic + CRC, and rollback that destroys only the new instance |
| Contain failure | a trap disables the sketch for the session; the previous instance stays active and the fallback scene draws |

## Rules

1. **The core never links the sandbox.** A sketch is a *provider* registered
   through the interface table, like an app. No WAMR type may appear in a header
   that `leafos::core` includes.
2. **No device pointers to a guest.** Resources travel by id and are copied by
   the host; guest memory is never retained past the call that declared it.
3. **Quota before capability.** A guest that can exceed its budget is a
   capability, not an inconvenience.
4. **One sketch, two hosts.** The browser runs the same C against the same ops,
   so a difference is a port difference, never a sketch difference.

Full detail: [`../docs/ABI.md`](../docs/ABI.md).
