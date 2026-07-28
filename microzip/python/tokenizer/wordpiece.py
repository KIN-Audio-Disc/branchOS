"""Wordpiece vocabulary and token bigram, trained on real transcripts (§7.1).

    from tokenizer.wordpiece import train_vocab, encode

`tokenizer/build.py` emits whatever this produces; the C decoder does not
change. Two properties matter and both are enforced here:

  * **Every spelling is representable.** All single characters go in before any
    merge does, so truncating the vocabulary can never make a word
    un-encodable -- that is what makes a custom user word a lexicon insert
    rather than a retrain (§7.3).
  * **Piece text is literal.** A leading space marks a word start
    (SentencePiece style, written as a real ' '), so the decoder concatenates
    piece strings and gets a transcript. No '##' convention for the firmware
    to interpret.
"""

import collections
import json
import os
import re

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
VOCAB_PATH = os.path.join(HERE, "vocab.json")

SPECIALS = ["<blank>", "<bon>", "<eon>", "<unk>", "<hes>"]
BLANK, BON, EON, UNK, HES = 0, 1, 2, 3, 4
NON_EMITTING = {BLANK, BON, EON, UNK, HES}

_WORD_RE = re.compile(r"[a-z']+")
_NUM_RE = re.compile(r"\d+(?:\.\d+)?(?:st|nd|rd|th)?")

_FILLERS = re.compile(r"\b(?:uh|um|erm|er|ah|mm|hm|hmm|mhm|huh)\b", re.IGNORECASE)

_ONES = ["zero", "one", "two", "three", "four", "five", "six", "seven", "eight", "nine",
         "ten", "eleven", "twelve", "thirteen", "fourteen", "fifteen", "sixteen",
         "seventeen", "eighteen", "nineteen"]
_TENS = ["", "", "twenty", "thirty", "forty", "fifty", "sixty", "seventy", "eighty", "ninety"]
_SCALES = [(1_000_000_000, "billion"), (1_000_000, "million"), (1_000, "thousand")]
_ORDINAL = {"one": "first", "two": "second", "three": "third", "five": "fifth",
            "eight": "eighth", "nine": "ninth", "twelve": "twelfth"}
_SYMBOLS = [("&", " and "), ("%", " percent "), ("+", " plus "), ("=", " equals "),
            ("@", " at ")]
# Currency sits *before* its number in text and *after* it in speech, so it
# cannot be a plain substitution: "$100" is "one hundred dollars", never
# "dollars one hundred".
_CURRENCY = {"$": "dollars", "£": "pounds", "€": "euros"}
_CURRENCY_RE = re.compile(r"([$£€])\s?(\d+(?:\.\d+)?)")


