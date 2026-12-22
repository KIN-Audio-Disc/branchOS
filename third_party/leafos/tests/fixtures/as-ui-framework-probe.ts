/* as-ui-framework-probe.ts — standalone AS probe for the leafOS UI framework.
 *
 * Built through tools/sketch-host.mjs compileSketch by
 * tests/leafos-ui-framework.test.mjs. It imports the framework modules AS-IS
 * (no JS-reimplemented maths) and exposes integer results via q1..q4 getters.
 * All probe views and proposals are constructed at module init; measured
 * operations exercise the same layout/hit/polar paths the shipped guest uses.
 */
import { ViewSpec } from "../../src/ui/view";
import {
  NodePool, NO_NODE, NODE_CONTAINER, NODE_PRIMITIVE, NODE_HIT,
  TAG_NONE, TAG_CUSTOM, TAG_RING, TAG_RING_SECTOR, TAG_GRID, TAG_TILE,
  TAG_PAGE_WASH, TAG_HUB_LABEL, TAG_PROGRESS_RING, NF_DISABLED,
  validateMotionSlots
} from "../../src/ui/node";
import {
  ProposedViewSize, LAYOUT_CACHE,
  LAYOUT_VSTACK, LAYOUT_HSTACK, LAYOUT_ZSTACK, LAYOUT_SAFECIRCLE,
  LAYOUT_LIST, LAYOUT_GRID, LAYOUT_POLAR_RING, LAYOUT_POLAR_RADIAL,
  LAYOUT_POLARGRID, LAYOUT_ARCLIST, LAYOUT_POLAR_SECTOR,
  LAYOUT_POLAR_ALONGARC, LAYOUT_OUTSIDE_CIRCLE, LAYOUT_ARC_TOO_WIDE,
  LIST_MODE_PLAYLIST, layoutView, layoutPolarView
} from "../../src/ui/layout";
import {
  PolarProposal, PolarPoint, PolarCoord, PolarCell, PolarGridSpec,
  registerPolarGrid, polarToXYInto, xyToPolarInto, arcLength, chord,
  nearestSector, safeBox, cellCentre, cellContains, angleNormalize,
  REGION_SECTOR, REGION_CELL
} from "../../src/ui/polar";
import {
  ENV, packRgba, ENV_FG, ENV_SAFE_RADIUS, ENV_LABEL_RADIUS, ENV_BEZEL,
  ENV_SECTOR_COUNT, ENV_GRID_RINGS,
  CENTER_X, CENTER_Y, PANEL, SAFE_RADIUS, RING_INNER, RING_OUTER,
  safeSquareSide
} from "../../src/ui/env";
import {
  MOD_PADDING, MOD_FRAME, MOD_OPACITY, MOD_FILL, MOD_DITHER, MOD_ON_TAP,
  MOD_ANIMATION, MOD_ENVIRONMENT, MOD_PREFERRED_RING, MOD_DISABLED,
  MODIFIER_LIMIT, LAYOUT_MODIFIER_LIMIT, MOTION_SLOTS_MAX,
  LAYOUT_MOTION_SLOT_LIMIT, modifierPhase, LAYOUT_PHASE, PAINT_PHASE,
  EVENT_PHASE
} from "../../src/ui/modifiers";
import { hitTest, hitTestRow, hitTestTile, hitTile } from "../../src/ui/hit";

const Q16: i32 = 65536;
const PANEL_Q: i32 = PANEL << 16;

let r1: i32 = 0, r2: i32 = 0, r3: i32 = 0, r4: i32 = 0;
export function q1(): i32 { return r1; }
export function q2(): i32 { return r2; }
export function q3(): i32 { return r3; }
export function q4(): i32 { return r4; }

const POINT: PolarPoint = new PolarPoint();
const COORD: PolarCoord = new PolarCoord();
const CELL: PolarCell = new PolarCell();

/* Preallocated proposals: measured operations allocate nothing. */
const P_UNSPEC: ProposedViewSize = new ProposedViewSize(-1, -1, 0);
const P_PANEL: ProposedViewSize = new ProposedViewSize(PANEL << 16, PANEL << 16, 0);
const P_POLAR_FULL: PolarProposal = new PolarProposal(0, PANEL_Q, 0, 65536, SAFE_RADIUS);
const P_POLAR_RING: PolarProposal = new PolarProposal(RING_INNER << 16, RING_OUTER << 16, 0, 65536, SAFE_RADIUS);
const P_POLAR_ARCLIST: PolarProposal = new PolarProposal(50 << 16, 70 << 16, 0, 65536, SAFE_RADIUS);
const P_POLAR_SECTOR: PolarProposal = new PolarProposal(20 << 16, 80 << 16, 0, 32768, SAFE_RADIUS);

