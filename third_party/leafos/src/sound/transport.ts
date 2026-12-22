/* sound/transport.ts — the pure leafOS transport machine (Shape A).
 *
 * leafOS owns the LOGIC: status, the canonical pair, duration, position and the
 * named refusal. The host owns the audible player, decoding and the audio
 * facts; it feeds facts in through reportDuration/reportPosition/reportEnded/
 * reportError and receives intents through its doors. Nothing here decodes
 * audio, reads a clock, allocates after init or uses a float: ticks and times
 * are integers injected by the caller.
 *
 * The transition table is the KIN Connect PLAYBACK.md table in AS form. An
 * illegal edge is a NO-OP that leaves every transport fact untouched and is
 * not an error. Caller bugs and unplayable tracks are NAMED refusals matching
 * the wire media_refusal enum (state_host id 79):
 *   0 none, 1 NO_AUTHORITY, 2 UNKNOWN_TIME, 3 NO_DESCRIPTOR,
 *   4 UNPROVISIONED_AUDIO, 5 QUEUE_END, 6 NO_QUEUE, 7 UNSUPPORTED_FORMAT,
 *   8 BAD_ARGUMENT.
 * PLAYSBACK_NO_LOCAL_FILE has no separate wire code: it is NO_AUTHORITY (1).
 *
 * Invariants: duration -1 is genuinely unknown and is NEVER coerced to 0;
 * 0 <= positionMs <= durationMs when the duration is known; ended implies a
 * known duration and positionMs == durationMs; idle implies no pair, no
 * position and an unknown duration; unavailable implies position 0, duration
 * unknown and a non-zero refusal.
 */

/* Wire media_status enum (state_host id 70). */
export const TRANSPORT_IDLE: u8 = 0;
export const TRANSPORT_LOADING: u8 = 1;
export const TRANSPORT_PLAYING: u8 = 2;
export const TRANSPORT_PAUSED: u8 = 3;
export const TRANSPORT_ENDED: u8 = 4;
export const TRANSPORT_UNAVAILABLE: u8 = 5;

/* Wire media_refusal enum (state_host id 79). */
export const REFUSAL_NONE: u8 = 0;
export const REFUSAL_NO_AUTHORITY: u8 = 1;
export const REFUSAL_UNKNOWN_TIME: u8 = 2;
export const REFUSAL_NO_DESCRIPTOR: u8 = 3;
export const REFUSAL_UNPROVISIONED_AUDIO: u8 = 4;
export const REFUSAL_QUEUE_END: u8 = 5;
export const REFUSAL_NO_QUEUE: u8 = 6;
export const REFUSAL_UNSUPPORTED_FORMAT: u8 = 7;
export const REFUSAL_BAD_ARGUMENT: u8 = 8;

/* The KIN Connect PLAYBACK_NO_LOCAL_FILE equivalent on the leafOS wire. */
export const PLAYBACK_NO_LOCAL_FILE: u8 = REFUSAL_NO_AUTHORITY;

/* Sources and audio facts. Only SOURCE_LOCAL can play inside leafOS. */
export const SOURCE_LOCAL: u8 = 0;
export const SOURCE_NON_LOCAL: u8 = 1;
/* Host audio asset ids: -1 no descriptor, 0 descriptor present but bytes not
 * provisioned, any other value the content-addressed pica asset id. */
export const AUDIO_ASSET_NONE: i32 = -1;
export const AUDIO_ASSET_UNPROVISIONED: i32 = 0;
/* Wire media_codec enum (state_host id 81). 0 = not stated, 1..7 known codecs. */
export const CODEC_NONE: u8 = 0;
export const CODEC_MP3: u8 = 1;
export const CODEC_WAV: u8 = 2;
export const CODEC_FLAC: u8 = 3;
export const CODEC_AAC: u8 = 4;
export const CODEC_OPUS: u8 = 5;
export const CODEC_VORBIS: u8 = 6;
export const CODEC_ALAC: u8 = 7;

/* -1 is UNKNOWN across every time fact; it is never rounded to 0. */
export const UNKNOWN_TIME_MS: i32 = -1;

/* The command-surface constants the pages name instead of typing literals.
 * SEEK_STEP is the core's normalised seek-axis step (0..255 units); the
 * crossfade row steps by CROSSFADE_STEP registry units and each unit is
 * CROSSFADE_FADE_MS_PER_UNIT of ping-pong fade. */
