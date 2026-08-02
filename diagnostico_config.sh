#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")" && pwd)"
cd "$ROOT"
if [ ! -f sdkconfig ]; then
  echo "sdkconfig ainda não existe. Execute ./compilar.sh primeiro."
  exit 1
fi
echo "Configurações principais:"
grep -E '^(CONFIG_BT_ENABLED|CONFIG_BT_BLUEDROID_ENABLED|CONFIG_BT_CLASSIC_ENABLED|CONFIG_BTDM_CTRL_MODE|CONFIG_BT_HID_ENABLED|CONFIG_BT_HID_HOST_ENABLED|CONFIG_BT_GATTC_ENABLE|CONFIG_AUTOSTART_ARDUINO|CONFIG_FREERTOS_HZ|CONFIG_LITTLEFS_PAGE_SIZE|CONFIG_PARTITION_TABLE_CUSTOM)=' sdkconfig
echo
echo "Tabela de partições:"
cat partitions.csv
