FROM --platform=linux/amd64 mcr.microsoft.com/devcontainers/base:ubuntu-24.04

ARG ARM_GNU_VERSION=15.2.rel1
ARG ARM_GNU_SHA256=597893282ac8c6ab1a4073977f2362990184599643b4c5ee34870a8215783a16

# The Rust channel is read from rust-toolchain.toml, the same pin the gate
# uses; do not type a second Rust version into this file.
COPY rust-toolchain.toml /tmp/rust-toolchain.toml

RUN apt-get update \
    && DEBIAN_FRONTEND=noninteractive apt-get install --yes --no-install-recommends \
        cmake \
        curl \
        gcc \
        git \
        make \
        ninja-build \
        pipx \
        python3-venv \
        xz-utils \
    && rm -rf /var/lib/apt/lists/*

RUN archive="arm-gnu-toolchain-${ARM_GNU_VERSION}-x86_64-arm-none-eabi.tar.xz" \
    && base="https://developer.arm.com/-/media/Files/downloads/gnu/${ARM_GNU_VERSION}/binrel" \
    && curl --fail --location --output "/tmp/${archive}" "${base}/${archive}" \
    && echo "${ARM_GNU_SHA256}  /tmp/${archive}" | sha256sum --check \
    && tar -xJf "/tmp/${archive}" -C /opt \
    && rm "/tmp/${archive}"

RUN rust_version=$(python3 -c 'import re; print(re.search(r"channel = \"([^\"]+)\"", open("/tmp/rust-toolchain.toml").read()).group(1))') \
    && curl --proto '=https' --tlsv1.2 -sSf https://sh.rustup.rs \
    | sh -s -- -y --default-toolchain "$rust_version" --profile minimal --no-modify-path \
    && /root/.cargo/bin/rustup target add thumbv8m.main-none-eabihf --toolchain "$rust_version"

ENV PATH="/opt/arm-gnu-toolchain-15.2.rel1-x86_64-arm-none-eabi/bin:/root/.cargo/bin:/home/vscode/.local/bin:${PATH}"

USER vscode
RUN pipx install neuralspotx==0.7.8
