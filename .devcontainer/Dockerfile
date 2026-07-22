FROM --platform=linux/amd64 mcr.microsoft.com/devcontainers/base:ubuntu-24.04

ARG ARM_GNU_VERSION=15.2.rel1
ARG ARM_GNU_SHA256=597893282ac8c6ab1a4073977f2362990184599643b4c5ee34870a8215783a16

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

ENV PATH="/opt/arm-gnu-toolchain-15.2.rel1-x86_64-arm-none-eabi/bin:/home/vscode/.local/bin:${PATH}"

USER vscode
RUN pipx install neuralspotx==0.7.8