export const SEEK_STEP: i32 = 32;
export const CROSSFADE_STEP: i32 = 5;
export const CROSSFADE_FADE_MS_PER_UNIT: i32 = 100;

export class TransportState {
  status: u8 = TRANSPORT_IDLE;
  positionMs: i32 = 0;
  durationMs: i32 = UNKNOWN_TIME_MS;
  releaseId: u32 = 0;
  trackNo: u16 = 0;
  refusal: u8 = REFUSAL_NONE;

  reset(): void {
    this.status = TRANSPORT_IDLE;
    this.positionMs = 0;
    this.durationMs = UNKNOWN_TIME_MS;
    this.releaseId = 0;
    this.trackNo = 0;
    this.refusal = REFUSAL_NONE;
  }

  private refuse(code: u8): i32 {
    this.refusal = code;
    return <i32>code;
  }

  /* Record a track that cannot be played: no clock may be claimed for it. */
  private unavailablePair(releaseId: u32, trackNo: u16, code: u8): i32 {
    this.status = TRANSPORT_UNAVAILABLE;
    this.positionMs = 0;
    this.durationMs = UNKNOWN_TIME_MS;
    this.releaseId = releaseId;
    this.trackNo = trackNo;
    this.refusal = code;
    return <i32>code;
  }

  /* Load a canonical (release_id, track_no) pair from the given source with
   * the host's audio facts. A local, provisioned, supported track enters
   * loading; every unplayable case enters unavailable with its named refusal.
   * Validates the caller's arguments before touching any fact. */
  loadTrack(releaseId: u32, trackNo: u16, durationMs: i32, source: u8,
            audioAsset: i32, codec: u8): i32 {
    if (releaseId == 0 || trackNo == 0) return this.refuse(REFUSAL_BAD_ARGUMENT);
    if (durationMs != UNKNOWN_TIME_MS && durationMs <= 0)
      return this.refuse(REFUSAL_BAD_ARGUMENT);
    if (source != SOURCE_LOCAL)
      return this.unavailablePair(releaseId, trackNo, PLAYBACK_NO_LOCAL_FILE);
    if (audioAsset == AUDIO_ASSET_NONE)
      return this.unavailablePair(releaseId, trackNo, REFUSAL_NO_DESCRIPTOR);
    if (audioAsset == AUDIO_ASSET_UNPROVISIONED)
      return this.unavailablePair(releaseId, trackNo, REFUSAL_UNPROVISIONED_AUDIO);
    if (codec > CODEC_ALAC)
      return this.unavailablePair(releaseId, trackNo, REFUSAL_UNSUPPORTED_FORMAT);
    this.status = TRANSPORT_LOADING;
    this.positionMs = 0;
    this.durationMs = durationMs;
    this.releaseId = releaseId;
    this.trackNo = trackNo;
    this.refusal = REFUSAL_NONE;
    return <i32>REFUSAL_NONE;
  }

  /* Adopt a track the host's authority already accepted (Albatross.load): the
   * pair and duration are known facts, the asset/format facts are not stated
   * here. Same validation and defaults as a local load. */
  adoptAuthorityLoad(releaseId: u32, trackNo: u16, durationMs: i32): i32 {
    if (releaseId == 0 || trackNo == 0) return this.refuse(REFUSAL_BAD_ARGUMENT);
    if (durationMs != UNKNOWN_TIME_MS && durationMs <= 0)
      return this.refuse(REFUSAL_BAD_ARGUMENT);
    this.status = TRANSPORT_LOADING;
    this.positionMs = 0;
    this.durationMs = durationMs;
    this.releaseId = releaseId;
    this.trackNo = trackNo;
    this.refusal = REFUSAL_NONE;
    return <i32>REFUSAL_NONE;
  }

  /* loading/paused -> playing; ended restarts at 0; everything else no-op. */
  play(): i32 {
    if (this.status == TRANSPORT_LOADING || this.status == TRANSPORT_PAUSED) {
      this.status = TRANSPORT_PLAYING;
      this.refusal = REFUSAL_NONE;
    } else if (this.status == TRANSPORT_ENDED) {
      this.status = TRANSPORT_PLAYING;
      this.positionMs = 0;
      this.refusal = REFUSAL_NONE;
    }
    return <i32>REFUSAL_NONE;
  }

  /* playing -> paused; every other status is a no-op. */
  pause(): i32 {
    if (this.status == TRANSPORT_PLAYING) {
      this.status = TRANSPORT_PAUSED;
      this.refusal = REFUSAL_NONE;
    }
    return <i32>REFUSAL_NONE;
  }

