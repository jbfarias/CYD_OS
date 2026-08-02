# Compilação e gravação

## Requisitos no macOS

- Git;
- ferramentas de linha de comando do Xcode;
- Python compatível com ESP-IDF 5.5.5;
- cabo USB de dados;
- espaço livre recomendado de pelo menos 10 GB na primeira compilação.

Instale as ferramentas do Xcode quando necessário:

```bash
xcode-select --install
```

## Instalação automática

```bash
chmod +x *.sh *.command
./INSTALAR_COMPILAR_GRAVAR.command
```

## Compilação manual completa

```bash
source "$HOME/esp/esp-idf-v5.5.5/export.sh"
idf.py set-target esp32
idf.py build
idf.py -p /dev/cu.usbserial-140 flash monitor
```

A primeira gravação da v11.1 precisa usar `flash`, pois inclui bootloader, tabela de partições, dados OTA e aplicativo.

## Compilação incremental

Depois da primeira gravação completa:

```bash
./COMPILAR_RAPIDO.command
```

Equivalente manual:

```bash
source "$HOME/esp/esp-idf-v5.5.5/export.sh"
idf.py -p /dev/cu.usbserial-140 app-flash monitor
```

Não execute `fullclean`, `set-target` ou remova `build/` sem necessidade. Essas ações forçam a recompilação de todos os componentes.

## CCache

O script rápido usa `ccache` somente quando ele está instalado:

```bash
brew install ccache
```

A primeira compilação alimenta o cache; as seguintes tendem a ser mais rápidas.

## Arquivos que não devem ser versionados

O `.gitignore` exclui:

- `build/`;
- `sdkconfig` gerado;
- `managed_components/`;
- Arduino_GFX baixado em `components/Arduino_GFX/`;
- binários e logs locais.

O arquivo que deve ser versionado é `sdkconfig.defaults`.
