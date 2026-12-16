# apps — product UI as providers

Optional target. The core builds and runs without apps (`README.md` rule 4).

Status: **planned, not code.** `apps/` contains only this README — no provider
sources and no `leafos::apps` CMake target exist in this tree today.

Gates: from the repository root, `./scripts/gate.sh --clean-first` and
`npm test`; the enforced gate proves the core without apps.

## What belongs here

The device's own UI, expressed as **layer providers and screen definitions**
rather than as privileged code inside the core:

These are **planned seams**, not current code — none of the names below is a
file, directory or target here yet:

```
coverflow       planned — the cover-art surface
mixtape         planned — the tape/side view
library         planned — browsing, search
nowplaying      planned — transport state and metadata
foreign_adapter.c  planned — a future seam for registering an existing C UI
                   as a layer (the strangler idea)
```

## The strangler seam (planned)

`foreign_adapter.c` does **not** exist yet. The intended seam would let an
existing UI register as a layer and keep drawing through the *existing*
Gyrfalcon primitives, unchanged, while the rest of the OS moves onto the core.
That would make porting incremental: one screen at a time, device shipping
throughout, no big-bang rewrite and no parallel truth.

When a piece is re-expressed as a provider, the adapter entry for it should be
deleted. The adapter is a migration tool with a lifetime, not a permanent layer.

## Rules

1. **Providers, not links.** The core never links `leafos::apps`. `platform/`
   registers providers at init through the interface table, so an app can be
   swapped, reordered or omitted without touching the core.
2. **No `platform/`.** Apps draw; they do not talk to panels, radios, storage or
   the sandbox. Every such need is a port call made by the platform.
3. **No wire.** The mirror and the transport are not an app's business.
4. **Screens are registry rows**, so their order, transitions and visibility stay
   data — replayable, and not compiled into control flow.
5. **No direct state writes outside the core.** If an app needs a noun changed,
   the noun has one authority (`docs/OS_MODEL.md` §4) and the app goes through it.

## Why the split exists

Product UI is the code most likely to erode every invariant in this repo — it is
where "just this once" lives. Giving it its own target, its own tier switch, and
no vendor or platform access keeps the erosion visible in the build graph.
