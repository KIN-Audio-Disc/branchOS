/* charts.ts — derived personal/encounter chart rows for HISTORY's ArcList.
 *
 * Charts are DERIVED views, never a second history store: every row value is
 * computed on demand from confirmed state_host facts and the one AS-only
 * StreetPass encounter summary. Six bounded rows (0..100) drive the polar
 * ArcList arcs and pips; named NO_AUTHORITY / PARTIAL_PROFILE appear when no
 * encounter authority exists. Integer only, no allocation after init.
 */
import { World } from "../world";
import {
  StreetPassStore, SP_NONE, SP_NO_AUTHORITY, SP_PARTIAL_PROFILE,
  SP_HISTOGRAM_BUCKETS
} from "./store";
import { AvatarReadout, refusalText, AsciiRun } from "./avatar";
export { AsciiRun } from "./avatar";

export const CHART_ROWS: i32 = 6;
export const ROW_NOW_PLAYING: i32 = 0;
export const ROW_GENRE_0: i32 = 1;
export const ROW_GENRE_1: i32 = 2;
export const ROW_GENRE_2: i32 = 3;
export const ROW_HISTOGRAM: i32 = 4;
export const ROW_LAST_SEEN: i32 = 5;

export class ChartModel {
  readonly rowValue: StaticArray<i32>;
  authority: u8 = SP_NO_AUTHORITY;
  peakBucket: i32 = 0;
  peakCount: u16 = 0;
  lastSeenTicks: u32 = 0;
  encounterCount: u16 = 0;

  constructor() {
    this.rowValue = new StaticArray<i32>(CHART_ROWS);
    for (let i = 0; i < CHART_ROWS; i++) this.rowValue[i] = 0;
  }

  /** Re-derive all six rows from this tick's confirmed facts and AS-only
   * summary; nothing is cached between presents. */
  read(world: World, store: StreetPassStore, avatar: AvatarReadout): void {
    for (let i = 0; i < CHART_ROWS; i++) this.rowValue[i] = 0;
    this.peakBucket = 0;
    this.peakCount = 0;
    this.lastSeenTicks = store.lastSeenTicks;
    this.encounterCount = store.encounterCount;

    /* Row 0: confirmed local listening authority (state_host 70..72, 73/74). */
    if (world.present && world.mediaStatus == 2 &&
        world.mediaReleaseId != 0 && world.mediaTrackNo != 0) {
      if (world.hostMediaDurMs > 0) {
        const pct: i32 = <i32>((world.hostMediaPosMs * 100) / <u32>world.hostMediaDurMs);
        this.rowValue[ROW_NOW_PLAYING] = pct > 100 ? 100 : 50 + (pct >> 1);
      } else {
        this.rowValue[ROW_NOW_PLAYING] = 100;
      }
    } else if (world.present && world.mediaStatus == 3) {
      this.rowValue[ROW_NOW_PLAYING] = 50;
    }

    /* Rows 1..3: consent-gated top genres (rank bars, never guessed). */
    for (let i = 0; i < 3; i++) {
      if (avatar.genreAt(i) != 0) this.rowValue[ROW_GENRE_0 + i] = 100 - i * 25;
    }

    /* Rows 4..5: encounter histogram peak and last-seen recency. */
    for (let i = 0; i < SP_HISTOGRAM_BUCKETS; i++) {
      const c: u16 = store.histogramAt(i);
      if (c > this.peakCount) {
        this.peakCount = c;
        this.peakBucket = i;
      }
    }
    if (this.peakCount > 0) {
      const scaled: i32 = <i32>this.peakCount * 20;
      this.rowValue[ROW_HISTOGRAM] = scaled > 100 ? 100 : scaled;
    }
    if (this.encounterCount > 0 && this.lastSeenTicks > 0) {
      this.rowValue[ROW_LAST_SEEN] = store.partial != 0 ? 50 : 100;
    }

    if (store.partial != 0) this.authority = SP_PARTIAL_PROFILE;
    else if (this.encounterCount == 0 && this.rowValue[ROW_NOW_PLAYING] == 0) {
      this.authority = SP_NO_AUTHORITY;
    } else this.authority = SP_NONE;
  }

  refusalText(): Uint8Array { return refusalText(this.authority); }
}
