#!/bin/sh
set -eu

if [ "$(uname -s)" != "Darwin" ]; then
    echo "bootstrap_macos.sh requires macOS" >&2
    exit 1
fi

if ! command -v brew >/dev/null 2>&1; then
    echo "Homebrew is required: https://brew.sh" >&2
    exit 1
fi

repo_root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
brew bundle --file "$repo_root/Brewfile"

# config/tool-versions.json owns the release string and every SHA-256. This
# script only chooses the host key; it never restates a version or checksum.
versions="$repo_root/config/tool-versions.json"
case "$(uname -m)" in
    arm64) pin_key=darwin_arm64 ;;
    *)
        echo "The pinned Arm bootstrap currently supports Apple Silicon." >&2
        echo "Install Arm GCC manually, then run 'make setup'." >&2
        exit 1
        ;;
esac
release=$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["arm_gcc_release"])' "$versions")
checksum=$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["arm_gcc_sha256"][sys.argv[2]])' "$versions" "$pin_key")
archive="arm-gnu-toolchain-${release}-darwin-arm64-arm-none-eabi.tar.xz"

toolchain_root="$repo_root/.toolchains/${archive%.tar.xz}"
if [ ! -x "$toolchain_root/bin/arm-none-eabi-gcc" ]; then
    temporary=$(mktemp -d "${TMPDIR:-/tmp}/branchos-toolchain.XXXXXX")
    trap 'rm -rf "$temporary"' EXIT HUP INT TERM
    # Arm's binrel path uses the FULL release string, e.g. 15.2.rel1.
    base="https://developer.arm.com/-/media/Files/downloads/gnu/${release}/binrel"
    curl --fail --location --output "$temporary/$archive" "$base/$archive"
    printf '%s  %s\n' "$checksum" "$temporary/$archive" | shasum -a 256 --check
    mkdir -p "$repo_root/.toolchains"
    tar -xJf "$temporary/$archive" -C "$repo_root/.toolchains"
fi

if ! command -v nsx >/dev/null 2>&1; then
    pipx install neuralspotx==0.7.8
fi

make -C "$repo_root" setup
