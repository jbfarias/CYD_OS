# Correção v11.1

Esta revisão consolida as correções encontradas durante a primeira compilação da v11:

- `appLog()` agora limita o tamanho dos campos e compila com `-Werror=format-truncation`;
- `partitions.csv` usa o subtipo `littlefs`;
- `sdkconfig.defaults` não contém mais `CONFIG_BT_SSP_ENABLED`;
- o script rápido não força `ccache` quando o programa não está instalado;
- avisos de C++ observados no primeiro build foram reduzidos sem alterar o fluxo funcional;
- documentação reorganizada para versionamento no GitHub.

A primeira compilação da v11.1 continua sendo completa. Recompilações posteriores podem usar `app-flash`.
