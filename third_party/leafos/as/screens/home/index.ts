/* screens/home/index.ts — one folder per screen: its packed state, its
 * page draw and nothing else. The generic entry imports only this name. */
export {
  HOME_MAGIC, HOME_VERSION, HOME_HEADER,
  WEDGE_FIXED, SPOKE_FIXED, RIM_FIXED, SPRITE_FIXED,
  TEXT_FIXED, COV_FIXED, RUN_FIXED, MAX_WEDGES, MAX_SPOKES, MAX_TEXTS,
  HomeInput, HomeRecord,
} from "./state";
export { drawHome } from "./page";
