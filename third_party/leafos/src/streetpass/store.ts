/* store.ts — AS-only StreetPass profile and encounter summary (Phase 1).
 *
 * Owns: one local owner's consent-gated avatar facts and a bounded,
 * deduplicated receiver-side encounter SUMMARY (counts, histogram, last seen).
 * Does not own: a second profile DB, a history/event log, the pinned TLV wire
 * record, or any PaWr RF claim. No field here has a state_host/state_core id,
 * no TLV triple, no import and no opcode; the installed controller has no PaWr
 * (PAWR_TRANSPORT_UNSUPPORTED = 2), so every on-device tap is an INTENT only.
 *
 * Deterministic and integer-only (§2): fixed tables allocated once, no heap
 * after init, no clock, no RNG. The summary is DERIVED from confirmed host
 * facts / AS-only encounter reports, never a second listening history store.
 */

export const SP_NONE: u8 = 0;
export const SP_NO_AUTHORITY: u8 = 1;
export const SP_PAWR_TRANSPORT_UNSUPPORTED: u8 = 2;
export const SP_CONSENT_REQUIRED: u8 = 3;
export const SP_MALFORMED_PACKET: u8 = 4;
export const SP_STORE_FULL: u8 = 5;
export const SP_PARTIAL_PROFILE: u8 = 6;
export const SP_REPLAY_REJECTED: u8 = 7;
export const SP_BAD_ARGUMENT: u8 = 8;

/* kin-streetpass/1 flags: birthday and region default OFF (0). */
export const SP_CONSENT_USERNAME: u8 = 1;
export const SP_CONSENT_NOW_PLAYING: u8 = 2;
export const SP_CONSENT_TOP_GENRES: u8 = 4;
export const SP_CONSENT_BIRTHDAY: u8 = 8;
export const SP_CONSENT_REGION: u8 = 16;
export const SP_CONSENT_ALL: u8 = 31;

export const SP_TRANSPORT_PAWR: u8 = 1;
export const SP_TRANSPORT_ADV_LITE: u8 = 2;
export const SP_TRANSPORT_OFFLINE_FILE: u8 = 3;

export const SP_PEER_CAP: i32 = 8;
export const SP_HISTOGRAM_BUCKETS: i32 = 6;
export const SP_TOP_GENRES: i32 = 3;

function bucketOf(genre: u8): i32 {
  if (genre == 0) return -1;
  return <i32>((genre - 1) % <u8>SP_HISTOGRAM_BUCKETS);
}

export class StreetPassStore {
  /* The one local owner's profile facts, all gated by consent bits. */
  consent: u8 = 0;
  genre0: u8 = 0;
  genre1: u8 = 0;
  genre2: u8 = 0;
  region: u16 = 0;
  birthdayMm: u8 = 0;
  birthdayDd: u8 = 0;

  /* Receiver-side derived summary, never a raw event log. */
  encounterCount: u16 = 0;
  lastSeenTicks: u32 = 0;
  partial: u8 = 0;
  intentRefusal: u8 = SP_NONE;
  readonly histogram: StaticArray<u16>;

  /* Bounded dedupe table keyed by (pubkey_hash[8], avatar_digest[8], transport).
   * The 8-byte hashes are split into little-endian u32 halves; no string key,
   * no allocation and no global account id. */
  readonly pubLo: StaticArray<u32>;
  readonly pubHi: StaticArray<u32>;
  readonly digLo: StaticArray<u32>;
  readonly digHi: StaticArray<u32>;
  readonly peerTransport: StaticArray<u8>;
  readonly peerSeenAt: StaticArray<u32>;
  readonly peerConsent: StaticArray<u8>;
  peerCount: u8 = 0;

  constructor() {
    this.histogram = new StaticArray<u16>(SP_HISTOGRAM_BUCKETS);
    this.pubLo = new StaticArray<u32>(SP_PEER_CAP);
    this.pubHi = new StaticArray<u32>(SP_PEER_CAP);
    this.digLo = new StaticArray<u32>(SP_PEER_CAP);
    this.digHi = new StaticArray<u32>(SP_PEER_CAP);
    this.peerTransport = new StaticArray<u8>(SP_PEER_CAP);
    this.peerSeenAt = new StaticArray<u32>(SP_PEER_CAP);
    this.peerConsent = new StaticArray<u8>(SP_PEER_CAP);
    this.reset();
  }

  /** Restore every documented default so no last tick's fact survives reset. */
  reset(): void {
    this.consent = 0;
    this.genre0 = 0;
    this.genre1 = 0;
    this.genre2 = 0;
    this.region = 0;
    this.birthdayMm = 0;
    this.birthdayDd = 0;
    this.encounterCount = 0;
    this.lastSeenTicks = 0;
    this.partial = 0;
    this.intentRefusal = SP_NONE;
    this.peerCount = 0;
    for (let i = 0; i < SP_HISTOGRAM_BUCKETS; i++) this.histogram[i] = 0;
    for (let i = 0; i < SP_PEER_CAP; i++) {
      this.pubLo[i] = 0;
      this.pubHi[i] = 0;
      this.digLo[i] = 0;
      this.digHi[i] = 0;
      this.peerTransport[i] = 0;
      this.peerSeenAt[i] = 0;
      this.peerConsent[i] = 0;
    }
  }

