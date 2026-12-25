/* avatar.ts — the consent-gated Avatar readout derived from confirmed facts.
 *
 * Owns: the derived display model for HOME's avatar. Reads the host's label
 * BYTES through World (world.bytes/labelAt/labelLen, zero copy), the confirmed
 * state_host media model, and the one AS-only StreetPass profile store. Every
 * poster field is gated by its consent bit; birthday and region default OFF.
 * Does not own: a second profile DB, a codec, or a PaWr claim.
 */
import { World } from "../world";
import {
  StreetPassStore, SP_NONE, SP_NO_AUTHORITY, SP_PARTIAL_PROFILE,
  SP_CONSENT_USERNAME, SP_CONSENT_NOW_PLAYING, SP_CONSENT_TOP_GENRES,
  SP_CONSENT_BIRTHDAY, SP_CONSENT_REGION
} from "./store";

/* Named refusal runs, built once at module init; a page never invents text. */
export const NO_AUTHORITY_TEXT: Uint8Array =
  Uint8Array.wrap(String.UTF8.encode("NO_AUTHORITY"));
export const PARTIAL_PROFILE_TEXT: Uint8Array =
  Uint8Array.wrap(String.UTF8.encode("PARTIAL_PROFILE"));
export const PAWR_UNSUPPORTED_TEXT: Uint8Array =
  Uint8Array.wrap(String.UTF8.encode("PAWR_TRANSPORT_UNSUPPORTED"));

export function refusalText(code: u8): Uint8Array {
  if (code == SP_PARTIAL_PROFILE) return PARTIAL_PROFILE_TEXT;
  if (code == 2) return PAWR_UNSUPPORTED_TEXT;
  return NO_AUTHORITY_TEXT;
}

/** One fixed ASCII scratch for page painters: digits only, no String.UTF8
 * encoding during a draw (which would allocate). */
export class AsciiRun {
  readonly bytes: Uint8Array;
  len: i32 = 0;
  constructor(cap: i32 = 24) { this.bytes = new Uint8Array(cap); }
  clear(): void { this.len = 0; }
  putChar(c: i32): void {
    if (this.len < this.bytes.length) {
      this.bytes[this.len] = <u8>c;
      this.len += 1;
    }
  }
  putUint(v: u32): void {
    let n: u32 = v;
    let at: i32 = this.len;
    let digits: i32 = 0;
    if (n == 0) this.putChar(48);
    while (n > 0 && this.len + digits < this.bytes.length) {
      this.bytes[this.len + digits] = <u8>(48 + (n % 10));
      n /= 10;
      digits += 1;
    }
    let lo: i32 = at;
    let hi: i32 = at + digits - 1;
    while (lo < hi) {
      const tmp: u8 = this.bytes[lo];
      this.bytes[lo] = this.bytes[hi];
      this.bytes[hi] = tmp;
      lo += 1;
      hi -= 1;
    }
    this.len += digits;
  }
}

export class AvatarReadout {
  /* Username stays a zero-copy span inside World's host-written bytes. */
  usernameAt: i32 = 0;
  usernameLen: i32 = 0;
  nowPlaying: bool = false;
  releaseId: u32 = 0;
  trackNo: u16 = 0;
  consent: u8 = 0;
  genre0: u8 = 0;
  genre1: u8 = 0;
  genre2: u8 = 0;
  region: u16 = 0;
  birthdayMm: u8 = 0;
  birthdayDd: u8 = 0;
  authority: u8 = SP_NO_AUTHORITY;
  partial: bool = false;

  /** Re-derive every field from the confirmed facts of THIS tick. An absent
   * lane leaves no last tick's consent or username span behind. */
  read(world: World, store: StreetPassStore): void {
    this.consent = world.present ? <u8>(store.consent & 31) : 0;
    this.partial = world.present && store.partial != 0;
    this.usernameAt = 0;
    this.usernameLen = 0;
    if (world.present && (this.consent & SP_CONSENT_USERNAME) != 0 &&
        world.labelAt > 0 && world.labelLen > 0) {
      this.usernameAt = world.labelAt;
      this.usernameLen = world.labelLen;
    }
    /* Now playing is a confirmed host fact (state_host ids 70..72), never a
     * guessed pair: status 2 is playing and both ids must be non-zero. */
    this.nowPlaying = world.present && (this.consent & SP_CONSENT_NOW_PLAYING) != 0 &&
      world.mediaStatus == 2 && world.mediaReleaseId != 0 && world.mediaTrackNo != 0;
    this.releaseId = this.nowPlaying ? world.mediaReleaseId : 0;
    this.trackNo = this.nowPlaying ? world.mediaTrackNo : 0;

    const genresOn: bool = (this.consent & SP_CONSENT_TOP_GENRES) != 0;
    this.genre0 = genresOn ? store.genre0 : 0;
    this.genre1 = genresOn ? store.genre1 : 0;
    this.genre2 = genresOn ? store.genre2 : 0;
    this.region = (this.consent & SP_CONSENT_REGION) != 0 ? store.region : 0;
    const birthdayOn: bool = (this.consent & SP_CONSENT_BIRTHDAY) != 0;
    this.birthdayMm = birthdayOn ? store.birthdayMm : 0;
    this.birthdayDd = birthdayOn ? store.birthdayDd : 0;

    if (this.partial) this.authority = SP_PARTIAL_PROFILE;
    else if (!world.present || this.consent == 0) this.authority = SP_NO_AUTHORITY;
    else this.authority = SP_NONE;
  }

  genreAt(i: i32): u8 {
    if (i == 0) return this.genre0;
    if (i == 1) return this.genre1;
    if (i == 2) return this.genre2;
    return 0;
  }

  /** Five consent indicator cells: username, nowPlaying, genres, birthday,
   * region. A cell is lit only when its consent bit AND its value are present. */
  cellOn(i: i32): bool {
    if (i == 0) return this.usernameLen > 0;
    if (i == 1) return this.nowPlaying;
    if (i == 2) return this.genre0 != 0 || this.genre1 != 0 || this.genre2 != 0;
    if (i == 3) return this.birthdayMm != 0 && this.birthdayDd != 0;
    if (i == 4) return this.region != 0;
    return false;
  }
}
