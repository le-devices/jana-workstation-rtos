#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"

echo "[JANA] Atualizando índices apt e instalando ferramentas de verificação..."
sudo apt-get update
sudo apt-get install -y \
  make \
  cppcheck \
  clang \
  clang-tidy \
  clangd \
  gdb \
  qemu-system-x86 \
  cbmc \
  cvc5 \
  grub-pc-bin \
  xorriso \
  mtools \
  default-jre-headless

WHY3_BIN="$(command -v why3 || true)"
if [ -z "${WHY3_BIN}" ] && [ -x "${HOME}/.local/bin/why3" ]; then
  WHY3_BIN="${HOME}/.local/bin/why3"
fi
if [ -n "${WHY3_BIN}" ]; then
  echo "[JANA] Atualizando detecção de provers Why3 para Frama-C WP..."
  "${WHY3_BIN}" config detect || echo "[WARN] why3 config detect falhou; mantendo config padrão."
fi

TLA_DIR="${REPO_ROOT}/tools/tla"
TLA_JAR="${TLA_DIR}/tla2tools.jar"
if [ ! -f "${TLA_JAR}" ]; then
  echo "[JANA] Baixando tla2tools.jar (TLA+ / TLC model checker)..."
  mkdir -p "${TLA_DIR}"
  if command -v curl >/dev/null 2>&1; then
    curl -fsSL -L -o "${TLA_JAR}" \
      "https://github.com/tlaplus/tlaplus/releases/latest/download/tla2tools.jar" || \
      echo "[WARN] Falha ao baixar tla2tools.jar; verifique conectividade."
  else
    echo "[WARN] curl não encontrado; pulei download de tla2tools.jar."
  fi
fi

echo "[JANA] Setup concluído. Execute: python3 scripts/build_and_verify.py"
