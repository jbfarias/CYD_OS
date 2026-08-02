# Changelog

## 11.1 — 2026-08-02

- Corrige `appLog()` para impedir `-Werror=format-truncation`.
- Altera a partição interna de `data,spiffs` para `data,littlefs`.
- Remove `CONFIG_BT_SSP_ENABLED`, obsoleto no ESP-IDF 5.5.5.
- Torna o uso de `ccache` opcional no script de compilação rápida.
- Limpa avisos de incremento em variáveis `volatile`, API Bluetooth obsoleta e símbolos não usados.
- Acrescenta documentação estruturada para publicação no GitHub.
- Acrescenta `.gitignore` e `.gitattributes`.

## 11.0

- Adiciona LittleFS interno de aproximadamente 832 KiB.
- Adiciona modo AUTO com fallback do SD.
- Adiciona logs estruturados e diagnóstico na tela.
- Converte Config em grade de botões touch.
- Adiciona teste do SD em múltiplas frequências.

## 10.0

- Adiciona botões touch ao gerenciador de arquivos.
- Corrige Enter residual após prompts.
- Melhora criação de pasta, renomeação e exclusão.

## 9.0

- Adiciona fonte ajustável, salvar como, renomear e abrir arquivos.
- Melhora salvamento atômico.
- Adiciona protocolo BOOT para teclado Classic.