  /* Any non-idle status returns to idle; stop clears pair, position, duration
   * and any stale refusal, exactly like the initial transport. */
  stop(): i32 {
    if (this.status == TRANSPORT_IDLE) return <i32>REFUSAL_NONE;
    this.reset();
    return <i32>REFUSAL_NONE;
  }

  /* Advance by an injected delta. Only playing moves; a known duration caps
   * the position at the end and enters ended; an unknown duration bounds
   * nothing and the status stays playing. */
  tick(deltaMs: i32): i32 {
    if (deltaMs < 0) return this.refuse(REFUSAL_BAD_ARGUMENT);
    if (this.status != TRANSPORT_PLAYING) return <i32>REFUSAL_NONE;
    if (this.durationMs >= 0) {
      const room: i32 = this.durationMs - this.positionMs;
      if (deltaMs >= room) {
        this.positionMs = this.durationMs;
        this.status = TRANSPORT_ENDED;
        this.refusal = REFUSAL_NONE;
        return <i32>REFUSAL_NONE;
      }
    }
    this.positionMs += deltaMs;
    this.refusal = REFUSAL_NONE;
    return <i32>REFUSAL_NONE;
  }

  /* Move within the loaded track. loading and ended seeking below the end land
   * paused; reaching a known duration lands ended; an unknown duration accepts
   * any non-negative position; idle/unavailable have nothing to move. */
  seek(positionMs: i32): i32 {
    if (positionMs < 0) return this.refuse(REFUSAL_BAD_ARGUMENT);
    if (this.status == TRANSPORT_IDLE || this.status == TRANSPORT_UNAVAILABLE)
      return <i32>REFUSAL_NONE;
    if (this.durationMs >= 0) {
      const pos: i32 = positionMs < this.durationMs ? positionMs : this.durationMs;
      if (pos >= this.durationMs) {
        this.positionMs = this.durationMs;
        this.status = TRANSPORT_ENDED;
        this.refusal = REFUSAL_NONE;
        return <i32>REFUSAL_NONE;
      }
      this.positionMs = pos;
      if (this.status == TRANSPORT_LOADING || this.status == TRANSPORT_ENDED)
        this.status = TRANSPORT_PAUSED;
      this.refusal = REFUSAL_NONE;
      return <i32>REFUSAL_NONE;
    }
    this.positionMs = positionMs;
    if (this.status == TRANSPORT_LOADING || this.status == TRANSPORT_ENDED)
      this.status = TRANSPORT_PAUSED;
    this.refusal = REFUSAL_NONE;
    return <i32>REFUSAL_NONE;
  }

  /* Record a measured duration. UNKNOWN_TIME_MS (-1) records "genuinely
   * unknown"; 0 and every other negative are refused, never coerced. A
   * shorter duration clamps the position and leaves an ended track honest
   * (paused when the position is now below the end). */
  reportDuration(durationMs: i32): i32 {
    if (durationMs == 0 || durationMs < UNKNOWN_TIME_MS)
      return this.refuse(REFUSAL_BAD_ARGUMENT);
    if (this.status == TRANSPORT_IDLE || this.status == TRANSPORT_UNAVAILABLE)
      return <i32>REFUSAL_NONE;
    if (durationMs == UNKNOWN_TIME_MS) {
      if (this.status == TRANSPORT_ENDED) return this.refuse(REFUSAL_UNKNOWN_TIME);
      this.durationMs = UNKNOWN_TIME_MS;
      this.refusal = REFUSAL_NONE;
      return <i32>REFUSAL_NONE;
    }
    const pos: i32 = this.positionMs > durationMs ? durationMs : this.positionMs;
    this.positionMs = pos;
    this.durationMs = durationMs;
    if (this.status == TRANSPORT_ENDED && pos < durationMs) {
      this.status = TRANSPORT_PAUSED;
    } else if (this.status == TRANSPORT_PLAYING && pos >= durationMs) {
      this.positionMs = durationMs;
      this.status = TRANSPORT_ENDED;
    }
    this.refusal = REFUSAL_NONE;
    return <i32>REFUSAL_NONE;
  }

