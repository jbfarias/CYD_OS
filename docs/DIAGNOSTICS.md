# Diagnóstico e logs

## Formato

```text
[NÍVEL][MÓDULO] mensagem
```

Exemplos:

```text
[INFO][BUILD] S3OS Writer v11.1 - LittleFS fallback + diagnosticos
[OK][LFS] teste de escrita concluido
[ERRO][SD] fopen falhou: /Documents/teste.txt.tmp
[OK][SAVE] arquivo salvo
```

## Dados avaliados

- motivo do reset;
- versão do ESP-IDF e Arduino;
- heap livre, heap mínimo e maior bloco;
- montagem e escrita no LittleFS;
- montagem do SD em 20, 10 e 4 MHz;
- estado do teclado Bluetooth;
- backend ativo;
- operações de arquivo;
- resultado de salvamentos.

## Relatório persistente

O botão de salvar diagnóstico cria:

```text
/system/diagnostico.txt
```

A aplicação tenta salvar o relatório no armazenamento interno e também no SD quando ele está gravável.

## Coleta pelo Terminal

```bash
source "$HOME/esp/esp-idf-v5.5.5/export.sh"
idf.py -p /dev/cu.usbserial-140 monitor
```

Para sair: `Ctrl + ]`.