function leaf(v: ViewSpec, parent: i16, wPx: i32, hPx: i32, tag: u8 = TAG_CUSTOM): i16 {
  const id = v.addChild(parent, NODE_PRIMITIVE, tag, 0);
  const n = v.node(id);
  n.iw = wPx << 16;
  n.ih = hPx << 16;
  return id;
}
function runRect(v: ViewSpec): i32 {
  return layoutView(v.pool, v.root, P_UNSPEC, ENV, LAYOUT_CACHE, 0);
}
function runRectPanel(v: ViewSpec): i32 {
  return layoutView(v.pool, v.root, P_PANEL, ENV, LAYOUT_CACHE, 0);
}
function runPolar(v: ViewSpec, p: PolarProposal): i32 {
  return layoutPolarView(v.pool, v.root, p, ENV, LAYOUT_CACHE, 0);
}

/* ── rectangular layout views ───────────────────────────────────────── */
const V_STACK: ViewSpec = new ViewSpec(8);
const vA: i16 = leaf(V_STACK, V_STACK.root, 40, 20);
const vB: i16 = leaf(V_STACK, V_STACK.root, 60, 30);
const H_STACK: ViewSpec = new ViewSpec(8);
const hA: i16 = leaf(H_STACK, H_STACK.root, 40, 20);
const hB: i16 = leaf(H_STACK, H_STACK.root, 60, 30);
const Z_STACK: ViewSpec = new ViewSpec(8);
const zA: i16 = leaf(Z_STACK, Z_STACK.root, 40, 20);
const zB: i16 = leaf(Z_STACK, Z_STACK.root, 60, 30);
const SAFE_OK: ViewSpec = new ViewSpec(4);
const SAFE_BIG: ViewSpec = new ViewSpec(4);
const MOD_A: ViewSpec = new ViewSpec(4);
const MOD_B: ViewSpec = new ViewSpec(4);
const MOD_PAINT: ViewSpec = new ViewSpec(4);
const MOD_NINE: ViewSpec = new ViewSpec(4);
const mN: i16 = leaf(MOD_NINE, MOD_NINE.root, 10, 10);
const ENV_OVERRIDE: ViewSpec = new ViewSpec(4);
const ENV_PLAIN: ViewSpec = new ViewSpec(4);
const LIST_VIEW: ViewSpec = new ViewSpec(8);
const GRID_VIEW: ViewSpec = new ViewSpec(8);
const TILE_NEG: ViewSpec = new ViewSpec(4);
const CACHE_VIEW: ViewSpec = new ViewSpec(4);
const DISABLED_VIEW: ViewSpec = new ViewSpec(4);
const DISABLED_LEAF: i16 = leaf(DISABLED_VIEW, DISABLED_VIEW.root, 10, 10);
const DISABLED_HIT_VIEW: ViewSpec = new ViewSpec(4);
const MOTION_OK: ViewSpec = new ViewSpec(4);
const MOTION_BAD: ViewSpec = new ViewSpec(4);
const MOTION_INVALID: ViewSpec = new ViewSpec(4);

/* ── polar views ────────────────────────────────────────────────────── */
const RING_VIEW: ViewSpec = new ViewSpec(12);
const RING_SECTORS: i16[] = [];
const GRID_SPEC: PolarGridSpec = new PolarGridSpec();
const POLAR_GRID_VIEW: ViewSpec = new ViewSpec(12);
const ARCLIST_VIEW: ViewSpec = new ViewSpec(8);
const SECTOR_VIEW: ViewSpec = new ViewSpec(8);
const ALONG_VIEW: ViewSpec = new ViewSpec(4);
const ALONG_BIG: ViewSpec = new ViewSpec(4);
const RADIAL_VIEW: ViewSpec = new ViewSpec(12);
const PREFERRED_VIEW: ViewSpec = new ViewSpec(12);

let gridSpecId: i32 = 0;

