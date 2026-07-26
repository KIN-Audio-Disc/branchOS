#!/usr/bin/env bash
# §0 rule 2: no dynamic allocation after init, enforced by grep rather than by
# review. Runs over src/ only -- python/ and tests/ are host-side.
set -uo pipefail
cd "$(dirname "$0")/.."

PATTERN='\b(malloc|calloc|realloc|free|alloca|new[[:space:]]|strdup|asprintf)[[:space:]]*\('
hits=$(grep -rnE "$PATTERN" src/ --include='*.c' --include='*.h' || true)

if [ -n "$hits" ]; then
  echo "FAIL: dynamic allocation found in src/ (§0 rule 2)"
  echo "$hits"
  exit 1
fi

# Variable-length arrays are the other way to allocate at runtime; the target
# build also passes -Wvla -Werror, this is the fast local check.
# Declarations only -- an array subscript is not a declaration.
vla=$(grep -rnE '^[[:space:]]*(const[[:space:]]+)?(u?int(8|16|32|64)_t|char|float|double)[[:space:]]+[a-zA-Z_][a-zA-Z0-9_]*[[:space:]]*\[[[:space:]]*[a-z_][a-zA-Z0-9_]*[[:space:]]*\]' src/ --include='*.c' \
      | grep -vE 'MZ_|extern' || true)
if [ -n "$vla" ]; then
  echo "WARN: possible variable-length arrays (confirm against -Wvla):"
  echo "$vla"
fi

echo "PASS: no dynamic allocation in src/"
