# Contribuindo

1. Abra uma issue descrevendo o problema e inclua logs de diagnóstico.
2. Crie uma branch curta e objetiva.
3. Não versione `build/`, `sdkconfig`, `managed_components/` ou binários.
4. Preserve compatibilidade com ESP-IDF 5.5.5 e Arduino-ESP32 3.3.11 enquanto a versão principal não for atualizada.
5. Teste pelo menos:
   - boot;
   - tela e touch;
   - conexão do teclado;
   - criação e reabertura de TXT interno;
   - fallback quando o SD falha;
   - compilação incremental.
6. Inclua logs e descrição do hardware na pull request.

Antes de aceitar contribuições externas, o mantenedor deve escolher uma licença para o repositório.