/* Init everything once at module init. */
function init(): void {
  V_STACK.node(V_STACK.root).layoutId = LAYOUT_VSTACK;
  V_STACK.node(V_STACK.root).p0 = 4 << 16;
  H_STACK.node(H_STACK.root).layoutId = LAYOUT_HSTACK;
  H_STACK.node(H_STACK.root).p0 = 4 << 16;
  Z_STACK.node(Z_STACK.root).layoutId = LAYOUT_ZSTACK;

  SAFE_OK.node(SAFE_OK.root).layoutId = LAYOUT_SAFECIRCLE;
  leaf(SAFE_OK, SAFE_OK.root, 120, 100);
  SAFE_BIG.node(SAFE_BIG.root).layoutId = LAYOUT_SAFECIRCLE;
  leaf(SAFE_BIG, SAFE_BIG.root, 200, 120);

  MOD_A.node(MOD_A.root).layoutId = LAYOUT_VSTACK;
  const mA: i16 = leaf(MOD_A, MOD_A.root, 40, 20);
  MOD_A.addModifier(mA, MOD_PADDING, 10 << 16);
  MOD_A.addModifier(mA, MOD_FRAME, 200 << 16, 100 << 16, 0);
  MOD_B.node(MOD_B.root).layoutId = LAYOUT_VSTACK;
  const mB: i16 = leaf(MOD_B, MOD_B.root, 40, 20);
  MOD_B.addModifier(mB, MOD_FRAME, 200 << 16, 100 << 16, 0);
  MOD_B.addModifier(mB, MOD_PADDING, 10 << 16);
  MOD_PAINT.node(MOD_PAINT.root).layoutId = LAYOUT_VSTACK;
  const mP: i16 = leaf(MOD_PAINT, MOD_PAINT.root, 40, 20);
  MOD_PAINT.addModifier(mP, MOD_OPACITY, 128);
  MOD_PAINT.addModifier(mP, MOD_FILL, packRgba(1, 2, 3, 255));
  MOD_PAINT.addModifier(mP, MOD_DITHER, 1);

  for (let i = 0; i < 8; i++) MOD_NINE.addModifier(mN, MOD_OPACITY, i);

  ENV_OVERRIDE.node(ENV_OVERRIDE.root).layoutId = LAYOUT_SAFECIRCLE;
  leaf(ENV_OVERRIDE, ENV_OVERRIDE.root, 120, 120);
  ENV_OVERRIDE.addModifier(ENV_OVERRIDE.root, MOD_ENVIRONMENT, ENV_SAFE_RADIUS, 80);
  ENV_PLAIN.node(ENV_PLAIN.root).layoutId = LAYOUT_SAFECIRCLE;
  leaf(ENV_PLAIN, ENV_PLAIN.root, 120, 120);

  LIST_VIEW.node(LIST_VIEW.root).layoutId = LAYOUT_LIST;
  const ln = LIST_VIEW.node(LIST_VIEW.root);
  ln.p0 = LIST_MODE_PLAYLIST; ln.p1 = 18; ln.p2 = 204; ln.p3 = 3;
  for (let i = 0; i < 2; i++) {
    const rid = LIST_VIEW.addChild(LIST_VIEW.root, NODE_HIT, TAG_CUSTOM, 0);
    const rn = LIST_VIEW.node(rid);
    rn.p0 = 48 + i * 20; rn.p1 = 6;
    LIST_VIEW.addModifier(rid, MOD_ON_TAP, 40 + i);
  }

  GRID_VIEW.node(GRID_VIEW.root).layoutId = LAYOUT_ZSTACK;
  const gid = GRID_VIEW.addChild(GRID_VIEW.root, NODE_CONTAINER, TAG_GRID, 0);
  const gn = GRID_VIEW.node(gid);
  gn.layoutId = LAYOUT_GRID;
  gn.p0 = 2; gn.p1 = 2; gn.p2 = 4; gn.p3 = 2; gn.p4 = 4;
  for (let i = 0; i < 4; i++) {
    const tid = GRID_VIEW.addChild(gid, NODE_HIT, TAG_TILE, 0);
    GRID_VIEW.addModifier(tid, MOD_ON_TAP, 50 + i);
  }

  const tn = TILE_NEG.addChild(TILE_NEG.root, NODE_HIT, TAG_CUSTOM, 0);
  hitTile(TILE_NEG.node(tn), 0, 0, 50 << 16, 50 << 16);
  TILE_NEG.addModifier(tn, MOD_ON_TAP, 90);

  CACHE_VIEW.node(CACHE_VIEW.root).layoutId = LAYOUT_VSTACK;
  leaf(CACHE_VIEW, CACHE_VIEW.root, 40, 20);

  DISABLED_VIEW.node(DISABLED_VIEW.root).layoutId = LAYOUT_VSTACK;
  DISABLED_VIEW.addModifier(DISABLED_LEAF, MOD_DISABLED, 1);
  const dh = DISABLED_HIT_VIEW.addChild(DISABLED_HIT_VIEW.root, NODE_HIT, TAG_CUSTOM, 0);
  DISABLED_HIT_VIEW.addModifier(dh, MOD_ON_TAP, 77);
  DISABLED_HIT_VIEW.addModifier(dh, MOD_DISABLED, 1);
  const dhn = DISABLED_HIT_VIEW.node(dh);
  dhn.hitKind = 4; dhn.ha = 100 << 16; dhn.hb = 100 << 16;
  dhn.hc = 30 << 16; dhn.hd = 30 << 16;

  /* motion slots: valid 0+1, repeated slot, invalid slot 2 */
  const m1 = leaf(MOTION_OK, MOTION_OK.root, 10, 10);
  const m2 = leaf(MOTION_OK, MOTION_OK.root, 10, 10);
  MOTION_OK.addModifier(m1, MOD_ANIMATION, 0, 30, 0);
  MOTION_OK.addModifier(m2, MOD_ANIMATION, 0, 30, 1);
  const b1 = leaf(MOTION_BAD, MOTION_BAD.root, 10, 10);
  const b2 = leaf(MOTION_BAD, MOTION_BAD.root, 10, 10);
  const b3 = leaf(MOTION_BAD, MOTION_BAD.root, 10, 10);
  MOTION_BAD.addModifier(b1, MOD_ANIMATION, 0, 30, 0);
  MOTION_BAD.addModifier(b2, MOD_ANIMATION, 0, 30, 1);
  MOTION_BAD.addModifier(b3, MOD_ANIMATION, 0, 30, 0);
  const i1 = leaf(MOTION_INVALID, MOTION_INVALID.root, 10, 10);
  MOTION_INVALID.addModifier(i1, MOD_ANIMATION, 0, 30, 2);

  /* polar Ring: six fixed sectors declared at 0..300 degrees */
  RING_VIEW.node(RING_VIEW.root).layoutId = LAYOUT_POLAR_RING;
  const ring = RING_VIEW.node(RING_VIEW.root);
  ring.p0 = RING_INNER; ring.p1 = RING_OUTER; ring.p2 = 90;
  for (let i = 0; i < 6; i++) {
    const sid = RING_VIEW.addChild(RING_VIEW.root, NODE_HIT, TAG_RING_SECTOR, 0);
    RING_VIEW.node(sid).p0 = i * 60;
    RING_VIEW.addModifier(sid, MOD_ON_TAP, 100 + i);
    RING_SECTORS.push(sid);
  }

  /* polar grid: 2 rings x 4 sectors; first child spans two cells */
  GRID_SPEC.addRing(40 << 16, 60 << 16, 4, 0);
  GRID_SPEC.addRing(60 << 16, 80 << 16, 4, 0);
  gridSpecId = registerPolarGrid(GRID_SPEC);
  POLAR_GRID_VIEW.node(POLAR_GRID_VIEW.root).layoutId = LAYOUT_POLARGRID;
  POLAR_GRID_VIEW.node(POLAR_GRID_VIEW.root).aux = gridSpecId;
  const spans: i32[] = [2, 1, 1, 1, 1, 1];
  for (let i = 0; i < 6; i++) {
    const cid = POLAR_GRID_VIEW.addChild(POLAR_GRID_VIEW.root, NODE_HIT, TAG_CUSTOM, 0);
    POLAR_GRID_VIEW.node(cid).p0 = spans[i];
    POLAR_GRID_VIEW.addModifier(cid, MOD_ON_TAP, 30 + i);
  }

  ARCLIST_VIEW.node(ARCLIST_VIEW.root).layoutId = LAYOUT_ARCLIST;
  for (let i = 0; i < 4; i++) {
    const cid = ARCLIST_VIEW.addChild(ARCLIST_VIEW.root, NODE_HIT, TAG_CUSTOM, 0);
    ARCLIST_VIEW.addModifier(cid, MOD_ON_TAP, 60 + i);
  }

  SECTOR_VIEW.node(SECTOR_VIEW.root).layoutId = LAYOUT_POLAR_SECTOR;
  for (let i = 0; i < 2; i++) {
    const cid = SECTOR_VIEW.addChild(SECTOR_VIEW.root, NODE_HIT, TAG_CUSTOM, 0);
    SECTOR_VIEW.addModifier(cid, MOD_ON_TAP, 70 + i);
  }

  ALONG_VIEW.node(ALONG_VIEW.root).layoutId = LAYOUT_POLAR_ALONGARC;
  const an = ALONG_VIEW.node(ALONG_VIEW.root);
  an.p0 = 90; an.p1 = 0; an.p2 = 16384;
  leaf(ALONG_VIEW, ALONG_VIEW.root, 20, 10);
  ALONG_BIG.node(ALONG_BIG.root).layoutId = LAYOUT_POLAR_ALONGARC;
  const ab = ALONG_BIG.node(ALONG_BIG.root);
  ab.p0 = 90; ab.p1 = 0; ab.p2 = 16384;
  leaf(ALONG_BIG, ALONG_BIG.root, 200, 10);

  RADIAL_VIEW.node(RADIAL_VIEW.root).layoutId = LAYOUT_POLAR_RADIAL;
  RADIAL_VIEW.addChild(RADIAL_VIEW.root, NODE_PRIMITIVE, TAG_PAGE_WASH, 0);
  const rr = RADIAL_VIEW.addChild(RADIAL_VIEW.root, NODE_CONTAINER, TAG_RING, 0);
  RADIAL_VIEW.node(rr).layoutId = LAYOUT_POLAR_RING;
  RADIAL_VIEW.node(rr).p0 = RING_INNER; RADIAL_VIEW.node(rr).p1 = RING_OUTER;
  const rr2 = RADIAL_VIEW.addChild(rr, NODE_HIT, TAG_RING_SECTOR, 0);
  RADIAL_VIEW.node(rr2).p0 = 0;
  const hl = RADIAL_VIEW.addChild(RADIAL_VIEW.root, NODE_PRIMITIVE, TAG_HUB_LABEL, 0);
  RADIAL_VIEW.node(hl).text = Uint8Array.wrap(String.UTF8.encode("KIN"));
  RADIAL_VIEW.addChild(RADIAL_VIEW.root, NODE_PRIMITIVE, TAG_PROGRESS_RING, 0);

  PREFERRED_VIEW.node(PREFERRED_VIEW.root).layoutId = LAYOUT_POLAR_RADIAL;
  const pr = PREFERRED_VIEW.addChild(PREFERRED_VIEW.root, NODE_CONTAINER, TAG_RING, 0);
  PREFERRED_VIEW.node(pr).layoutId = LAYOUT_POLAR_RING;
  PREFERRED_VIEW.node(pr).p0 = RING_INNER; PREFERRED_VIEW.node(pr).p1 = RING_OUTER;
  PREFERRED_VIEW.addModifier(pr, MOD_PREFERRED_RING, 100, 110, 80);
  const prs = PREFERRED_VIEW.addChild(pr, NODE_HIT, TAG_RING_SECTOR, 0);
  PREFERRED_VIEW.node(prs).p0 = 0;
}
init();