  /* Adopt the audible player's position fact. An UNKNOWN position (-1) is a
   * named refusal, never a zero. With a known duration the position is
   * clamped and reaching the end enters ended. */
  reportPosition(positionMs: i32): i32 {
    if (positionMs == UNKNOWN_TIME_MS) return this.refuse(REFUSAL_UNKNOWN_TIME);
    if (positionMs < 0) return this.refuse(REFUSAL_BAD_ARGUMENT);
    if (this.status == TRANSPORT_IDLE || this.status == TRANSPORT_UNAVAILABLE)
      return <i32>REFUSAL_NONE;
    if (this.durationMs >= 0) {
      if (positionMs >= this.durationMs) {
        this.positionMs = this.durationMs;
        this.status = TRANSPORT_ENDED;
        this.refusal = REFUSAL_NONE;
        return <i32>REFUSAL_NONE;
      }
    }
    this.positionMs = positionMs;
    if (this.status == TRANSPORT_ENDED) this.status = TRANSPORT_PAUSED;
    this.refusal = REFUSAL_NONE;
    return <i32>REFUSAL_NONE;
  }

  /* The host says the track is over. Without a measured duration that claim
   * contradicts "ended implies position == duration", so it is refused by name
   * and no fact moves. */
  reportEnded(): i32 {
    if (this.status == TRANSPORT_IDLE || this.status == TRANSPORT_UNAVAILABLE)
      return <i32>REFUSAL_NONE;
    if (this.durationMs < 0) return this.refuse(REFUSAL_UNKNOWN_TIME);
    this.positionMs = this.durationMs;
    this.status = TRANSPORT_ENDED;
    this.refusal = REFUSAL_NONE;
    return <i32>REFUSAL_NONE;
  }

  /* The host reports a playable error by its named refusal code. */
  reportError(code: u8): i32 {
    if (code == REFUSAL_NONE || code > REFUSAL_BAD_ARGUMENT)
      return this.refuse(REFUSAL_BAD_ARGUMENT);
    this.status = TRANSPORT_UNAVAILABLE;
    this.positionMs = 0;
    this.durationMs = UNKNOWN_TIME_MS;
    this.refusal = code;
    return <i32>code;
  }

  /* Record a named refusal without moving the loaded track (for example a
   * host load door that refused). */
  recordRefusal(code: u8): i32 {
    if (code == REFUSAL_NONE || code > REFUSAL_BAD_ARGUMENT)
      return this.refuse(REFUSAL_BAD_ARGUMENT);
    this.refusal = code;
    return <i32>code;
  }

  /* Feed the host control door's answer: 1 playing, 0 not playing, negative
   * NO_AUTHORITY. An idle/unavailable transport cannot be claimed playing. */
  reportHostPlaying(playingBit: i32): i32 {
    if (playingBit < 0) return this.refuse(REFUSAL_NO_AUTHORITY);
    if (this.status == TRANSPORT_IDLE || this.status == TRANSPORT_UNAVAILABLE)
      return <i32>REFUSAL_NONE;
    if (playingBit != 0) {
      if (this.status == TRANSPORT_LOADING || this.status == TRANSPORT_PAUSED) {
        this.status = TRANSPORT_PLAYING;
      } else if (this.status == TRANSPORT_ENDED) {
        this.status = TRANSPORT_PLAYING;
        this.positionMs = 0;
      }
      this.refusal = REFUSAL_NONE;
    } else if (this.status == TRANSPORT_PLAYING) {
      this.status = TRANSPORT_PAUSED;
      this.refusal = REFUSAL_NONE;
    }
    return <i32>REFUSAL_NONE;
  }

  /* What the page may claim: playing only from the playing status. */
  isPlaying(): bool { return this.status == TRANSPORT_PLAYING; }

  /* The invariant helper the tests and the store both read: true when the
   * tuple obeys every rule this machine promises. */
  valid(): bool {
    if (this.status == TRANSPORT_IDLE)
      return this.releaseId == 0 && this.trackNo == 0 &&
             this.positionMs == 0 && this.durationMs == UNKNOWN_TIME_MS;
    if (this.status > TRANSPORT_UNAVAILABLE) return false;
    if (this.positionMs < 0) return false;
    if (this.durationMs >= 0 && this.positionMs > this.durationMs) return false;
    if (this.status == TRANSPORT_ENDED)
      return this.durationMs >= 0 && this.positionMs == this.durationMs;
    if (this.status == TRANSPORT_UNAVAILABLE)
      return this.positionMs == 0 && this.durationMs == UNKNOWN_TIME_MS &&
             this.refusal != REFUSAL_NONE;
    return true;
  }
}

/* ONE transport machine for the guest. Pages reach it through Device and
 * Albatross; the store publishes its fields through world_author. */
export const TRANSPORT: TransportState = new TransportState();
