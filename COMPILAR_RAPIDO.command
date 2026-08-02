#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")" && pwd)"
IDF_DIR="${IDF_DIR:-$HOME/esp/esp-idf-v5.5.5}"

if [ ! -f "$IDF_DIR/export.sh" ]; then
  echo "ERRO: ESP-IDF não encontrado em $IDF_DIR"
  exit 1
fi
if [ ! -f "$ROOT/sdkconfig" ] || ! grep -qx 'CONFIG_LITTLEFS_PAGE_SIZE=256' "$ROOT/sdkconfig"; then
  echo "A configuração v11.1 ainda não foi compilada."
  echo "Execute primeiro: ./COMPILAR_E_GRAVAR.command"
  exit 1
fi

source "$IDF_DIR/export.sh" >/dev/null
cd "$ROOT"

IDF_ARGS=()
if command -v ccache >/dev/null 2>&1; then
  export IDF_CCACHE_ENABLE=1
  IDF_ARGS+=(--ccache)
  echo "ccache ativado."
else
  unset IDF_CCACHE_ENABLE 2>/dev/null || true
  echo "ccache não encontrado; compilando sem cache."
fi

PORT="$(find /dev -maxdepth 1 \( -name 'cu.usbserial-*' -o -name 'cu.wchusbserial*' -o -name 'cu.SLAB_USBtoUART*' -o -name 'cu.usbmodem*' \) -print 2>/dev/null | sort | head -n 1)"
if [ -z "$PORT" ]; then
  echo "Nenhuma porta serial encontrada. Conecte a placa."
  exit 1
fi
if lsof "$PORT" >/dev/null 2>&1; then
  echo "Porta ocupada: $PORT"
  lsof "$PORT" || true
  exit 1
fi

echo "Compilação incremental e gravação apenas do aplicativo em $PORT"
idf.py "${IDF_ARGS[@]}" -p "$PORT" app-flash monitor
