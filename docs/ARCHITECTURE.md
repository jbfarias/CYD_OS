# Arquitetura

## Camadas principais

### ESP-IDF

Responsável pelo boot, partições, FreeRTOS, Bluetooth Bluedroid, HID Host, VFS e ferramentas de build.

### Arduino-ESP32 como componente

Fornece as APIs Arduino utilizadas pela aplicação, incluindo `String`, `FS`, `SD`, `LittleFS`, `SPI` e integração com o loop principal.

### Interface gráfica

Arduino_GFX controla a tela. A interface é desenhada diretamente no framebuffer/display e usa botões touch definidos pelo firmware.

### Bluetooth

- Classic HID Host para teclados Bluetooth tradicionais;
- BLE HID Host para dispositivos BLE;
- tentativa de protocolo BOOT após conexão Classic para melhorar compatibilidade com relatórios sem Report ID.

### Armazenamento

Dois backends implementam a mesma lógica de documentos:

- LittleFS interno;
- cartão microSD.

O modo AUTO seleciona o backend depois de um teste real de escrita.

### Salvamento

O fluxo de salvamento é atômico:

1. grava em `.tmp`;
2. fecha e verifica o resultado;
3. preserva o arquivo anterior como `.bak`;
4. renomeia o temporário para o nome final;
5. reabre e confere o tamanho.

### Logs

`appLog()` envia mensagens ao Serial e mantém um ring buffer de 48 linhas na RAM. A v11.1 limita explicitamente o tamanho de nível, módulo e corpo para evitar truncamento inseguro e erro de compilação.

## Partições

```text
nvs       20 KiB
otadata    8 KiB
app0      1600 KiB
app1      1600 KiB
littlefs  832 KiB
```

A manutenção de duas partições OTA reduz o espaço do LittleFS, mas preserva a possibilidade de alternância de aplicativos no mapa da flash.