/* ── rectangular queries ────────────────────────────────────────────── */


export function runVStack(): i32 {
  const refusal = runRect(V_STACK);
  const a = V_STACK.node(vA), b = V_STACK.node(vB);
  const root = V_STACK.node(V_STACK.root);
  r1 = root.bw; r2 = root.bh; r3 = a.by; r4 = b.by;
  return refusal;
}
export function runHStack(): i32 {
  const refusal = runRect(H_STACK);
  const a = H_STACK.node(hA), b = H_STACK.node(hB);
  const root = H_STACK.node(H_STACK.root);
  r1 = root.bw; r2 = root.bh; r3 = a.bx; r4 = b.bx;
  return refusal;
}
export function runZStack(): i32 {
  const refusal = runRect(Z_STACK);
  const root = Z_STACK.node(Z_STACK.root);
  const a = Z_STACK.node(zA), b = Z_STACK.node(zB);
  r1 = root.bw; r2 = root.bh; r3 = a.bx; r4 = b.bx;
  return refusal;
}
export function safeRun(which: i32): i32 {
  const refusal = which == 0 ? runRectPanel(SAFE_OK) : runRectPanel(SAFE_BIG);
  if (which == 0) {
    const child = SAFE_OK.node(SAFE_OK.node(SAFE_OK.root).firstChild);
    r1 = child.bx; r2 = child.by; r3 = child.bw; r4 = child.bh;
  }
  return refusal;
}
export function modRun(which: i32): i32 {
  const v = which == 0 ? MOD_A : (which == 1 ? MOD_B : MOD_PAINT);
  const refusal = runRect(v);
  const root = v.node(v.root);
  const child = v.node(root.firstChild);
  r1 = root.bw; r2 = root.bh; r3 = child.bw; r4 = child.bh;
  return refusal;
}
export function modNine(): i32 {
  r1 = MOD_NINE.addModifier(mN, MOD_OPACITY, 9);
  r2 = <i32>MOD_NINE.node(mN).modCount;
  return r1;
}
export function modConstants(): i32 {
  r1 = MODIFIER_LIMIT;
  r2 = LAYOUT_MODIFIER_LIMIT;
  r3 = modifierPhase(MOD_PADDING);
  r4 = modifierPhase(MOD_FILL);
  return modifierPhase(MOD_ON_TAP);
}
export function envRun(which: i32): i32 {
  if (which == 0) return runRectPanel(ENV_OVERRIDE);
  if (which == 1) return runRectPanel(ENV_PLAIN);
  const old = ENV.base().safeRadius;
  ENV.base().setKey(ENV_SAFE_RADIUS, 80);
  const res = runRectPanel(ENV_PLAIN);
  ENV.base().setKey(ENV_SAFE_RADIUS, old);
  return res;
}
export function envStack(): i32 {
  const base = ENV.base().fg;
  const red = packRgba(255, 0, 0, 255);
  ENV.pushKey(ENV_FG, red);
  r1 = ENV.current().fg;
  r2 = ENV.base().fg;
  r3 = ENV.depth;
  ENV.pop();
  r4 = ENV.current().fg;
  return base;
}
export function envPolarKeys(): i32 {
  const oldLabel = ENV.base().labelRadius;
  const oldBezel = ENV.base().bezel;
  ENV.base().setKey(ENV_LABEL_RADIUS, 77);
  ENV.base().setKey(ENV_BEZEL, 3);
  r1 = ENV.base().getKey(ENV_LABEL_RADIUS);
  r2 = ENV.base().getKey(ENV_BEZEL);
  r3 = ENV.base().getKey(30 /* ENV_SECTOR_COUNT */);
  r4 = ENV.base().getKey(31 /* ENV_GRID_RINGS */);
  ENV.base().setKey(ENV_LABEL_RADIUS, oldLabel);
  ENV.base().setKey(ENV_BEZEL, oldBezel);
  return 0;
}
export function envPolarMore(): i32 {
  const oldS = ENV.base().sectorCount;
  const oldG = ENV.base().gridRings;
  ENV.base().setKey(ENV_SECTOR_COUNT, 8);
  ENV.base().setKey(ENV_GRID_RINGS, 3);
  r1 = ENV.base().getKey(ENV_SECTOR_COUNT);
  r2 = ENV.base().getKey(ENV_GRID_RINGS);
  r3 = oldS;
  r4 = oldG;
  ENV.base().setKey(ENV_SECTOR_COUNT, oldS);
  ENV.base().setKey(ENV_GRID_RINGS, oldG);
  return 0;
}
export function listRun(): i32 {
  const res = runRect(LIST_VIEW);
  const row0 = LIST_VIEW.node(LIST_VIEW.node(LIST_VIEW.root).firstChild);
  r1 = row0.by; r2 = row0.bh;
  return res;
}
export function listHitY(yQ16: i32): i32 {
  const m = hitTestRow(LIST_VIEW.pool, yQ16);
  r1 = m.nodeId; r2 = m.actionId; r3 = m.hit ? 1 : 0;
  return r3;
}
export function gridRun(): i32 {
  const res = runRect(GRID_VIEW);
  const grid = GRID_VIEW.node(GRID_VIEW.node(GRID_VIEW.root).firstChild);
  const tile = GRID_VIEW.node(grid.firstChild);
  r1 = tile.bx; r2 = tile.by; r3 = tile.bw; r4 = tile.bh;
  return res;
}
export function gridHit(index: i32): i32 {
  const grid = GRID_VIEW.node(GRID_VIEW.node(GRID_VIEW.root).firstChild);
  let id = grid.firstChild;
  for (let i = 0; i < index && id != NO_NODE; i++) id = GRID_VIEW.node(id).nextSibling;
  const tile = GRID_VIEW.node(id);
  const m = hitTestTile(GRID_VIEW.pool, tile.bx + (tile.bw >> 1), tile.by + (tile.bh >> 1));
  r1 = m.nodeId; r2 = m.actionId; r3 = m.hit ? 1 : 0;
  return r3;
}
export function tileNeg(xQ16: i32, yQ16: i32): i32 {
  const m = hitTestTile(TILE_NEG.pool, xQ16, yQ16);
  r1 = m.nodeId; r2 = m.actionId; r3 = m.hit ? 1 : 0;
  return r3;
}

