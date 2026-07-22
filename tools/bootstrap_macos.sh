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

case "$(uname -m)" in
    arm64)
        archive=arm-gnu-toolchain-15.2.rel1-darwin-arm64-arm-none-eabi.tar.xz
        checksum=1938a84b7105c192e3fb4fa5e893ba25f425f7ddab40515ae608cd40f68669a8
        ;;
    *)
        echo "The pinned Arm 15.2.Rel1 bootstrap currently supports Apple Silicon." >&2
        echo "Install Arm GCC 15.2.1 manually, then run 'make setup'." >&2
        exit 1
        ;;
esac

toolchain_root="$repo_root/.toolchains/${archive%.tar.xz}"
if [ ! -x "$toolchain_root/bin/arm-none-eabi-gcc" ]; then
    temporary=$(mktemp -d "${TMPDIR:-/tmp}/ap510dl-toolchain.XXXXXX")
    trap 'rm -rf "$temporary"' EXIT HUP INT TERM
    base=https://developer.arm.com/-/media/Files/downloads/gnu/15.2.rel1/binrel
    curl --fail --location --output "$temporary/$archive" "$base/$archive"
    printf '%s  %s\n' "$checksum" "$temporary/$archive" | shasum -a 256 --check
    mkdir -p "$repo_root/.toolchains"
    tar -xJf "$temporary/$archive" -C "$repo_root/.toolchains"
fi

if ! command -v nsx >/dev/null 2>&1; then
    pipx install neuralspotx==0.7.8
fi

make -C "$repo_root" setup
