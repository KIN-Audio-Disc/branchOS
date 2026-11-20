/* screens/history/index.ts — one folder per screen: its packed state, its
 * page draw and nothing else. The generic entry imports only this name. */
export {
  HISTORY_MAGIC, HISTORY_VERSION, HISTORY_HEADER,
  LINE_FIXED, TEXT_FIXED, COV_FIXED, RUN_FIXED, MAX_ROWS,
  HistoryInput, HistoryRecord,
} from "./state";
export { drawHistory } from "./page";