/* ── polar geometry queries ─────────────────────────────────────────── */

export function polarXY(rQ16: i32, angle: i32): i32 {
  polarToXYInto(rQ16, angle, POINT);
  r1 = POINT.x; r2 = POINT.y;
  return 0;
}
export function xyPolar(xQ16: i32, yQ16: i32): i32 {
  xyToPolarInto(xQ16, yQ16, COORD);
  r1 = COORD.r; r2 = COORD.angle;
  return 0;
}
export function polarMath(rQ16: i32, span: i32): i32 {
  r1 = arcLength(rQ16, span);
  r2 = chord(rQ16, span);
  r3 = nearestSector(span, 6);
  r4 = angleNormalize(span);
  return 0;
}
export function safeBoxQuery(radiusPx: i32): i32 {
  const b = safeBox(radiusPx);
  r1 = b.x; r2 = b.y; r3 = b.w; r4 = b.h;
  return safeSquareSide(radiusPx);
}
export function cellQuery(rIn: i32, rOut: i32, a0: i32, span: i32,
                          r: i32, angle: i32): i32 {
  CELL.set(0, 0, rIn, rOut, a0, span);
  r1 = cellContains(CELL, angle, r) ? 1 : 0;
  const p = cellCentre(CELL);
  r2 = p.x; r3 = p.y;
  return 0;
}

