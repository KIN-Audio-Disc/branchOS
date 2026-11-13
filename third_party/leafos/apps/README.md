# apps — product UI as providers

Optional target. The core builds and runs without apps (`README.md` rule 4).

## What belongs here

The device's own UI, expressed as **layer providers and screen definitions**
rather than as privileged code inside the core:

```
coverflow   the cover-art surface
mixtape     the tape/side view
library     browsing, search
nowplaying  transport state and metadata
foreign_adapter   registers an existing C UI as a layer  ← the strangler seam
```

## The strangler seam

`foreign_adapter.c` exists so an existing UI can register as a layer and keep
drawing through the *existing* Gyrfalcon primitives, unchanged, while the rest of
the OS moves onto the core. That makes porting incremental: one screen at a time,
device shipping throughout, no big-bang rewrite and no parallel truth.

The moment a piece is re-expressed as a provider, the adapter entry for it is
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