def spell_int(n):
    """Cardinal in words. Deterministic and offline -- no num2words dependency."""
    if n < 20:
        return _ONES[n]
    if n < 100:
        return _TENS[n // 10] + ("" if n % 10 == 0 else " " + _ONES[n % 10])
    if n < 1000:
        return _ONES[n // 100] + " hundred" + ("" if n % 100 == 0 else " " + spell_int(n % 100))
    for value, name in _SCALES:
        if n >= value:
            head = spell_int(n // value) + " " + name
            return head if n % value == 0 else head + " " + spell_int(n % value)
    return _ONES[0]


def _spell(match):
    """One numeric token -> words, covering ordinals, decimals and years."""
    tok = match.group(0)
    suffix = ""
    for end in ("st", "nd", "rd", "th"):
        if tok.endswith(end):
            tok, suffix = tok[: -len(end)], end
            break
    if "." in tok:
        whole, frac = tok.split(".", 1)
        return (spell_int(int(whole)) + " point "
                + " ".join(_ONES[int(d)] for d in frac))
    n = int(tok)
    if suffix:
        w = spell_int(n)
        last = w.rsplit(" ", 1)[-1]
        if last in _ORDINAL:
            return w[: -len(last)] + _ORDINAL[last]
        return w[:-1] + "ieth" if last.endswith("y") else w + "th"
    # Years read as pairs: 1985 -> "nineteen eighty five", but 2000-2009 do not
    # (nobody says "twenty zero five").
    if 1100 <= n <= 1999 or 2010 <= n <= 2099:
        return spell_int(n // 100) + " " + (
            "oh " + _ONES[n % 100] if 1 <= n % 100 <= 9 else
            "hundred" if n % 100 == 0 else spell_int(n % 100))
    return spell_int(n)


def normalize(text):
    """Lowercase lexical content only -- the acoustic model never sees case or
    punctuation (§7.5); formatting is deterministic post-processing.

    Numbers are **spelled out**. This is not cosmetic: LibriSpeech spells them,
    while Common Voice, AMI, GigaSpeech and every Whisper pseudo-label emit
    digits. Mixing the two conventions gives the model "25" and "twenty five"
    as targets for identical audio -- an irreducible error floor that never
    shows up in the loss curve. §7.5 already mandates the deterministic
    on-device formatter that turns them back into digits.
    """
    text = text.lower().replace("’", "'").replace("‘", "'")
    text = text.replace("—", " ").replace("–", " ").replace("-", " ")
    text = _CURRENCY_RE.sub(lambda m: f" {m.group(2)} {_CURRENCY[m.group(1)]} ", text)
    for symbol, word in _SYMBOLS:
        text = text.replace(symbol, word)
    text = _NUM_RE.sub(_spell, text)
    return " ".join(_WORD_RE.findall(text))


def _symbols(word):
    """A word as BPE symbols, with the word-initial space carried on symbol 0."""
    return [" " + word[0]] + list(word[1:])


def train_vocab(texts, vocab_size=384, min_count=2):
    counts = collections.Counter()
    for t in texts:
        counts.update(normalize(t).split())

    # The fallback alphabet is fixed, not corpus-derived. A letter that happens
    # not to occur inside a training word would otherwise be unrepresentable,
    # and a user's custom name would silently encode to <unk> -- which is the
    # one thing the lexicon-insert design must never do.
    alphabet = "abcdefghijklmnopqrstuvwxyz0123456789'"
    base = {c for c in alphabet} | {" " + c for c in alphabet}
    for word in counts:
        base.update(_symbols(word))
    base = sorted(base)

    # Characters first: the vocabulary stays complete no matter where the
    # merge list is cut off.
    pieces = list(SPECIALS) + base
    room = vocab_size - len(pieces)
    if room < 0:
        raise SystemExit(f"{len(base)} characters do not fit in vocab {vocab_size}")

    words = {w: _symbols(w) for w, n in counts.items() if n >= min_count}
    freq = {w: counts[w] for w in words}
    merges = []

    for _ in range(room):
        pairs = collections.Counter()
        for w, syms in words.items():
            f = freq[w]
            for i in range(len(syms) - 1):
                pairs[(syms[i], syms[i + 1])] += f
        if not pairs:
            break
        (a, b), n = pairs.most_common(1)[0]
        if n < min_count:
            break
        merged = a + b
        merges.append(merged)
        for w, syms in words.items():
            out, i = [], 0
            while i < len(syms):
                if i + 1 < len(syms) and syms[i] == a and syms[i + 1] == b:
                    out.append(merged)
                    i += 2
                else:
                    out.append(syms[i])
                    i += 1
            words[w] = out

    pieces += merges
    while len(pieces) < vocab_size:
        pieces.append(f"<reserved{len(pieces)}>")
    return pieces[:vocab_size]


class Tokenizer:
    """Greedy longest-match encoder. Deterministic, and the same routine the
    device runs when inserting a user word into the lexicon."""

    def __init__(self, pieces):
        self.pieces = pieces
        self.index = {p: i for i, p in enumerate(pieces)}
        self.max_len = max(len(p) for p in pieces)

    def encode_text(self, text):
        out = []
        text = _FILLERS.sub(" hes ", text)
        for word in normalize(text).split():
            if word == "hes":
                out.append(HES)
            else:
                out.extend(self.encode_word(word))
        return out

    def encode_word(self, word):
        s = " " + word
        out, i = [], 0
        while i < len(s):
            for j in range(min(len(s), i + self.max_len), i, -1):
                piece = s[i:j]
                if piece in self.index:
                    out.append(self.index[piece])
                    i = j
                    break
            else:
                out.append(UNK)
                i += 1
        return out

    def decode(self, ids):
        return "".join(self.pieces[i] for i in ids if i not in NON_EMITTING).strip()


def build_bigram_counts(tokenizer, texts, successors=6):
    """Real token bigram (§7.3): what actually follows what, int8 log scores."""
    n = len(tokenizer.pieces)
    counts = collections.defaultdict(collections.Counter)
    for t in texts:
        ids = tokenizer.encode_text(t)
        prev = BON
        for tok in ids:
            counts[prev][tok] += 1
            prev = tok
        counts[prev][EON] += 1

    idx = np.zeros((n, successors), dtype=np.uint16)
    score = np.full((n, successors), -8, dtype=np.int8)
    for t in range(n):
        top = counts[t].most_common(successors)
        if not top:
            continue
        total = sum(counts[t].values())
        for k, (tok, c) in enumerate(top):
            idx[t, k] = tok
            # int8 log-probability, scaled so a certain successor is ~+24 and
            # the floor meets the header's -6 backoff.
            lp = np.log(c / total)
            score[t, k] = int(np.clip(24 + 6 * lp, -8, 127))
    return idx, score


def vocab_hash(pieces):
    """Identity of a vocabulary, for pinning a dataset to a checkpoint.

    A model, its cached features and the generated `src/decoder/tokenizer.c`
    are only meaningful together. Comparing *lengths* -- which is all
    `asr_train.py` did -- passes happily when two different 384-piece
    vocabularies are swapped, and the model then decodes to fluent nonsense.
    """
    import hashlib

    return hashlib.sha256(json.dumps(list(pieces)).encode()).hexdigest()[:16]


def save(pieces, idx, score, path=VOCAB_PATH):
    with open(path, "w") as f:
        json.dump({"pieces": pieces,
                   "hash": vocab_hash(pieces),
                   "bigram_index": idx.tolist(),
                   "bigram_score": score.tolist()}, f)
    return path


def load(path=VOCAB_PATH):
    if not os.path.exists(path):
        return None
    with open(path) as f:
        return json.load(f)
