# MoniDG_ESP32

Projeto independente para a conversao do `Monitora_DG` (ESP8266) para ESP32.
O projeto original permanece como referencia e nao deve ser editado por esta migracao.

## Estado

- Etapa 1: estrutura independente, configuracao PlatformIO inicial e rastreabilidade.
- Firmware funcional ainda nao portado; `src/main.cpp` e apenas um alvo de compilacao.
- Etapa 2: placa/pinagem aprovadas; tabela OTA continua pendente de verificacao fisica e testes.
- Etapa 5: aquisicao GPIO ESP32 implementada para GPIO25/26/32/33; build e 440 verificacoes host
  passaram. Testes de bancada ainda pendentes.
- Etapa 4: headers sem hardware e harness host copiados; execucao informada pelo responsavel:
  **436 verificacoes, 0 falhas**. A selecao aleatoria Telegram ainda aguarda extracao/teste; detalhes
  e escopo em `docs/TRACEABILITY.md`.
- Nenhuma credencial real deve ser copiada para este projeto ou versionada.

## Build inicial

```text
pio run -d "D:\João\OneDrive\Documentos\Arduino\MoniDG_ESP32"
```

O ambiente `esp32dev` nesta etapa serve somente para validar a toolchain e o esqueleto.
Nao gravar em hardware nem considerar a tabela de particoes provisoria como apta para OTA.
`.pio/` e local a cada computador e fica fora do Git.

## Contrato funcional a preservar

Quatro entradas digitais formam um snapshot composto, confirmado apenas quando todas as entradas
terminaram o debounce. Mudancas confirmadas sao persistidas antes de qualquer operacao de rede.
ThingsBoard conserva a telemetria e a fila historica; Telegram atende somente os eventos de
`redeDisponivel`, comandos e mensagens visuais documentadas na linha de base.

A persistencia permanece sem CRC e sem slots A/B nesta versao: `state.bin` via temporario + rename,
`pending.bin` append-only. `TsKind` distingue `Epoch`, `SessionMillis` e `LostSession`; `millis()`
nunca e tratado como Unix epoch. GPIOs continuam monitorados mesmo com rede indisponivel.

## Testes

O harness host copiado esta em `test/host/test_logic.cpp`; os fontes puros correspondentes estao em
`include/`. O responsavel executou-o em MSYS2/UCRT64: **436 verificacoes, 0 falhas**, incluindo
migracoes de estado. O resultado foi registrado a partir da saida compartilhada; consulte
`docs/TRACEABILITY.md` para hashes, escopo e pendencias.