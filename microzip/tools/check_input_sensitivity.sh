#!/usr/bin/env bash
# Distinguish "the model is untrained" from "the audio path is broken".
#
# Both look identical from the transcript -- token soup either way. The
# difference is whether the soup *changes with the input*. An untrained network
# still maps different features to different logits; a dead audio path maps
# everything to the same thing.
#
# Run this before debugging any "it outputs garbage" report.
set -euo pipefail
cd "$(dirname "$0")/../.."

TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
PY=${PY:-.venv/bin/python}

ffmpeg -hide_banner -loglevel error -f lavfi -i "anullsrc=r=16000:cl=mono" -t 4 \
    -c:a pcm_s16le "$TMP/silence.wav" -y
ffmpeg -hide_banner -loglevel error -f lavfi -i "sine=frequency=440:r=16000:d=4" \
    -c:a pcm_s16le "$TMP/tone.wav" -y
ffmpeg -hide_banner -loglevel error -f lavfi -i "anoisesrc=r=16000:d=4:a=0.5" -ac 1 \
    -c:a pcm_s16le "$TMP/noise.wav" -y

for name in silence tone noise; do
    printf '%-8s ' "$name"
    $PY microzip/tools/mic_bridge.py --wav "$TMP/$name.wav" 2>&1 \
        | grep -m1 '\[note\]' || echo "(no note emitted)"
done

echo
echo "Three different outputs  -> audio path is live; output quality is a training question."
echo "Three identical outputs  -> the audio path is broken; debug the frontend, not the model."