  /** Set the local owner's AS-only avatar facts. Birthday and region default
   * OFF: a zero value clears its consent bit even if a caller asks to enable
   * it. Returns SP_BAD_ARGUMENT on invalid consent; no partial write. */
  setAvatar(consent: u8, g0: u8, g1: u8, g2: u8,
            region: u16, mm: u8, dd: u8): u8 {
    if (consent > SP_CONSENT_ALL) return SP_BAD_ARGUMENT;
    if (mm > 12 || dd > 31) return SP_BAD_ARGUMENT;
    let bits: u8 = consent;
    if (region == 0) bits &= ~SP_CONSENT_REGION;
    if (mm == 0 || dd == 0) bits &= ~SP_CONSENT_BIRTHDAY;
    this.consent = bits;
    this.genre0 = g0;
    this.genre1 = g1;
    this.genre2 = g2;
    this.region = region;
    this.birthdayMm = mm;
    this.birthdayDd = dd;
    return SP_NONE;
  }

  /** A @gift tap emits an encounter INTENT only. The installed controller has
   * no PaWr, so no RF is claimed and no encounter is recorded here. */
  encounterIntent(): u8 {
    this.intentRefusal = SP_PAWR_TRANSPORT_UNSUPPORTED;
    return SP_PAWR_TRANSPORT_UNSUPPORTED;
  }

  /** Adopt one receiver-side encounter summary report. Dedupe by
   * (pubkey_hash, avatar_digest, transport), keeping the latest seen_at_ticks
   * and the highest-consent version. Legacy adv lite (2) is chunk 0 only and
   * names PARTIAL_PROFILE. A repeated or older tuple is REPLAY_REJECTED. */
  recordEncounter(pubLo: u32, pubHi: u32, digLo: u32, digHi: u32,
                  seenAtTicks: u32, transport: u8, consent: u8,
                  chartGenre: u8): u8 {
    if (transport < SP_TRANSPORT_PAWR || transport > SP_TRANSPORT_OFFLINE_FILE) {
      return SP_BAD_ARGUMENT;
    }
    if (consent > SP_CONSENT_ALL) return SP_BAD_ARGUMENT;
    const bucket: i32 = bucketOf(chartGenre);
    if (bucket < 0) return SP_BAD_ARGUMENT;

    let slot: i32 = -1;
    for (let i = 0; i < <i32>this.peerCount; i++) {
      if (this.pubLo[i] == pubLo && this.pubHi[i] == pubHi &&
          this.digLo[i] == digLo && this.digHi[i] == digHi &&
          this.peerTransport[i] == transport) {
        slot = i;
        break;
      }
    }
    if (slot >= 0) {
      if (seenAtTicks <= this.peerSeenAt[slot]) return SP_REPLAY_REJECTED;
      /* Keep the highest-consent version of the retained peer tuple. */
      if (consent >= this.peerConsent[slot]) this.peerConsent[slot] = consent;
      this.peerSeenAt[slot] = seenAtTicks;
    } else {
      if (<i32>this.peerCount >= SP_PEER_CAP) return SP_STORE_FULL;
      slot = <i32>this.peerCount;
      this.peerCount += 1;
      this.pubLo[slot] = pubLo;
      this.pubHi[slot] = pubHi;
      this.digLo[slot] = digLo;
      this.digHi[slot] = digHi;
      this.peerTransport[slot] = transport;
      this.peerSeenAt[slot] = seenAtTicks;
      this.peerConsent[slot] = consent;
      this.encounterCount += 1;
    }
    if (transport == SP_TRANSPORT_ADV_LITE || consent == 0) this.partial = 1;
    if (seenAtTicks > this.lastSeenTicks) this.lastSeenTicks = seenAtTicks;
    this.histogram[bucket] += 1;
    return SP_NONE;
  }

  /** Named authority of the derived encounter summary. */
  authority(): u8 {
    if (this.encounterCount == 0) return SP_NO_AUTHORITY;
    if (this.partial != 0) return SP_PARTIAL_PROFILE;
    return SP_NONE;
  }

  genreAt(i: i32): u8 {
    if (i == 0) return this.genre0;
    if (i == 1) return this.genre1;
    if (i == 2) return this.genre2;
    return 0;
  }
  histogramAt(i: i32): u16 {
    return i >= 0 && i < SP_HISTOGRAM_BUCKETS ? this.histogram[i] : 0;
  }
}

const ONE_STORE: StreetPassStore = new StreetPassStore();

/** The ONE AS-only StreetPass profile/summary store. */
export function streetpassStore(): StreetPassStore { return ONE_STORE; }
