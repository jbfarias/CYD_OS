#!/usr/bin/env bash
set -euo pipefail

IDF_DIR="${IDF_DIR:-$HOME/esp/esp-idf-v5.5.5}"

if ! xcode-select -p >/dev/null 2>&1; then
  echo "As ferramentas do Xcode não estão instaladas."
  echo "Execute: xcode-select --install"
  exit 1
fi

mkdir -p "$(dirname "$IDF_DIR")"
if [ ! -d "$IDF_DIR/.git" ]; then
  echo "Baixando ESP-IDF v5.5.5 em: $IDF_DIR"
  git clone --depth 1 --branch v5.5.5 --recursive \
    https://github.com/espressif/esp-idf.git "$IDF_DIR"
else
  echo "ESP-IDF já encontrado em: $IDF_DIR"
fi

cd "$IDF_DIR"
git submodule update --init --recursive
./install.sh esp32

echo
echo "ESP-IDF instalado. Em cada novo Terminal, ative com:"
echo "  source \"$IDF_DIR/export.sh\""
