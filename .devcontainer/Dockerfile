FROM --platform=linux/amd64 mcr.microsoft.com/devcontainers/base:ubuntu-24.04

# ONE pin authority: config/tool-versions.json for the Arm GNU release and its
# x86_64 SHA-256, rust-toolchain.toml for the channel and the cross target.
# Nothing below retypes those values: a bump is one edit in the authority, and
# tools/verify-toolchain-pins.mjs fails the fast gate if this file or CI drifts.
COPY config/tool-versions.json /tmp/tool-versions.json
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
        python3 \
        python3-venv \
        xz-utils \
    && rm -rf /var/lib/apt/lists/*

# A stable symlink keeps the release string out of PATH: no second pin to bump.
RUN arm_release=$(python3 -c 'import json; print(json.load(open("/tmp/tool-versions.json"))["arm_gcc_release"])') \
    && arm_sha=$(python3 -c 'import json; print(json.load(open("/tmp/tool-versions.json"))["arm_gcc_sha256"]["x86_64"])') \
    && archive="arm-gnu-toolchain-${arm_release}-x86_64-arm-none-eabi.tar.xz" \
    && base="https://developer.arm.com/-/media/Files/downloads/gnu/${arm_release}/binrel" \
    && curl --fail --location --output "/tmp/${archive}" "${base}/${archive}" \
    && echo "${arm_sha}  /tmp/${archive}" | sha256sum --check \
    && tar -xJf "/tmp/${archive}" -C /opt \
    && rm "/tmp/${archive}" \
    && ln -s "/opt/arm-gnu-toolchain-${arm_release}-x86_64-arm-none-eabi" /opt/arm-gnu-toolchain

RUN rust_version=$(python3 -c 'import re; print(re.search(r"channel = \"([^\"]+)\"", open("/tmp/rust-toolchain.toml").read()).group(1))') \
    && rust_target=$(python3 -c 'import re,sys; m=re.search(r"^targets\s*=\s*\[\s*\"([^\"]+)\"", open("/tmp/rust-toolchain.toml").read(), re.M); print(m.group(1)) if m else sys.exit("rust-toolchain.toml declares no cross target")') \
    && curl --proto '=https' --tlsv1.2 -sSf https://sh.rustup.rs \
    | sh -s -- -y --default-toolchain "$rust_version" --profile minimal --no-modify-path \
    && /root/.cargo/bin/rustup target add "$rust_target" --toolchain "$rust_version"

ENV PATH="/opt/arm-gnu-toolchain/bin:/root/.cargo/bin:/home/vscode/.local/bin:${PATH}"

USER vscode
RUN pipx install neuralspotx==0.7.8
