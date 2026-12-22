/* render.ts — walk the static view tree in z/layer order through Graphics.
 *
 * One render pass per layer keeps the fixed five-layer stack intact:
 * LayerStack calls the page's drawLayer for each visible layer and the page
 * delegates here. Before the walk the view's layout is ensured at its epoch
 * (cached bounds/hit records are reused while the epoch is unchanged);
 * Environment is refreshed from the World's state_host tokens; then a
 * depth-first walk pushes each node's .environment modifiers on entry, paints
 * the node when its layer matches, walks its children, and pops on exit.
 *
 * No allocation, no clock beyond the passed tick, no wire opcode, no second
 * rasteriser: every pixel path goes through the existing Graphics facade.
 */
import { Graphics } from "../graphics";
import { World } from "../world";
import { I32, U8 } from "../types";
import { ViewSpec } from "./view";
import {
  ViewNode, NodePool, NF_VISIBLE, NF_NO_PAINT, NF_HIT_ONLY,
  NF_DISABLED, NF_SELECTED, NF_FOCUSED,
  TAG_NONE, TAG_PAGE_WASH, TAG_RING, TAG_RING_SECTOR, TAG_RING_HIT,
  TAG_HUB, TAG_MEDALLION, TAG_HUB_LABEL, TAG_BEZEL, TAG_LIST, TAG_ROW,
  TAG_GRID, TAG_TILE, TAG_TEXT, TAG_LABEL, TAG_COVER, TAG_PROGRESS_RING,
  TAG_TOGGLE, TAG_SLIDER, TAG_STEPPER, TAG_DIVIDER, TAG_SPACER, TAG_CUSTOM, TAG_PAGE_CLEAR,
  TAG_POLAR_GRID, TAG_ARCLIST, TAG_SECTOR
} from "./node";
import { MOD_ENVIRONMENT, MOD_PREFERRED_RING, MOD_DISABLED, MOD_SELECTED, MOD_FOCUSED, MOD_ANIMATION } from "./modifiers";
import {
  Environment, envCurrent, syncEnvFromWorld
} from "./env";
import { validateMotionSlots } from "./node";
import {
  ProposedViewSize, UNSPECIFIED, layoutView, layoutPolarView, isPolarLayoutId,
  LayoutCache
} from "./layout";
import { PolarProposal } from "./polar";
import { PANEL, SAFE_RADIUS, ENV_RING_INNER, ENV_RING_OUTER, ENV_LABEL_RADIUS } from "./env";
import { paintPageWash, paintPageClear } from "./components/wash";
import { paintRing, paintBezel } from "./components/ring";
import { paintHub, paintMedallion, paintHubLabel } from "./components/hub";
import { paintText, paintLabel } from "./components/text";
import { paintCover } from "./components/cover";
import { paintList } from "./components/list";
import { paintGrid } from "./components/grid";
import { paintToggle, paintStepper } from "./components/controls";
import { paintDivider, paintSpacer } from "./components/layout-parts";
import { paintPolarGrid, paintArcList } from "./components/polar";

const ROOT_PROPOSAL: ProposedViewSize = new ProposedViewSize(UNSPECIFIED, UNSPECIFIED, 0);
const ROOT_POLAR_PROPOSAL: PolarProposal = new PolarProposal(0, PANEL << 16, 0, 65536, SAFE_RADIUS);