/* ── polar layout / hit queries ─────────────────────────────────────── */

export function ringRun(): i32 {
  const refusal = runPolar(RING_VIEW, P_POLAR_RING);
  const n = RING_VIEW.node(RING_SECTORS[0]);
  r1 = n.ha; r2 = n.hb; r3 = n.hc; r4 = n.hd;
  return refusal;
}
export function ringHitSector(angle: i32, radiusQ16: i32): i32 {
  const m = hitTest(RING_VIEW.pool, angle, radiusQ16);
  return m.hit ? m.sector : -1;
}
export function ringHitQ(angle: i32, radiusQ16: i32): i32 {
  const m = hitTest(RING_VIEW.pool, angle, radiusQ16);
  r1 = m.nodeId; r2 = m.actionId; r3 = m.hit ? 1 : 0;
  return r3;
}
export function gridPolarRun(): i32 {
  const refusal = runPolar(POLAR_GRID_VIEW, P_POLAR_FULL);
  const n = POLAR_GRID_VIEW.node(POLAR_GRID_VIEW.node(POLAR_GRID_VIEW.root).firstChild);
  r1 = n.ha; r2 = n.hb; r3 = n.hc; r4 = n.hd;
  return refusal;
}
export function gridPolarChild(index: i32): i32 {
  let id = POLAR_GRID_VIEW.node(POLAR_GRID_VIEW.root).firstChild;
  for (let i = 0; i < index && id != NO_NODE; i++) id = POLAR_GRID_VIEW.node(id).nextSibling;
  const n = POLAR_GRID_VIEW.node(id);
  r1 = n.ha; r2 = n.hb; r3 = n.hc; r4 = n.hd;
  return 0;
}
export function gridPolarHit(angle: i32, radiusQ16: i32): i32 {
  const m = hitTest(POLAR_GRID_VIEW.pool, angle, radiusQ16);
  r1 = m.nodeId; r2 = m.actionId; r3 = m.hit ? 1 : 0;
  return r3;
}
export function arcListRun(): i32 {
  const refusal = runPolar(ARCLIST_VIEW, P_POLAR_ARCLIST);
  const n = ARCLIST_VIEW.node(ARCLIST_VIEW.node(ARCLIST_VIEW.root).firstChild);
  r1 = n.ha; r2 = n.hb; r3 = n.hc; r4 = n.hd;
  return refusal;
}
export function arcListHitQ(angle: i32, radiusQ16: i32): i32 {
  const m = hitTest(ARCLIST_VIEW.pool, angle, radiusQ16);
  r1 = m.nodeId; r2 = m.actionId; r3 = m.hit ? 1 : 0;
  return r3;
}
export function arcListChild(index: i32): i32 {
  let id = ARCLIST_VIEW.node(ARCLIST_VIEW.root).firstChild;
  for (let i = 0; i < index && id != NO_NODE; i++) id = ARCLIST_VIEW.node(id).nextSibling;
  const n = ARCLIST_VIEW.node(id);
  r1 = n.ha; r2 = n.hb; r3 = n.hc; r4 = n.hd;
  return 0;
}
export function sectorRun(): i32 {
  const refusal = runPolar(SECTOR_VIEW, P_POLAR_SECTOR);
  let id = SECTOR_VIEW.node(SECTOR_VIEW.root).firstChild;
  const a = SECTOR_VIEW.node(id);
  const b = SECTOR_VIEW.node(SECTOR_VIEW.node(id).nextSibling);
  r1 = a.ha; r2 = a.hb; r3 = b.ha; r4 = b.hb;
  return refusal;
}
export function alongRun(big: i32): i32 {
  const v = big == 0 ? ALONG_VIEW : ALONG_BIG;
  const refusal = runPolar(v, P_POLAR_FULL);
  if (big == 0) {
    const n = ALONG_VIEW.node(ALONG_VIEW.node(ALONG_VIEW.root).firstChild);
    r1 = n.bx + (n.bw >> 1); r2 = n.by + (n.bh >> 1);
    r3 = n.bw; r4 = n.bh;
  }
  return refusal;
}
export function radialRun(): i32 {
  const refusal = runPolar(RADIAL_VIEW, P_POLAR_FULL);
  let id = RADIAL_VIEW.node(RADIAL_VIEW.root).firstChild;
  let packed: i32 = 0;
  let i = 0;
  while (id != NO_NODE && i < 4) {
    packed |= <i32>RADIAL_VIEW.node(id).layer << (i * 8);
    id = RADIAL_VIEW.node(id).nextSibling;
    i += 1;
  }
  r1 = packed;
  const ring = RADIAL_VIEW.node(RADIAL_VIEW.node(RADIAL_VIEW.root).firstChild);
  return refusal;
}
export function preferredRun(): i32 {
  const refusal = runPolar(PREFERRED_VIEW, P_POLAR_FULL);
  const root = PREFERRED_VIEW.node(PREFERRED_VIEW.root);
  const ring = PREFERRED_VIEW.node(root.firstChild);
  const sec = PREFERRED_VIEW.node(ring.firstChild);
  r1 = sec.ha; r2 = sec.hb;
  r3 = ENV.current().labelRadius;
  r4 = ENV.depth;
  return refusal;
}

