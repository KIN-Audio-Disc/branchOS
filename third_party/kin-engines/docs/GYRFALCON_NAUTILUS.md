# Gyrfalcon + Nautilus — the LeafOS sketchbook (implementation spec)

> Status: **DIRECTION SET** (2026-10-13, owner). Gyrfalcon becomes a p5-like
> creative stack for LeafOS work: same verbs as p5, portable code underneath,
> running on the web page and on the Apollo chip from one source. Nautilus
> (polar menu + HID math) is already built as device code and stays as the
> reference it is. Animal naming per `ARCHITECTURE.md` → Libraries.

**How it should feel to use:** like p5. A sketch is a setup that runs once
and a draw that runs every tick. Circles, rectangles, lines, text, raw
pixels, images, vectors for position and motion, round-coordinate helpers
for the ring menus. If you know p5, you know this library — same verbs
wherever possible, nothing new to learn.

**How it is built:** portable code with whole-number math throughout — no
floating point, no clever memory use — because the little chip needs that
to stay fast. One source feeds both targets: the web page runs it as a
module, the chip runs it natively. No translation layer, no engine added
to the firmware, no second copy to drift.

**What already exists:** a small graphics foundation (basic shapes, color
handling) plus the finished nautilus menu math. This stack grows on top of
both — they are the ground floor, this is the workshop.

---

## 1. Rules (inherited from LeafOS, non-negotiable)

- Sketches receive a tick number (integer), never wall-clock time. Any
  moment replays exactly.
- Whole-number math in the portable core. The browser side may use floats
  only outside the shared code — never inside it.
- No randomness in drawing. If chance is ever needed, it is seeded from
  the tick and owned by the sketch.
- Determinism is the test: same ticks in, same pixels out, on web and chip.

## 2. The sketch shape

Every sketch is two functions:

- `setup()` — runs once. Loads images and fonts, sets sizes, prepares.
- `draw(tick)` — runs every tick. Reads state, draws the frame.

A small runner hosts sketches on each side: on the web a lab page
(reload and see), on the chip the same sketch compiled in. The sketch
itself never knows which side it is on.

## 3. What the library covers (the whole lot)

- **Shapes** — circle, rectangle, line, arc, polygon, ring. Fill and
  outline colors, line weight.
- **Text** — draw strings at positions, sizes, alignment. **Your own
  fonts from day one**: fonts load from files at runtime in a simple
  bitmap format the library understands (converted at build time from
  your sources — you own the look, the library owns the raster).
- **Raw pixels** — read and write individual pixels, whole-frame access
  for effects (dither, fades, glitches).
- **Images** — **load files at runtime**, draw them whole, scaled,
  cropped, tinted. A small platform layer hides the difference: fetch
  on the web, storage read on the chip. Fixed working buffers — a
  picture too big for the buffer is refused loudly, never silently
  cropped.
- **Vectors** — a position-and-motion helper (add, subtract, scale,
  length, direction, rotate) for anything that moves.
- **Round coordinates** — polar helpers for ring menus: place items on
  an arc, find the nearest item to a finger angle, wrap cleanly across
  the seam. This is the nautilus math, exposed for sketches.
- **Transforms** — save/restore drawing state (position, rotation,
  scale) around a piece of drawing, p5-style.
- **Layers & palette discipline** — black ground, white, neon blue
  type, deep-cyan grid, one fixed orange band drawn last. Same look
  contract as the signed-off lab reference.

## 4. Nautilus (built — reference, untouched)

Polar menu + HID math lives as device code, tested and green. Sketches
use it through the round-coordinate helpers (§3); nobody re-derives it.
Tap selects, long-press is the second action; fancier gestures stay
named-but-off until the owner supplies their numbers (OPEN O-N2).

## 5. Fixed numbers (the one table — everything cites here)

Same values as proven in the lab and the core: glide slowdown 22 per
second, stopped means under 0.1 degree, finger-recency window 6 ticks,
device spacing 12 degrees on radius 320 around centre (120,500); demo
scale 24 degrees on radius 650. Wheel 0.04 and drag 0.06 degrees per
pixel. 96-step wheel grid with shortest-path unwrap. 60 ticks per
second. Type 45px Helvetica-style caps until your own fonts land, then
yours. Colors per §3.

## 6. Verification

- Same ticks → same pixels, web vs chip (the definition of done).
- New drawing pieces arrive with a sketch that shows them, web first.
- No floating point, no heap, no randomness in the portable core —
  checked by grep in review, same as the existing device gates.
- Manual: lab page runs the sketch; chip build runs the same sketch.

## 7. OPEN (do not guess)

- **O-G1** — firmware effect names (easing/timeline) are absent from
  this checkout; library names here are provisional until firmware lands.
- **O-N2** — double-tap / swipe / flick thresholds: named tunables,
  default off; owner supplies numbers.
- **O-F1** — the runtime font file format: to be defined with the
  owner's first fonts (bitmap, fixed sizes to start).
- **O-F2** — the runtime image path on the chip (which storage, max
  sizes): to be defined against the Apollo board bringup.
