# Solução de problemas

## `No space left on device`

A compilação usa arquivos temporários em `/var/folders/.../T`. Verifique:

```bash
df -h /
```

Libere pelo menos 6 GB; recomenda-se 10 GB ou mais. Preserve `build/` para continuar incrementalmente.

## Erro `-Werror=format-truncation` em `appLog`

A v11.1 já contém a correção, limitando o tamanho de cada campo no `snprintf`.

## Aviso sobre partição LittleFS com subtipo SPIFFS

A v11.1 usa:

```csv
littlefs,data,littlefs
```

Não use novamente `data,spiffs` para essa partição.

## `ccache program not found`

Não impede o build. Instale opcionalmente:

```bash
brew install ccache
```

## Nenhuma porta serial encontrada

```bash
find /dev -maxdepth 1 \( \
  -name 'cu.usbserial-*' -o \
  -name 'cu.wchusbserial*' -o \
  -name 'cu.SLAB_USBtoUART*' -o \
  -name 'cu.usbmodem*' \
\) -print
```

Evite usar vários globs diretamente no zsh, pois um padrão sem correspondência pode interromper o comando.

## Porta ocupada

Feche a Arduino IDE e outros monitores. Descubra o processo:

```bash
lsof /dev/cu.usbserial-140
```

## SD monta, mas não grava

Use `Config → TESTAR SD`. O firmware tenta 20, 10 e 4 MHz. Em modo AUTO, falhas no SD direcionam o salvamento para LittleFS.

## Teclado conecta, mas algumas teclas falham

Confirme no log:

```text
[BT] protocolo Classic BOOT: ESP_OK (0)
```

O mapeamento de layout ainda depende da tradução HID implementada no firmware. A detecção automática de ABNT2/US não é garantida.
