# SPDX-License-Identifier: Apache-2.0
FROM ubuntu:24.04

ENV DEBIAN_FRONTEND=noninteractive

RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential \
    ca-certificates \
    clang \
    clang-tidy \
    cppcheck \
    cbmc \
    curl \
    default-jre-headless \
    frama-c \
    grub-pc-bin \
    make \
    mtools \
    python3 \
    qemu-system-x86 \
    xorriso \
    z3 \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /workspace
COPY . /workspace

CMD ["python3", "scripts/build_and_verify.py"]
