#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
IDF_DIR="${IDF_DIR:-$HOME/esp/esp-idf-v5.5.5}"
PORT="${1:-}"

find_ports() {
  find /dev -maxdepth 1 \( \
    -name 'cu.usbserial-*' -o \
    -name 'cu.wchusbserial*' -o \
    -name 'cu.SLAB_USBtoUART*' -o \
    -name 'cu.usbmodem*' \
  \) -print 2>/dev/null | sort
}

if [ -z "$PORT" ]; then
  PORT="$(find_ports | head -n 1)"
fi

if [ -z "$PORT" ]; then
  echo "ERRO: nenhuma porta serial encontrada."
  echo "Conecte a placa e execute novamente."
  exit 1
fi

if [ ! -f "$IDF_DIR/export.sh" ]; then
  echo "ERRO: ESP-IDF não encontrado em $IDF_DIR"
  exit 1
fi

if lsof "$PORT" >/dev/null 2>&1; then
  echo "ERRO: a porta $PORT está ocupada."
  lsof "$PORT" || true
  echo "Feche o Monitor Serial e outras instâncias da Arduino IDE."
  exit 1
fi

source "$IDF_DIR/export.sh" >/dev/null
cd "$ROOT"
echo "Gravando firmware completo em $PORT..."
idf.py -p "$PORT" flash monitor
