#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
cd "$ROOT"

banner() {
  printf '\n============================================================\n'
  printf '%s\n' "$1"
  printf '============================================================\n\n'
}

pause_on_error() {
  local code=$?
  if [ "$code" -ne 0 ]; then
    echo
    echo "O processo terminou com erro (código $code)."
    echo "Copie as últimas linhas do Terminal e envie para análise."
    read -r -p "Pressione Enter para fechar..." _ || true
  fi
  exit "$code"
}
trap pause_on_error EXIT

banner "S3OS Writer — instalação, compilação e gravação"

echo "Pasta do projeto: $ROOT"
echo

if ! xcode-select -p >/dev/null 2>&1; then
  echo "As ferramentas de linha de comando do Xcode não estão instaladas."
  echo "Será aberta a instalação do macOS. Depois que terminar, execute este arquivo novamente."
  xcode-select --install || true
  exit 1
fi

if ! command -v git >/dev/null 2>&1; then
  echo "ERRO: o comando git não está disponível."
  echo "Execute: xcode-select --install"
  exit 1
fi

chmod +x "$ROOT"/*.sh "$ROOT"/*.command 2>/dev/null || true

IDF_DIR="${IDF_DIR:-$HOME/esp/esp-idf-v5.5.5}"

if [ ! -f "$IDF_DIR/export.sh" ]; then
  banner "1/4 — Instalando o ESP-IDF"
  "$ROOT/instalar_esp_idf_macos.sh"
else
  banner "1/4 — ESP-IDF já instalado"
  echo "Encontrado em: $IDF_DIR"
fi

banner "2/4 — Compilando o firmware completo"
"$ROOT/compilar.sh"

banner "3/4 — Verificando Bluetooth Classic HID Host"
"$ROOT/diagnostico_config.sh"

if ! grep -qx 'CONFIG_BT_HID_HOST_ENABLED=y' "$ROOT/sdkconfig"; then
  echo "ERRO: CONFIG_BT_HID_HOST_ENABLED=y não foi ativado."
  echo "O firmware não será gravado."
  exit 1
fi

echo
echo "HID Host Classic confirmado."

banner "4/4 — Selecionando a porta serial"

find_ports() {
  local pattern
  for pattern in \
    /dev/cu.usbserial-* \
    /dev/cu.wchusbserial* \
    /dev/cu.SLAB_USBtoUART* \
    /dev/cu.usbmodem*; do
    for port in $pattern; do
      [ -e "$port" ] && printf '%s\n' "$port"
    done
  done | awk '!seen[$0]++'
}

mapfile_compat() {
  PORTS=()
  while IFS= read -r line; do
    [ -n "$line" ] && PORTS+=("$line")
  done < <(find_ports)
}

mapfile_compat

if [ "${#PORTS[@]}" -eq 0 ]; then
  echo "Nenhuma porta serial foi encontrada."
  echo "Conecte a placa por USB, aguarde alguns segundos e pressione Enter."
  read -r _
  mapfile_compat
fi

if [ "${#PORTS[@]}" -eq 0 ]; then
  echo "ERRO: nenhuma porta serial foi encontrada."
  echo "Verifique o cabo USB, o driver USB-serial e a alimentação da placa."
  exit 1
elif [ "${#PORTS[@]}" -eq 1 ]; then
  PORT="${PORTS[0]}"
  echo "Porta detectada: $PORT"
else
  echo "Portas encontradas:"
  for i in "${!PORTS[@]}"; do
    printf '  %d) %s\n' "$((i + 1))" "${PORTS[$i]}"
  done
  echo
  while true; do
    read -r -p "Digite o número da porta: " CHOICE
    if [[ "$CHOICE" =~ ^[0-9]+$ ]] && [ "$CHOICE" -ge 1 ] && [ "$CHOICE" -le "${#PORTS[@]}" ]; then
      PORT="${PORTS[$((CHOICE - 1))]}"
      break
    fi
    echo "Opção inválida."
  done
fi

if lsof "$PORT" >/dev/null 2>&1; then
  echo
  echo "A porta $PORT está ocupada por:"
  lsof "$PORT" || true
  echo
  echo "Feche o Monitor Serial, a Arduino IDE ou outro programa que esteja usando a porta."
  read -r -p "Depois de liberar a porta, pressione Enter para tentar novamente..." _
fi

if lsof "$PORT" >/dev/null 2>&1; then
  echo "ERRO: a porta continua ocupada."
  lsof "$PORT" || true
  exit 1
fi

echo
echo "A placa será gravada em: $PORT"
echo "Depois da gravação, o monitor serial será aberto."
echo "Para sair do monitor, pressione Ctrl + ]."
echo
read -r -p "Pressione Enter para começar a gravação..." _

# Desativa o trap antes de entrar no monitor, para que Ctrl+] não seja tratado como erro.
trap - EXIT
"$ROOT/gravar.sh" "$PORT"
