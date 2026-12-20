# SPDX-License-Identifier: Apache-2.0
FROM ubuntu:24.04

LABEL org.opencontainers.image.title="JANA RTOS Workstation Verification Environment" \
      org.opencontainers.image.version="1.4.0" \
      org.opencontainers.image.licenses="Apache-2.0" \
      org.opencontainers.image.source="https://github.com/le-devices/jana-workstation-rtos"

ENV DEBIAN_FRONTEND=noninteractive \
    LC_ALL=C.UTF-8 \
    LANG=C.UTF-8 \
    TZ=UTC \
    SOURCE_DATE_EPOCH=1735689600 \
    PYTHONDONTWRITEBYTECODE=1

RUN apt-get update && apt-get install -y --no-install-recommends \
    binutils \
    build-essential \
    ca-certificates \
    cbmc \
    clang \
    clang-tidy \
    clangd \
    cppcheck \
    curl \
    default-jre-headless \
    frama-c \
    gdb \
    grub-common \
    grub-pc-bin \
    grub2-common \
    make \
    mtools \
    python3 \
    qemu-system-x86 \
    xorriso \
    z3 \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /workspace
COPY . /workspace

CMD ["python3", "scripts/build_and_verify.py", "--sequential"]
