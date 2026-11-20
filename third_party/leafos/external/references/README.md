# External references

Read-only sources kept beside leafOS so a design decision can be checked against
the original, not against a paraphrase. Nothing here is compiled, linked or
shipped; the tree is excluded from the knowledge index.

## p5js — `p5js/`

A pinned **reference-only submodule**. It is the API and data-shape model for the
leafOS front end, not a dependency and not a renderer.

- URL: `https://github.com/processing/p5.js.git`
- Pinned tag: `v2.4.0`
- Pinned commit: `da6bd6157c98b8b110f1000b9e119948cf81ca35`
- Fetched shallow (`--depth 1`) because only the source is needed.

Files that matter most for `docs/GRAPHICS_API.md`:

| File | What we copy |
|---|---|
| `src/core/p5.Renderer.js` | the renderer's `states` record, `push()`/`pop()` diff stack, `beginShape`/`vertex`/`endShape`, and the split between style setters and draw calls |
| `src/core/States.js` | the diff-based state stack (set a value, take the diff, apply it back on pop) |
| `src/core/p5.Graphics.js` | an off-screen drawing surface with its own renderer, `width`/`height`, `reset()` and `pixelDensity()` |
| `src/shape/2d_primitives.js` | `rect`, `circle`, `ellipse`, `line`, `point`, `arc`, `triangle`, `quad` semantics and `rectMode`/`ellipseMode` adjustment |
| `src/color/p5.Color.js` | colour objects and `colorMode(RGB|HSB|HSL)` |

We do **not** copy the DOM, the browser canvas backend, WebGL, the accessibility
output layer or p5's event loop. leafOS has a fixed tick, one panel, and a wire
executor; only the command vocabulary and the state model are borrowed.
