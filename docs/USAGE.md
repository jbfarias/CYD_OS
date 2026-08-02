# Uso da aplicação

## Tela inicial

A aplicação fornece acesso ao editor, gerenciador de arquivos e configurações. O menu Config foi estruturado como uma grade de botões touch.

## Gerenciador de arquivos

Botões previstos:

- `NOVO`: cria um documento e solicita o nome;
- `PASTA`: cria um diretório;
- `RENOMEAR`: altera o nome do item selecionado;
- `EXCLUIR`: solicita confirmação antes de remover;
- `CIMA` e `BAIXO`: movem a seleção;
- `ABRIR`: abre arquivo ou entra no diretório;
- `VOLTAR`: retorna ao diretório anterior.

Atalhos do teclado:

- `N`: novo arquivo;
- `M`: nova pasta;
- `R`: renomear;
- `D`: excluir;
- `Enter`: abrir;
- setas: navegar;
- `Backspace`: voltar.

## Editor

O editor permite escolher fonte 1×, 2× ou 3×. O tamanho escolhido é persistido.

Atalhos:

- `Tab` ou `Ctrl+S`: salvar;
- `F1`: diminuir fonte;
- `F2`: aumentar fonte;
- `F3`: renomear;
- `F4`: salvar como;
- `Esc`: salvar e sair.

## Armazenamento

Em `Config → ARMAZEN.`, escolha:

- `AUTO`: prefere SD gravável e usa LittleFS como fallback;
- `MEMÓRIA INTERNA`: força LittleFS;
- `CARTÃO SD`: força o cartão;
- `TESTAR SD`: executa teste real de escrita.

O cabeçalho do gerenciador indica `INTERNO:` ou `SD:`.

## Diagnóstico

Em `Config → DIAGNOSTICO`:

- consulte logs recentes;
- execute o autoteste;
- salve `/system/diagnostico.txt`;
- verifique heap, LittleFS, SD, Bluetooth e backend ativo.
