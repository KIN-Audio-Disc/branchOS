"""PCM primitives shared by corpus ingest and augmentation.

Two functions, both of which exist because the obvious inline version is
silently wrong:

`to_int16` — `np.clip(...).astype(np.int16)` and never a bare `.astype`.
NumPy wraps on overflow rather than saturating, so a mixed stream that peaks
above full scale comes back with its loudest samples inverted in polarity. It
sounds like a buzz, it trains like a feature, and nothing raises.

`resample_to_16k` — resample *then* assert the rate, never the reverse. The
`assert sr == SAMPLE_RATE` in the corpus reader is the last thing standing
between a 48 kHz file and a frontend that will happily produce plausible
features shifted about 1.6 octaves up the mel scale.
"""

import numpy as np

from model.config import SAMPLE_RATE


def to_int16(x):
    """Saturating conversion to int16. The only sanctioned path."""
    return np.clip(x, -32768, 32767).astype(np.int16)


def resample_to_16k(pcm, sr):
    """Polyphase resample to SAMPLE_RATE. Returns int16.

    `resample_poly` works in float and rings slightly past the input peak on
    transients, so the result goes back through `to_int16` rather than a bare
    cast.
    """
    if sr == SAMPLE_RATE:
        return np.asarray(pcm, dtype=np.int16)
    from math import gcd

    from scipy.signal import resample_poly

    g = gcd(int(sr), SAMPLE_RATE)
    up, down = SAMPLE_RATE // g, int(sr) // g
    return to_int16(resample_poly(np.asarray(pcm, dtype=np.float64), up, down))


def rms(x):
    """Root mean square in float, on whatever dtype comes in."""
    a = np.asarray(x, dtype=np.float64)
    return float(np.sqrt(np.mean(a * a))) if a.size else 0.0
