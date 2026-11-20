/* screens/playing/index.ts — one folder per screen: its packed state, its
 * page draw and nothing else. The generic entry imports only this name. */
export {
  PLAYING_MAGIC, PLAYING_VERSION, PLAYING_HEADER,
  LINE_FIXED, TEXT_FIXED, COV_FIXED, RUN_FIXED, MAX_LINES, MAX_TEXTS,
  PlayingInput, PlayingRecord,
} from "./state";
export { drawPlaying } from "./page";
