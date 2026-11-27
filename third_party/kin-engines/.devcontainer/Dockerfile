FROM --platform=linux/amd64 mcr.microsoft.com/devcontainers/base:ubuntu-24.04

# kin-engines' root gate is a HOST gate (docs/CI.md §2): CMake, Ninja and a
# host C/C++ compiler. host-debug adds ASan+UBSan. There is no ARM GNU
# cross-toolchain, device SDK or flashing tool in this image.
#
# cmake/ninja come from the Ubuntu 24.04 apt repositories, the same source the
# GitHub gate jobs use (docs/CI.md §"Linux-only steps"); the base tag fixes that
# source. Node is pinned by version and checksum for the optional wasm lane;
# the host-debug gate itself is CMake-only. clangd is installed for the
# editor; clang is pinned to the noble LLVM 18 series.

ARG NODE_VERSION=22.16.0
ARG NODE_SHA256=f4cb75bb036f0d0eddf6b79d9596df1aaab9ddccd6a20bf489be5abe9467e84e

RUN apt-get update \
    && DEBIAN_FRONTEND=noninteractive apt-get install --yes --no-install-recommends \
        build-essential \
        ca-certificates \
        clang-18 \
        clangd-18 \
        cmake \
        curl \
        git \
        ninja-build \
        python3 \
        xz-utils \
    && rm -rf /var/lib/apt/lists/*

RUN archive="node-v${NODE_VERSION}-linux-x64.tar.xz" \
    && curl --fail --location --output "/tmp/${archive}" \
        "https://nodejs.org/dist/v${NODE_VERSION}/${archive}" \
    && echo "${NODE_SHA256}  /tmp/${archive}" | sha256sum --check \
    && tar -xJf "/tmp/${archive}" -C /usr/local --strip-components=1 \
    && rm "/tmp/${archive}"

# Pin the host-debug compiler: engine presets set Debug + sanitizers but leave
# the C/C++ compiler to the environment.
ENV CC=clang-18 \
    CXX=clang++-18
