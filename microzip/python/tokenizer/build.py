"""Vocabulary and token bigram (§7.1, §7.3).

The real vocabulary is a unigram wordpiece model trained on normalized
note-style English. Until that corpus exists, this builds a structurally
correct stand-in with the properties §7.1 actually requires:

  * a complete set of fallback character pieces, so any spelling is
    representable (the thing a pure grapheme vocab gets right and a
    word-only vocab gets fatally wrong),
  * common whole words and suffixes,
  * apostrophe forms and digit fragments,
  * the four special tokens: blank, begin-of-note, end-of-note, unknown.

Swapping in a trained vocabulary means replacing `_pieces()` -- the emission,
the bigram format and the C decoder do not change.
"""

import os

import numpy as np

SPECIALS = ["<blank>", "<bon>", "<eon>", "<unk>"]

_COMMON = (
    "the be to of and a in that have i it for not on with he as you do at this but his by from "
    "they we say her she or an will my one all would there their what so up out if about who get "
    "which go me when make can like time no just him know take people into year your good some "
    "could them see other than then now look only come its over think also back after use two how "
    "our work first well way even new want because any these give day most us call need follow "
    "note meeting check send email today tomorrow morning next week month client patient order "
    "issue fix ship review update plan draft done todo remind number date time price total"
).split()

_SUFFIXES = [
    "##ing", "##ed", "##er", "##est", "##ly", "##s", "##es", "##tion", "##ment", "##ness",
    "##able", "##ive", "##al", "##ic", "##ous", "##ful", "##less", "##ity", "##ize", "##re",
]

_APOSTROPHE = ["'s", "'t", "'re", "'ll", "'ve", "'d", "'m", "n't"]

_DIGITS = [str(d) for d in range(10)] + [
    "##0", "##1", "##2", "##3", "##4", "##5", "##6", "##7", "##8", "##9",
    "10", "11", "12", "20", "30", "40", "50", "100", "1000",
]

_CHARS = [chr(c) for c in range(ord("a"), ord("z") + 1)] + [
    "##" + chr(c) for c in range(ord("a"), ord("z") + 1)
] + [" ", "-", ".", ",", "?", "'"]


def _pieces(vocab_size):
    """Ordered piece list. Fallback characters are inserted before the tail is
    truncated, so shrinking the vocabulary can never make a spelling
    unrepresentable (§13 ablation 7)."""
    core = SPECIALS + _CHARS + _APOSTROPHE + _DIGITS + _SUFFIXES
    seen, out = set(), []
    for p in core + _COMMON:
        if p not in seen:
            seen.add(p)
            out.append(p)
    if len(out) > vocab_size:
        raise ValueError(f"mandatory pieces ({len(out)}) exceed vocab {vocab_size}")
    # Pad with reserved slots so the head shape is exactly vocab_size.
    while len(out) < vocab_size:
        out.append(f"<reserved{len(out)}>")
    return out


def build_bigram(pieces, successors=6, seed=11):
    """Quantized sparse token bigram (§7.3): int8 scores, uint16 indices,
    fixed successors per token plus a backoff default."""
    rng = np.random.default_rng(seed)
    n = len(pieces)
    idx = np.zeros((n, successors), dtype=np.uint16)
    score = np.zeros((n, successors), dtype=np.int8)
    for t in range(n):
        idx[t] = rng.choice(n, size=successors, replace=False).astype(np.uint16)
        score[t] = rng.integers(-8, 25, size=successors).astype(np.int8)
    return idx, score


def build_tokenizer(cfg, src_dir, successors=6):
    from export import emit

    pieces = _pieces(cfg.vocab_size)
    blob = "\\0".join(p.replace("\\", "\\\\").replace('"', '\\"') for p in pieces)
    offsets, off = [], 0
    for p in pieces:
        offsets.append(off)
        off += len(p) + 1

    idx, score = build_bigram(pieces, successors)

    c = [emit.HEADER, '#include "tokenizer.h"\n\n',
         f'const char mz_token_blob[] = "{blob}";\n']
    c.append(emit.array_def("mz_token_offset", np.array(offsets, dtype=np.int32)))
    c.append(emit.array_def("mz_bigram_index", idx.reshape(-1).astype(np.int32)
                            .astype(np.int32)))
    c.append(emit.array_def("mz_bigram_score", score.reshape(-1)))
    path = os.path.join(src_dir, "decoder")
    with open(os.path.join(path, "tokenizer.c"), "w") as f:
        f.write("".join(c))

    h = [
        emit.HEADER,
        "#pragma once\n#include <stdalign.h>\n#include <stdint.h>\n\n",
        emit.define("MZ_TOKEN_COUNT", len(pieces)),
        emit.define("MZ_TOKEN_BLANK", 0),
        emit.define("MZ_TOKEN_BON", 1),
        emit.define("MZ_TOKEN_EON", 2),
        emit.define("MZ_TOKEN_UNK", 3),
        emit.define("MZ_BIGRAM_SUCCESSORS", successors),
        emit.define("MZ_BIGRAM_BACKOFF", -6),
        "\nextern const char mz_token_blob[];\n",
        emit.array_decl("mz_token_offset", np.zeros(len(pieces), dtype=np.int32)),
        emit.array_decl("mz_bigram_index", np.zeros(idx.size, dtype=np.int32)),
        emit.array_decl("mz_bigram_score", np.zeros(score.size, dtype=np.int8)),
        "\nstatic inline const char *mz_token_text(int32_t t)\n"
        "{\n    return &mz_token_blob[mz_token_offset[t]];\n}\n",
    ]
    with open(os.path.join(path, "tokenizer.h"), "w") as f:
        f.write("".join(h))
    return pieces
