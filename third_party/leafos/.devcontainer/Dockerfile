FROM --platform=linux/amd64 mcr.microsoft.com/devcontainers/base:ubuntu-24.04

# The gate configures with CMake's default generator (Unix Makefiles) and
# CMakeLists.txt prefers clang when it finds one, so the image carries both
# make (via build-essential) and clang, not just the Ninja preset toolchain.
ARG NODE_VERSION=22.14.0
ARG NODE_SHA256=69b09dba5c8dcb05c4e4273a4340db1005abeafe3927efda2bc5b249e80437ec

RUN apt-get update \
    && DEBIAN_FRONTEND=noninteractive apt-get install --yes --no-install-recommends \
        build-essential \
        ca-certificates \
        clang \
        clang-tidy \
        clangd \
        cmake \
        curl \
        git \
        ninja-build \
        python3 \
        python3-venv \
        xz-utils \
    && rm -rf /var/lib/apt/lists/*

# The host gate, every workflow lane and .github/actions/toolchain all run
# Node 22.14.0. Install the
# official tarball at a pinned version and digest rather than a floating apt
# package, so two rebuilds of this image run the same node --test reporter.
RUN archive="node-v${NODE_VERSION}-linux-x64.tar.xz" \
    && curl --fail --location --output "/tmp/${archive}" "https://nodejs.org/dist/v${NODE_VERSION}/${archive}" \
    && echo "${NODE_SHA256}  /tmp/${archive}" | sha256sum --check \
    && tar -xJf "/tmp/${archive}" -C /usr/local --strip-components=1 \
    && rm "/tmp/${archive}" \
    && node --version \
    && npm --version

USER vscode
