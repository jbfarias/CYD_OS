#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
GFX_DIR="$ROOT/components/Arduino_GFX"

if ! command -v git >/dev/null 2>&1; then
  echo "ERRO: git não está instalado. Instale as ferramentas de linha de comando do Xcode:"
  echo "  xcode-select --install"
  exit 1
fi

if [ ! -d "$GFX_DIR/.git" ]; then
  echo "Baixando Arduino_GFX v1.6.5..."
  rm -rf "$GFX_DIR"
  git clone --depth 1 --branch v1.6.5 \
    https://github.com/moononournation/Arduino_GFX.git "$GFX_DIR"
else
  echo "Arduino_GFX já está presente."
fi

cat > "$GFX_DIR/CMakeLists.txt" <<'CMAKE'
file(GLOB_RECURSE ARDUINO_GFX_SRCS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp"
)

idf_component_register(
    SRCS ${ARDUINO_GFX_SRCS}
    INCLUDE_DIRS "src"
    REQUIRES arduino-esp32
)
CMAKE

echo "Dependências locais preparadas."
echo "O Arduino-ESP32 3.3.11 será baixado automaticamente pelo IDF Component Manager no primeiro build."