/** Paint one node using its tag (stateless components) or its painter slot. */
function paintNode(view: ViewSpec, g: Graphics, world: World, tick: I32,
                  n: ViewNode, env: Environment): void {
  if (n.painter != 0) {
    view.painterAt(n.painter).paint(g, world, tick, view.pool, n, env);
    return;
  }
  switch (n.tag) {
    case TAG_PAGE_WASH: paintPageWash(g, world, tick, view.pool, n, env); return;
    case TAG_PAGE_CLEAR: paintPageClear(g, world, tick, view.pool, n, env); return;
    case TAG_RING: paintRing(g, world, tick, view.pool, n, env); return;
    case TAG_HUB: paintHub(g, world, tick, view.pool, n, env); return;
    case TAG_MEDALLION: paintMedallion(g, world, tick, view.pool, n, env); return;
    case TAG_HUB_LABEL: paintHubLabel(g, world, tick, view.pool, n, env); return;
    case TAG_BEZEL: paintBezel(g, world, tick, view.pool, n, env); return;
    case TAG_LIST: paintList(g, world, tick, view.pool, n, env); return;
    case TAG_GRID: paintGrid(g, world, tick, view.pool, n, env); return;
    case TAG_TEXT: paintText(g, world, tick, view.pool, n, env); return;
    case TAG_LABEL: paintLabel(g, world, tick, view.pool, n, env); return;
    case TAG_COVER: paintCover(g, world, tick, view.pool, n, env); return;
    case TAG_PROGRESS_RING:
      return;
    case TAG_TOGGLE: paintToggle(g, world, tick, view.pool, n, env); return;
    case TAG_STEPPER: paintStepper(g, world, tick, view.pool, n, env); return;
    case TAG_DIVIDER: paintDivider(g, world, tick, view.pool, n, env); return;
    case TAG_POLAR_GRID: paintPolarGrid(g, world, tick, view.pool, n, env); return;
    case TAG_ARCLIST: paintArcList(g, world, tick, view.pool, n, env); return;
    case TAG_SPACER: paintSpacer(g, world, tick, view.pool, n, env); return;
    case TAG_SLIDER:
    case TAG_RING_HIT:
    case TAG_RING_SECTOR:
    case TAG_ROW:
    case TAG_TILE:
    case TAG_NONE:
    case TAG_CUSTOM:
    default:
      return;
  }
}

function renderWalk(view: ViewSpec, id: i16, g: Graphics, world: World,
                    tick: I32, layer: I32): void {
  if (id < 0) return;
  const n = view.pool.nodeAt(id);
  let pushed = 0;
  let fl = n.flags & ~(NF_DISABLED | NF_SELECTED | NF_FOCUSED);
  for (let i = 0; i < <i32>n.modCount; i++) {
    const m = n.mods[i];
    if (m.kind == MOD_DISABLED) { if (m.a != 0) fl |= NF_DISABLED; }
    else if (m.kind == MOD_SELECTED) { if (m.a != 0) fl |= NF_SELECTED; }
    else if (m.kind == MOD_FOCUSED) { if (m.a != 0) fl |= NF_FOCUSED; }
    else if (m.kind == MOD_ENVIRONMENT) {
      if (view.env.pushKey(m.a, m.b)) pushed += 1;
    } else if (m.kind == MOD_PREFERRED_RING) {
      if (view.env.push()) {
        const e = view.env.current();
        e.setKey(ENV_RING_INNER, m.a);
        e.setKey(ENV_RING_OUTER, m.b);
        e.setKey(ENV_LABEL_RADIUS, m.c);
        pushed += 1;
      }
    }
  }
  n.flags = fl;
  if ((n.flags & NF_VISIBLE) != 0 && n.layer == layer &&
      (n.flags & NF_NO_PAINT) == 0 && (n.flags & NF_HIT_ONLY) == 0) {
    paintNode(view, g, world, tick, n, view.env.current());
    view.pool.paintRuns += 1;
  }
  let child = n.firstChild;
  while (child >= 0) {
    renderWalk(view, child, g, world, tick, layer);
    child = view.pool.nodeAt(child).nextSibling;
  }
  while (pushed > 0) { view.env.pop(); pushed -= 1; }
}

/** Ensure layout is current, refresh env tokens, render ONE layer. */
export function renderLayer(view: ViewSpec, g: Graphics, world: World,
                            tick: I32, layer: I32): I32 {
  syncEnvFromWorld(world);
  const motion = validateMotionSlots(view.pool);
  if (motion != 0) return motion;
  const refusal = isPolarLayoutId(view.node(view.root).layoutId)
    ? layoutPolarView(view.pool, view.root, ROOT_POLAR_PROPOSAL,
                      view.env, view.cache, view.epoch)
    : layoutView(view.pool, view.root, ROOT_PROPOSAL,
                 view.env, view.cache, view.epoch);
  renderWalk(view, view.root, g, world, tick, layer);
  return refusal;
}

/** Convenience for probes: all five layers in z order (no shell gates). */
export function renderAll(view: ViewSpec, g: Graphics, world: World,
                          tick: I32): I32 {
  let refusal = 0;
  for (let layer = 0; layer < 5; layer++) {
    const r = renderLayer(view, g, world, tick, layer);
    if (r != 0) refusal = r;
  }
  return refusal;
}
