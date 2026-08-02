#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
IDF_DIR="${IDF_DIR:-$HOME/esp/esp-idf-v5.5.5}"
MODE="${1:-incremental}"

if [ ! -f "$IDF_DIR/export.sh" ]; then
  echo "ERRO: ESP-IDF não encontrado em $IDF_DIR"
  echo "Execute primeiro: $ROOT/instalar_esp_idf_macos.sh"
  exit 1
fi

source "$IDF_DIR/export.sh" >/dev/null
"$ROOT/preparar_dependencias.sh"
cd "$ROOT"

if [ "$MODE" = "--full" ] || [ "$MODE" = "full" ]; then
  echo "Build completo solicitado: removendo build/sdkconfig."
  rm -rf build sdkconfig sdkconfig.old
fi

if [ ! -f sdkconfig ]; then
  idf.py set-target esp32
else
  idf.py reconfigure
fi

required=(
  CONFIG_BT_ENABLED=y
  CONFIG_BT_BLUEDROID_ENABLED=y
  CONFIG_BT_CLASSIC_ENABLED=y
  CONFIG_BTDM_CTRL_MODE_BTDM=y
  CONFIG_BT_HID_ENABLED=y
  CONFIG_BT_HID_HOST_ENABLED=y
  CONFIG_BT_GATTC_ENABLE=y
  CONFIG_AUTOSTART_ARDUINO=y
  CONFIG_FREERTOS_HZ=1000
  CONFIG_LITTLEFS_PAGE_SIZE=256
)

for item in "${required[@]}"; do
  if ! grep -qx "$item" sdkconfig; then
    echo "ERRO: configuração obrigatória ausente: $item"
    echo "Execute: ./compilar.sh --full"
    exit 1
  fi
done

if ! grep -Eq '^littlefs,[[:space:]]*data,[[:space:]]*littlefs' partitions.csv; then
  echo "ERRO: partitions.csv não contém uma partição LittleFS válida."
  exit 1
fi

echo "Configuração Bluetooth + LittleFS confirmada."
idf.py build
idf.py size

echo
echo "Build concluído. Para gravar:"
echo "  ./gravar.sh /dev/cu.usbserial-140"
