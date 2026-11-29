# Decisoes e pendencias da migracao MoniDG_ESP32

- Data de inicio: 2026-11-27.
- Projeto de origem: `D:\João\OneDrive\Documentos\Arduino\Monitora_DG`.
- Projeto novo: `D:\João\OneDrive\Documentos\Arduino\MoniDG_ESP32`.
- Regra: o projeto de origem nao pode ser editado, reformatado ou sobrescrito.
- Estado de origem na linha de base: havia alteracoes locais nao commitadas; elas fazem parte do
  conteudo de referencia desta conversao e nao devem ser descartadas.

## Decisoes da Etapa 1

1. O projeto ESP32 vive em diretorio irmao, com Git proprio.
2. `.pio/`, credenciais e artefatos de build ficam fora do Git.
3. A configuracao PlatformIO inicial usa `esp32dev` somente para provar a toolchain. Nao e aprovacao
   da placa fisica, da pinagem, da tabela de particoes ou de OTA.
4. O esqueleto inicial nao acessa GPIO, rede ou LittleFS.
5. O host test original nao foi compilado: nao ha Clang/G++ instalado. O executavel preexistente
   terminou com codigo `-1073741515` (runtime/dependencia ausente), sem ser modificado.

## Pendencias obrigatorias antes do firmware funcional

- Confirmar modelo exato da placa ESP32 e encapsulamento/modulo.
- Aprovar pinos para os quatro sinais, inversoes, niveis eletricos e restricoes de boot/strapping.
- Dimensionar tabela de particoes para dois slots OTA e LittleFS; medir tamanho do firmware e espaco
  de dados antes de gravar a placa.
- Definir validacao de TLS e transporte por servico, preservando verificacao de certificado/hostname.
- Definir como identificar a primeira inicializacao do ESP32 sem tentar importar o LittleFS ESP8266.
- Auditar limites de bloqueio das operacoes de rede contra a garantia de monitoramento continuo dos
  GPIOs; nao transportar timeouts BearSSL como se fossem equivalentes no ESP32.

## Regras funcionais invariaveis

- Sem Adafruit IO, sensor de temperatura ou reset antigo via feed.
- ThingsBoard como destino de telemetria; sem dependencia de equipamentos/servicos especificos.
- Persistir mudancas de GPIO antes de rede; monitoramento nao pode ser bloqueado por rede.
- `state.bin` por temporario + rename e `pending.bin` append-only, sem CRC e sem slots A/B.
- Preservar `TsKind` e nunca converter `millis()` diretamente em epoch.
- Preservar integralmente listas de adjetivos/verbos e selecao aleatoria sem repeticao no ciclo.
- FALTA apaga os stickers do ciclo anterior, envia Oliver, persiste ID e envia texto; RETORNO envia
  Huno sem apagar/substituir FALTA, persiste ID e envia texto. Textos nunca sao apagados; fases
  persistidas retomam apos reboot.
- Credenciais reais nunca entram no Git.

## Etapa 2 — proposta de hardware/OTA

- Decisoes e impactos detalhados: `docs/HARDWARE_OTA_DECISIONS.md`.
- Placa informada: ESP32 DevKit V1/WROOM-32; alvo `esp32dev`; flash de 4 MiB e pressuposto a
  confirmar na unidade fisica.
- Placa ESP32 DevKit V1/WROOM-32 e pinagem aprovadas pelo responsavel em 2026-11-28: rede disponivel
  GPIO25, alimentacao rede GPIO26, off-grid GPIO32, gerador GPIO33. Entradas logicas active-high,
  sem inversao inicial. Ver `docs/HARDWARE_OTA_DECISIONS.md`; niveis/interfaces eletricas ainda
  dependem de verificacao fisica.
- Particoes propostas em 4 MiB: NVS 20 KiB; otadata 8 KiB; dois slots OTA de 1,5 MiB; LittleFS
  896 KiB; reserva final 64 KiB. Aritmetica e offsets estao no documento dedicado.
- Estado: placa e pinagem aprovadas; tabela OTA/LittleFS segue como proposta nao validada em placa.
  Nao ativar particoes, OTA ou LittleFS ate confirmar capacidade real de flash, tamanho do firmware
  e testes de rollback/persistencia.

## Etapa 5 — configuracao e aquisicao GPIO

- `include/config.h` define GPIOs ESP32 explicitos 25/26/32/33, active-high, inversoes configuraveis
  inicialmente `false`, amostragem 100 ms, debounce 150 ms, estabilizacao minima 400 ms e limite
  1000 ms, preservados da configuracao de origem.
- `include/input_monitor.h` e `src/input_monitor.cpp` adaptam a leitura `digitalRead()` ao `InputGroup`
  copiado e validado na Etapa 4. Usa `INPUT` sem pull interno: a interface externa precisa garantir
  nivel definido entre 0 e 3,3 V.
- `InputGroup` so libera transicao quando todos os quatro canais estao assentados; `changed` permanece
  sticky enquanto o grupo termina debounce. Se o limite de estabilizacao do boot for atingido, o
  primeiro grupo posteriormente assentado vira baseline inicial e nao e emitido como transicao.
  `src/main.cpp` e nesta etapa um teste de aquisicao minimo, sem rede/persistencia, e so registra
  estado quando o grupo esta settled.
- Acrescentado teste host puro da normalizacao ACTIVE-HIGH/inversao. Build PlatformIO passou; harness
  passou com 440 verificacoes e 0 falhas. Leitura real, inversoes de campo, ruido e estabilizacao
  continuam a requerer bancada.