/* ── modifiers / motion / disabled / cache ─────────────────────────── */

export function motionSlot(which: i32): i32 {
  if (which == 0) return validateMotionSlots(MOTION_OK.pool);
  if (which == 1) return validateMotionSlots(MOTION_BAD.pool);
  return validateMotionSlots(MOTION_INVALID.pool);
}
export function motionConsts(): i32 {
  r1 = MOTION_SLOTS_MAX;
  r2 = LAYOUT_MOTION_SLOT_LIMIT;
  return 0;
}
export function disabledRun(): i32 {
  const refusal = runRect(DISABLED_VIEW);
  r1 = (DISABLED_VIEW.node(DISABLED_LEAF).flags & NF_DISABLED) != 0 ? 1 : 0;
  return refusal;
}
export function disabledHit(): i32 {
  const m = hitTestTile(DISABLED_HIT_VIEW.pool, 110 << 16, 110 << 16);
  return m.hit ? 1 : 0;
}
export function cacheRun(): i32 {
  layoutView(CACHE_VIEW.pool, CACHE_VIEW.root, P_UNSPEC, ENV, LAYOUT_CACHE, 777);
  const runs1 = CACHE_VIEW.pool.layoutRuns;
  const reuses1 = CACHE_VIEW.pool.layoutReuses;
  layoutView(CACHE_VIEW.pool, CACHE_VIEW.root, P_UNSPEC, ENV, LAYOUT_CACHE, 777);
  r1 = runs1;
  r2 = reuses1;
  r3 = CACHE_VIEW.pool.layoutRuns;
  r4 = CACHE_VIEW.pool.layoutReuses;
  return 0;
}
