# Rastreabilidade Monitora_DG -> MoniDG_ESP32

Linha de base: hashes SHA-256 dos arquivos de origem foram capturados fora do repositorio em
`%TEMP%\Monitora_DG_pre_migration_sha256.txt` antes da criacao deste projeto. A linha de base inclui
o conteudo local nao commitado, mas exclui credenciais e artefatos locais. `Monitora_DG` nao foi
alterado por esta etapa.

| Area/arquivo de origem | Destino previsto | Etapa | Criterio |
|---|---|---:|---|
| `include/types.h`, `input_group.h`, politicas puras | mesmos headers ou organizacao documentada | 4 | testes host e hashes; sem mudanca de semantica |
| `include/config.h`, `input_monitor.*` | configuracao/pinos ESP32 e aquisicao | 2/5 | GPIO aprovado; debounce e snapshot composto |
| `state_store.*`, `tb_queue.*` | persistencia LittleFS ESP32 | 6 | interrupcao, cauda parcial, rename, sem format automatico |
| `time_source.*` | APIs de tempo ESP32 | 7 | `TsKind` e instantes originais preservados |
| `wifi_manager.*` | conectividade ESP32 | 8 | GPIO continua operando sem rede |
| `telemetry.*` | MQTT/TLS ThingsBoard | 9 | fila, payload, heartbeat e ordem preservados |
| `telegram.*`, `telegram_notifier.*` | HTTPS/TLS, comandos e notificacoes | 10/11 | autorizacao, fases, IDs, backoff e textos preservados |
| `ota.*` | OTA ESP32 | 12 | particoes, integridade, rollback e teste real |
| `test/host/test_logic.cpp`, `TESTES.md` | testes host e matriz de bancada | 4/13 | suites aprovadas e evidencia registrada |

## Inspiracao da referencia MoniRes_ESP32

Adotam-se a separacao em etapas, documentos de decisao/rastreabilidade, compilacao em cada etapa e
projeto irmao com Git proprio. Nao se copiam automaticamente placa, pinos, APIs especificas, tabela
de particoes ou decisoes de persistencia do MoniRes: o Monitora_DG tem requisitos e arquitetura
proprios. Credenciais da referencia nao foram consultadas nem copiadas.

## Etapa 1 - arquivos criados

- `.gitignore`, `.clang-format`, `platformio.ini`, `src/main.cpp`, `README.md`.
- `docs/MIGRATION_DECISIONS.md` e este mapa.
- Nenhum codigo funcional ou segredo do projeto de origem foi copiado nesta etapa.

## Etapa 4 — logica independente de hardware

Arquivos copiados byte a byte, sem alterar a origem, para `include/`:
`types.h`, `input_group.h`, `tg_maint.h`, `sticker_maint.h`, `status_msg.h`, `tg_commands.h`,
`env_tag.h`, `ota_asset.h`, `ota_body.h` e `state_store.h`; o harness original foi copiado para
`test/host/test_logic.cpp`. SHA-256 de cada par origem/destino conferidos em 2026-11-27 e iguais.

O conjunto mantem os tipos/estados, timestamps, filas e helpers testados pelo harness. Alguns headers
(por exemplo `state_store.h`, `ota_asset.h` e `ota_body.h`) estao adiantados em relacao a etapas de
integracao, mas sao incluidos diretamente pelo teste original; foram copiados sem edicao para que o
mesmo harness possa ser verificado sem criar substitutos ou alterar os testes. Nada de `src/` do
firmware, configuracao/segredos ou APIs ESP8266 foi portado nesta etapa.

### Validacao e limitacoes registradas

- Harness host copiado sem mudancas. O teste declara executar tambem migracao de estado e politicas
  OTA; portanto ele excede a fronteira estrita de logica da Etapa 4, mas suas dependencias puras estao
  presentes na copia.
- Sintaxe compilada com `xtensa-esp32-elf-g++ -std=c++17 -Wall -Wextra -fsyntax-only`: sucesso.
  Isto e apenas verificacao pelo compilador cruzado; nao executa o harness.
- A primeira tentativa com o MinGW `g++` 5.1.0 empacotado pelo PlatformIO nao funcionou: o
  `cc1plus.exe` terminou com codigo Windows `-1073741515` (runtime/dependencia ausente). O binario
  preexistente na origem nao foi executado nem sobrescrito.
- **Execucao host posteriormente concluida pelo responsavel do projeto** em MSYS2/UCRT64, conforme
  saida compartilhada: `g++ -std=c++17 -Wall -Wextra -Iinclude test/host/test_logic.cpp -o
  test/host/test_logic.exe`, seguido da execucao do binario no projeto novo. Resultado: **436
  verificacoes, 0 falhas**, `OK: toda a logica pura passou.`; as seis migracoes (60, 68, 76, 84, 120
  e 636 B para 764 B) tambem foram aprovadas. A sessao MSYS2 nao estava acessivel a este agente; o
  resultado e registrado com base na saida fornecida pelo responsavel, nao reproduzido localmente.
- As listas `ADJECTIVES` (94), `FAILURE_VERBS` (17) e `RETURN_VERBS` (17), bem como o algoritmo
  Fisher–Yates por ciclo (`nextIndex`/`shuffle`), permanecem no `src/telegram_notifier.cpp` original;
  nao foram transcritos nem copiados para uma segunda implementacao nesta etapa. A logica depende de
  `TelegramNotifier`, Arduino e APIs ESP8266. Preservacao por nao edicao da origem foi mantida, mas
  portar e testar essa selecao sem duplicacao requer extracao compartilhada durante a adaptacao do
  notifier, com comparacao das listas e teste de cobertura sem repeticao por ciclo.
- Nenhuma divergencia de conteudo nos arquivos copiados; hashes SHA-256 coincidem. Sem alteracoes de
  comportamento introduzidas nesta etapa.

## Etapa 5 — aquisicao GPIO ESP32

- `include/config.h` substitui aliases ESP8266 por GPIO25/26/32/33, com normalizacao logica
  active-high, inversoes individuais configuraveis e os intervalos originais (100/150/400/1000 ms).
  Desde a troca do rele mecanico pelos modulos PC817C a interface e' eletricamente ACTIVE-LOW (220 V
  presente -> GPIO LOW) e as quatro inversoes estao em `true`.
- `include/input_monitor.h` e `src/input_monitor.cpp` implementam a camada `pinMode(INPUT)` /
  `digitalRead()` no ESP32 e mantem `InputGroup` como portao do snapshot composto. A funcao pura
  `inputLogicalLevel()` concentra a inversao (e a torna host-testavel), de modo que `PowerState` e
  tudo o que e' persistido/publicado seguem no nivel normalizado - sem migracao de dados.
- `src/main.cpp` inicializa o monitor, amostra a cada 100 ms e so loga transicoes quando os quatro
  canais estao settled. Apos timeout de estabilizacao, o primeiro snapshot composto assentado e
  baseline de boot, nao transicao.
- `include/led_indicators.h` e `src/led_indicators.cpp` espelham o estado CONFIRMADO (`persisted.power`)
  em quatro LEDs fisicos (GPIO16..19), com a mesma ordem de canais da faixa do Telegram. A mascara e o
  nivel eletrico sao puros e cobertos por `testLedIndicators()`; `update()` so escreve quando a mascara
  muda. O LED segue o estado medido (apaga no instante da queda), enquanto o aviso de FALTA do Telegram
  espera a carencia de 15 s.
- A placa/pinagem foi aprovada pelo responsavel em 2026-11-28. Build PlatformIO passou; harness host
  executado nesta etapa: **440 verificacoes, 0 falhas** (inclui quatro combinacoes de polaridade).
- Nao houve teste de bancada: confirmar nivel/tensao, polaridade, estado desconectado, ruido, boot e
  debounce com a placa/interface reais antes de ligar sinais de campo. Pinos de strapping, flash,
  UART e entrada-only nao foram usados.

## Etapa 6 — persistencia LittleFS ESP32

Arquivos portados nesta etapa (`Monitora_DG` -> `MoniDG_ESP32`):

| Arquivo | SHA-256 da origem | SHA-256 no projeto novo | Situacao |
|---|---|---|---|
| `include/tb_queue.h` | `4552E4FFDBE9E66329DC05C703F357B50E6B5BB4CAF571579D6B663347FA9A44` | `4552E4FFDBE9E66329DC05C703F357B50E6B5BB4CAF571579D6B663347FA9A44` | identico |
| `include/time_source.h` | `A6E33F3B7634264FBF55A2622C326D07BA41FF6283FDE7D74750558E04F1FE1C` | `A6E33F3B7634264FBF55A2622C326D07BA41FF6283FDE7D74750558E04F1FE1C` | identico |
| `src/state_store.cpp` | `5444B81B66417F89458D4019FBE1906973E37879E3B1E237E0744662A35C9339` | `A89284F0F79C0E3D0F41CA5EBE5F7E71EEA3C64BF641209F0637FA5D47159F6E` | adaptado (2 deltas) |
| `src/tb_queue.cpp` | `7AEA1468C7CDC6008229119095341F04610CF22C33C7C4A3267C052A8B0CD912` | `72FE500834B4964EDE90475B7FE10604364FEEF383554DE594909B8C2C2CEAE3` | adaptado (1 delta) |
| `src/time_source.cpp` | `D9F787C64741520065C7B96DB627B0476DE47D84AE9E542A98AC513BF8CF6386` | `3BE5FA71095B0851F183D843A5579D791E3EC784C3DF483A5ED5F07308C0B644` | somente comentario |

### Deltas registrados (sem mudanca de formato persistido)

1. `state_store.cpp` — `LittleFS.begin(false)` explicito (mesmo comportamento do default, agora
   documentado) e mensagem de montagem falha com a instrucao `pio run -t uploadfs`, no padrao do
   `MoniRes_ESP32`; `writeReplacing()` passou a verificar o tamanho do arquivo final (leitura de
   volta) apos o rename. `state.bin` continua sendo o mesmo registro `PersistedState`, sem CRC e sem
   slots A/B, com a mesma migracao por tamanho conhecido (60/68/76/84/120/636 -> 764 bytes).
2. `tb_queue.cpp` — a checagem de espaco livre passou de `FSInfo`/`LittleFS.info()` (depreciado no
   core 2.0.17) para `LittleFS.totalBytes()`/`usedBytes()`, mantendo a margem de 4 KiB; `append()`
   confere o tamanho final do arquivo no mesmo handle. O formato `pending.bin` (magic `RDG2`,
   registros de 16 bytes, `RDG1` e legado de 12 bytes), o reparo de cauda parcial, a migracao e as
   transformacoes `ToLost`/`Resolve`/`Sanitize` foram preservados linha a linha.
3. `time_source.cpp` — apenas um comentario novo; `configTzTime()`, `time()` e `localtime_r()` tambem
   existem no core ESP32, entao o codigo de relogio e o mesmo. Portado nesta etapa por ser
   dependencia de compilacao de `tb_queue.cpp`; o aceite da Etapa 7 (timestamps/payload) continua
   pendente.

`include/state_store.h` permanece byte a byte igual a origem (mesma copia da Etapa 4).

### Build, particoes e filesystem

- `partitions.csv` novo, com a tabela aprovada: `nvs` 20 KiB, `otadata` 8 KiB, `app0`/`app1` de
  1536 KiB e `spiffs` (LittleFS) de 896 KiB. Nome/subtipo `spiffs` e obrigatorio: em
  `framework-arduinoespressif32` 2.0.17, `LittleFSFS::begin()` monta o label `"spiffs"`
  (`libraries/LittleFS/src/LittleFS.h`).
- `pio run` (espressif32, core 2.0.17): **SUCCESS**. Flash 426.817 bytes de 1.572.864 (27,1% do slot
  de 1,5 MiB); RAM 26.996 de 327.680 (8,2%).
- `pio run -t buildfs`: **SUCCESS**; `littlefs.bin` com 917.504 bytes (896 KiB exatos), provando que a
  particao do filesystem e localizada e dimensionada pela tabela.
- `partitions.bin` gerado (3 KiB) decodificado: `nvs` 0x009000/20 KiB; `otadata` 0x00E000/8 KiB;
  `app0` 0x010000/1536 KiB (subtype 0x10); `app1` 0x190000/1536 KiB (subtype 0x11); `spiffs`
  0x310000/896 KiB (subtype 0x82). Sem sobreposicao; os 64 KiB finais (0x3F0000-0x400000) ficam
  fora da tabela, como reserva.
- Harness host reexecutado nesta etapa (binario compilado em 28/11, fontes inalterados): **440
  verificacoes, 0 falhas**. Nao foi possivel recompilar nesta maquina: `clang++` 18 existe, mas sem
  o SDK da Microsoft (`stdio.h` nao encontrado) e sem MSYS2/MinGW.

### Limitacoes registradas

- Nenhum ensaio em placa: montagem do LittleFS, `pio run -t uploadfs`, queda de energia durante
  `append`/rename, falta de espaco, `state.bin` de tamanho desconhecido e migracao de formato ainda
  precisam ser exercitados na bancada.
- `src/main.cpp` e um alvo de bancada: persiste a transicao confirmada e imprime o uso do filesystem
  a cada 60 s. Nao ha fila sendo consumida (isso e da Etapa 9) nem snapshot de boot.
- O arquivo `/env.tag` (separacao de ambientes de credencial) e as constantes de `tbLogHead`
  pertencem as etapas de credenciais/telemetria e nao foram portados ainda.

### Etapa 6 - evidencia de bancada: upload do filesystem (2026-12-08)

Executado na unidade fisica pela COM8 (CH340); o esptool identificou ESP32-D0WDQ6 rev. v1.0,
MAC `24:62:ab:f0:71:b4` e **flash de 8 MiB** (`Manufacturer c8`, `Device 4017`). A tabela aprovada de
4 MiB continua valida e usa apenas a metade inferior do chip.

| Acao | Resultado |
|---|---|
| `pio run -t upload --upload-port COM8` | 427.184 B gravados em `0x10000` (slot `app0`), hash verificado |
| `pio run -t uploadfs --upload-port COM8` | `0x310000`-`0x3EFFFF` apagada e gravada com 917.504 B (896 KiB), hash verificado |
| Boot na serial | `MoniDG_ESP32 - Etapa 6: persistencia (state.bin + pending.bin)` |
| Montagem do FS | `[483] boot: FS total=917504 used=16384 livre=901120`; sem `ERRO: falha ao montar LittleFS` |
| `state.bin` | gravado no primeiro boot (baseline) e carregado no boot seguinte: `STATE: state.bin carregado`, `Estado persistido: rede=0 ...` |
| `pending.bin` | ausente (nenhuma transicao ocorreu); e criado no primeiro `append` |

Antes deste ensaio o LittleFS nao existia na placa: apenas o firmware tinha sido gravado, a montagem
falhava e o aparelho rodava sem persistencia - exatamente o cenario que a regra "nunca formatar
automaticamente" transforma em aviso explicito em vez de perda silenciosa. **A pendencia de bancada
"upload do FS" esta encerrada**; continuam pendentes queda de energia durante `append`/rename, falta
de espaco, `state.bin` de tamanho desconhecido, migracao de formato e o ensaio real de OTA/rollback.

Observacao de log (estado apos os ajustes da secao seguinte): restam duas linhas
`[E][vfs_api.cpp:182] remove(): /state.tmp (ou /pending.tmp) does not exists or is directory`, que sao
a sonda de limpeza de arquivo orfao no caso normal (nao existe nada para remover). Nao sao
silenciaveis pelo firmware: em `esp32-hal-log.h` do core 2.0.17 o `log_e` usa `log_printf` e nao
passa por `esp_log_level_set` (verificado em bancada: o mute por tag nao tem efeito).

### Etapa 6 - ajustes de bancada: banner de boot e pending.bin (2026-12-08)

O primeiro ensaio em placa nao permitia responder duas perguntas: QUAL binario estava rodando e se a
gravacao de `pending.bin` chegava mesmo ao flash. Ajustes (todos de diagnostico ou de higiene; nenhum
altera o formato persistido):

| Arquivo | Delta | Motivo |
|---|---|---|
| `include/config.h` | `FIRMWARE_VERSION`, `DEVICE_ID`, `FIRMWARE_STAGE` | identidade exibida no banner; a decisao definitiva de identidade/OTA (item 6) continua pendente |
| `src/main.cpp` | `printBootBanner()`, `formatMac()`, `resetReasonText()`, `pendingFileBytes()` | banner de boot e tamanho real de `pending.bin` no diagnostico |
| `src/state_store.cpp` | `exists()` + `remove()` -> `remove()` unico | uma sonda de flash em vez de duas; o efeito e identico |
| `src/tb_queue.cpp` | idem e `createWithHeader()` quando `pending.bin` nao existe | a fila passa a existir no boot com o header `RDG2`; o primeiro `append()` deixa de ser o primeiro escritor do header |

Semantica preservada: `pending.bin` continua `RDG2` + registros de 16 B, `state.bin` continua 764 B,
sem CRC, sem slots A/B e sem formatacao automatica. Uma fila com apenas o header e equivalente a
"sem arquivo" para todos os metodos (`count()` = 0, transformacoes sao no-op).

Por que `used` do LittleFS nao ajuda: a alocacao e por blocos de 4 KiB, entao um append de 16 B deixa
`usedBytes()` em 16384 enquanto o arquivo cresce de 4 para 20 para 36 B. Por isso o diagnostico passou
a imprimir `pending.bin=<bytes> B (<n> reg)`.

Evidencia em placa (2026-12-08):

- `pending.bin=36 B (2 reg)` antes e depois de reflashes/resets -> o arquivo persiste e o append chega
  ao flash.
- Depois de `pio run -t uploadfs` (FS zerado): `pending.bin=4 B (0 reg)` -> o header foi criado no
  boot, sem nenhuma linha de erro sobre `pending.bin`.
- Banner com dados reais: `ESP32-D0WDQ6` rev 1, 2 nucleos a 240 MHz, `FLASH 8192 KiB` (o chip da
  unidade tem 8 MiB, nao os 4 MiB pressupostos), slot `app0` @0x010000 (1536 KiB, subtipo 0x10),
  Arduino 2.0.17 / ESP-IDF v4.4.7, MAC `24:62:AB:F0:71:B4`, `BOOT POWERON`, heap livre ~341 KB.
- `E (212) esp_core_dump_flash: No core dump partition found!` aparece duas vezes em cada boot porque
  a tabela aprovada nao tem particao de `coredump`. E informativo do ESP-IDF, nao erro do firmware.

## Etapa 7 - relogio e timestamps (TsKind)

Escopo do plano para esta etapa: adaptar NTP e as APIs de tempo ao ESP32, preservar `TsKind`
(`Epoch`, `SessionMillis`, `LostSession`) e a conversao exata de eventos anteriores a sincronizacao,
e nunca tratar `millis()` como Unix epoch - inclusive depois de um reboot.

### Arquivos

| Arquivo | Origem | Situacao |
|---|---|---|
| `include/time_source.h` | `Monitora_DG` | **identico** (`A6E33F3B7634264FBF55A2622C326D07BA41FF6283FDE7D74750558E04F1FE1C`) |
| `src/time_source.cpp` | adaptado na Etapa 6 | **inalterado nesta etapa** (`3BE5FA71095B0851F183D843A5579D791E3EC784C3DF483A5ED5F07308C0B644`, so o comentario da Etapa 6) |
| `include/tb_queue.h` | `Monitora_DG` | **identico** (`4552E4FFDBE9E66329DC05C703F357B50E6B5BB4CAF571579D6B663347FA9A44`) |
| `include/types.h` | `Monitora_DG` | **identico** (`628F4BFC58BEF03F1D41620B5BCE5D456856E115E4A21318BEE78AC7E8A161CB`) |
| `include/session_lifecycle.h` | **novo** | regra de rebaixamento pura (`SessionMillis` -> `LostSession`) |
| `src/main.cpp` | adaptado | `invalidateSessionTimestamps()` no boot, `timeSource.update()` no loop, `onTimeSynced()`, limite de `tbLogHead`, diagnostico de `TsKind`/ordem |
| `include/config.h` | novo conteudo | `BENCH_EPOCH_SEED_S`/`BENCH_EPOCH_SEED_DELAY_MS` (0 = desligado) e o novo `FIRMWARE_STAGE` |
| `test/host/test_logic.cpp` | acrescimo | suite `testSessionLifecycle()` (`EXPECT` a mais) |

Hashes conferidos nesta etapa contra o `Monitora_DG`: os quatro headers copiados continuam byte a byte
iguais a origem (`input_group.h` segue com a unica divergencia documentada da Etapa 5,
`inputLogicalLevel()`). `configTzTime()`, `time()` e `localtime_r()` existem no core ESP32 2.0.17
(SNTP em `esp32-hal-time.c`), portanto o codigo de relogio do `Monitora_DG` compila sem adaptacao e
nenhuma API ESP8266 foi mantida.

### Regras implementadas (o que o reboot muda e o que nao muda)

1. `TbQueue::invalidateSessionTimestamps()` roda uma vez por boot, logo apos `tbQueue.begin()`: todo
   registro `SessionMillis` gravado por uma sessao anterior passa a `LostSession`.
2. `demotePersistedSessionTimestamps()` roda depois do `load()` e **antes** de `adoptBaseline()`:
   `alive.timestamp`, `tgTimestamp` e `redeFailStarted` do `state.bin` carregado perdem a
   resolubilidade. A ordem e obrigatoria - o carimbo que o baseline cria nesta sessao tem de
   continuar `SessionMillis`, e o harness cobre a idempotencia da regra.
3. `timeSource.update()` roda a cada `loop()`. Ele apenas le `time()` (nao bloqueia) e devolve true
   uma unica vez por sessao, no primeiro instante com referencia valida.
4. `onTimeSynced()` resolve, nesta ordem: a fila a partir de `tbLogHead` (registros ja publicados nao
   sao tocados) e os carimbos persistidos desta sessao. `saveState()` somente quando algo mudou.
5. `persisted.tbLogHead` e limitado a `tbQueue.count()` no boot: um head alem do fim so pode vir de
   fila truncada ou apagada.
6. Nada disso altera o formato persistido: `state.bin` continua 764 B e `pending.bin` continua
   `RDG2` + 16 B por registro, sem CRC e sem slots A/B.

### Payload e ordem

O contrato do `telemetry.cpp` da origem (o envio e da Etapa 9) continua o mesmo: `Epoch` publica
`ts = value * 1000 + subsecond`; qualquer outro `TsKind` publica `ts_unknown` e **nunca** um epoch.
Para tornar isso verificavel na serial sem rede, `printHistory()` imprime por registro o `kind`, o
`ts` que sera publicado e o resultado da checagem de ordem; `fora-de-ordem=N` cobre o arquivo inteiro,
enquanto a listagem e limitada a 16 registros para nao inundar a serial com uma fila de 512 KiB.

### Validacao executada (2026-12-08, unidade `24:62:AB:F0:71:B4`)

| Verificacao | Resultado |
|---|---|
| `pio run` | **SUCCESS**: 441.525 B de 1.572.864 B (28,1% do slot de 1,5 MiB), RAM 28.080 B (8,6%), **zero warnings** |
| Harness host (MinGW `g++` 5.1.0 do PlatformIO, `-std=c++1z`) | **475 verificacoes, 0 falhas** (440 da linha de base + 35 da suite nova) |
| Boot com 11 registros de sessao anterior | os 11 aparecem como `kind=LostSession ts=sem-epoch(millis=...)`, valores originais preservados; a mensagem `HISTORICO: timestamps de sessao anterior marcados como LostSession` e emitida quando ha o que rebaixar |
| Carimbo persistido de sessao anterior | `STATE: timestamps persistidos rebaixados para LostSession`; `ESTADO: alive.timestamp kind=LostSession value=1174.000` |
| Sincronizacao na mesma sessao | `ESTADO: alive.timestamp kind=Epoch value=1765199980.521` e `tg.timestamp kind=Epoch value=1765199979.347` = referencia - 19,479 s e - 20,653 s: resolucao exata ao milissegundo a partir de carimbos de 1,174 s e 0 s |
| Ordem | `fora-de-ordem=0` em todos os dumps de historico |
| `Epoch` sobrevive ao reboot | `tg.timestamp kind=Epoch value=1765199979.347` atravessou o reboot sem ser rebaixado nem reconvertido (a resolucao ja em `Epoch` e no-op) |

Quarto ensaio (seed com 120 s de atraso) - **fecha o ultimo item do aceite**: com o jumper de GPIO25 em
3,3 V durante ~3 s dentro da janela, as duas transicoes confirmadas entraram na fila como
`SessionMillis` e a sincronizacao as converteu para `Epoch`, exatamente ao milissegundo:

```text
[ 17396] Transicao confirmada: rede=1 alim_rede=0 offgrid=0 gerador=0
[ 17848] pos-transicao: FS total=917504 used=16384 livre=901120 | pending.bin=36 B (2 reg) | head=0 | gaps=0
[ 20358] Transicao confirmada: rede=0 alim_rede=0 offgrid=0 gerador=0
[ 20437] pos-transicao: FS total=917504 used=16384 livre=901120 | pending.bin=52 B (3 reg) | head=0 | gaps=0
[120652] BENCH: relogio semeado em 08/12/2025 10:20 (epoch=1765200000) ok=1 - NAO e sincronizacao NTP
[120652] RELOGIO: sincronizado via semeacao de bancada - 08/12/2025 10:20 (epoch=1765200000.000)
[120712] HISTORICO: timestamps de sessao convertidos para Epoch (head=0)
[120784] ESTADO: alive.timestamp kind=Epoch value=1765199899.706 | tg.timestamp kind=Epoch value=1765199979.347
[120810] pos-sincronizacao: hist[0] kind=LostSession ts=sem-epoch(millis=5801) rede=0 alimRede=0 offgrid=0 gerador=0 reboot=0 ordem=n/a
[120834] pos-sincronizacao: hist[1] kind=Epoch ts=1765199896744 rede=1 alimRede=0 offgrid=0 gerador=0 reboot=0 ordem=ok
[120847] pos-sincronizacao: hist[2] kind=Epoch ts=1765199899706 rede=0 alimRede=0 offgrid=0 gerador=0 reboot=0 ordem=ok
[120847] pos-sincronizacao: hist total=3 | head=0 | impressos=3 | fora-de-ordem=0
```

Aritmetica conferida contra a referencia: `1765200000 - (120652-17396)/1000 = 1765199896,744` e
`1765200000 - (120652-20358)/1000 = 1765199899,706` - os dois `ts` publicados batem com o instante
original ao milissegundo (`subsecond` 744 e 706 = 1000 - resto), em ordem crescente, e o registro
`LostSession` da sessao anterior fica fora da conversao e da ordenacao. `alive.timestamp` acompanha a
ultima transicao (a mesma regra do `persistTransition`).

Devolvido o build de producao (`BENCH_EPOCH_SEED_* = 0`), o MESMO arquivo, num unico dump, mostra as
tres combinacoes convivendo corretamente - `LostSession` intocado e os dois `Epoch` preservados pelo
reboot:

```text
[  1341] boot: hist[0] kind=LostSession ts=sem-epoch(millis=5801) rede=0 alimRede=0 offgrid=0 gerador=0 reboot=0 ordem=n/a
[  1371] boot: hist[1] kind=Epoch ts=1765199896744 rede=1 alimRede=0 offgrid=0 gerador=0 reboot=0 ordem=ok
[  1400] boot: hist[2] kind=Epoch ts=1765199899706 rede=0 alimRede=0 offgrid=0 gerador=0 reboot=0 ordem=ok
[  1401] boot: hist total=3 | head=0 | impressos=3 | fora-de-ordem=0
```

O caminho pos-sincronizacao foi exercitado na bancada sem Wi-Fi com `BENCH_EPOCH_SEED_S=1765200000` e
`BENCH_EPOCH_SEED_DELAY_MS=20000` (ambos revertidos para **0** antes da gravacao final):

```text
[   665][E][vfs_api.cpp:105] open(): /littlefs/state.bin does not exist, no permits for creation
STATE: sem state.bin valido; usando defaults.
[  1237] boot: RELOGIO sem referencia - timestamps em millis desta sessao (TsKind=SessionMillis)
[ 20653] BENCH: relogio semeado em 08/12/2025 10:20 (epoch=1765200000) ok=1 - NAO e sincronizacao NTP
[ 20653] RELOGIO: sincronizado via semeacao de bancada - 08/12/2025 10:20 (epoch=1765200000.000)
[ 20780] ESTADO: alive.timestamp kind=Epoch value=1765199980.521 | tg.timestamp kind=Epoch value=1765199979.347
```

Boot final (build com `BENCH_EPOCH_SEED_S=0`), logo apos uma
transicao confirmada na sessao anterior:

```text
STATE: state.bin carregado.
HISTORICO: timestamps de sessao anterior marcados como LostSession.
STATE: timestamps persistidos rebaixados para LostSession.
[  1177] boot: RELOGIO sem referencia - timestamps em millis desta sessao (TsKind=SessionMillis)
[  1193] boot: FS total=917504 used=16384 livre=901120 | pending.bin=20 B (1 reg) | head=0 | gaps=0
[  1235] boot: hist[0] kind=LostSession ts=sem-epoch(millis=5801) rede=0 alimRede=0 offgrid=0 gerador=0 reboot=0 ordem=n/a
[  1236] boot: hist total=1 | head=0 | impressos=1 | fora-de-ordem=0
```

### Limitacoes registradas

- Sem Wi-Fi (Etapa 8) nao existe NTP real. O seed de bancada nao toca o `TimeSource`: ele apenas torna
  `time()` valido, de modo que `update()` percorre o mesmo caminho de um sync SNTP. `BENCH_EPOCH_SEED_S`
  deve permanecer 0 em qualquer gravacao de campo (o banner imprime uma linha `BENCH` quando nao esta).
- A conversao dos registros **desta** sessao (`resolveSessionTimestamps`) esta coberta nos dois lados:
  harness (`testTimestamps`, faixa de 5 s ao milissegundo) e bancada (quarto ensaio acima, com transicao
  real antes do sync). O que continua exigindo operador e o proprio ensaio do seed: sem uma mudanca real
  de entrada nao existe registro desta sessao para converter.
- Continuam pendentes da Etapa 6: queda de energia durante `append`/rename, falta de espaco,
  `state.bin` de tamanho desconhecido, migracao de formato e o ensaio real de OTA/rollback.

## Etapa 8 - Wi-Fi nao bloqueante

Escopo do plano: adaptar conexao, eventos e reconexao Wi-Fi ao core ESP32, com tentativas limitadas por
temporizador, e verificar que perda ou tentativa de rede nao interrompe leitura, debounce, persistencia
nem registro dos GPIOs.

### Arquivos

| Arquivo | Origem | Situacao |
|---|---|---|
| `include/wifi_manager.h` | `Monitora_DG` | adaptado (`1EBFE0AFF783DE661D89D7E4890A9532CD7D7E17C2CBBED70A355B62DFE1BA59` vs `B8EEC9D24E6E8A9212BE11E815CE488959F7433290971E9847B72F0DDEDED035`) |
| `src/wifi_manager.cpp` | `Monitora_DG` | adaptado (`6812B757B2D4024BE18E74C614000BDE739A76A20A69FAEC0611F2709DF8E9DD` vs `0544B4403FD284998DFE4BAAB91B5FECC263423B7B1B91C35C1AD28272DD75C8`) |
| `include/credentials.h` | **novo** | selecao central `ACTIVE_*` a partir de `TEST_MODE` + deteccao de credencial pendente |
| `include/secrets.h.example` | **novo** | modelo versionado; 19 simbolos identicos ao `secrets.h` local (conferido por nome) |
| `include/config.h` | novo conteudo | `TEST_MODE` e `WIFI_RETRY_MS` |
| `src/main.cpp` | adaptado | `wifi.begin()`/`wifi.update()`, linha `REDE` no banner, `printWifi()` e log de borda |

### Deltas registrados

1. `#include <ESP8266WiFi.h>` -> `#include <WiFi.h>`.
2. `WiFi.persistent(false)` **removido**: nao existe no core ESP32 2.0.17 (verificado em `WiFiSTA.h`). No
   ESP32 nada e gravado em NVS a menos que `WiFi.persistent()` seja habilitado explicitamente, portanto
   a garantia da origem (nunca persistir credenciais no chip) continua valendo.
3. `WIFI_SSID`/`WIFI_PASSWORD` (constantes unicas da origem) -> `ACTIVE_WIFI_SSID`/`ACTIVE_WIFI_PASSWORD`
   de `credentials.h`, derivadas do `TEST_MODE` (decisao herdada, item 2 das decisoes).
4. Guarda de credencial pendente: com placeholder `COLOQUE_` o firmware **nao** chama `WiFi.begin()` e o
   Serial avisa em todo boot; a aquisicao continua.
5. Diagnostico: `statusText()`/`localIp()`/`rssi()` no `WiFiManager` (o header nao inclui `<WiFi.h>`) e a
   linha `REDE` no banner, que mostra o SSID selecionado e se a credencial esta pendente. A senha nunca e
   impressa.

### Build

| Item | Valor |
|---|---|
| `pio run` | **SUCCESS**, zero warnings |
| Flash | **811.681 B de 1.572.864 B (51,6% do slot de 1,5 MiB)** |
| RAM | **46.908 B de 327.680 B (14,3%)** |
| Salto vs Etapa 7 | +370.156 B de flash e +18.828 B de RAM (pilha Wi-Fi + lwIP) |

O salto importa para a pendencia 3 de `docs/HARDWARE_OTA_DECISIONS.md` (firmware menor que 1,5 MiB): com
Wi-Fi o build ja ocupa 51,6% do slot, e TLS/MQTT/Telegram ainda nao entraram.

### Evidencia de bancada (2026-12-08, unidade `24:62:AB:F0:71:B4` via COM3)

| Ensaio | Resultado |
|---|---|
| Conexao real (`TEST_MODE=true`) | `REDE: conectado - ip=192.168.68.65 rssi=-62 dBm` e NTP real `08/12/2026 12:16 (epoch=1796742981)` |
| Wi-Fi indisponivel (SSID inexistente) | `wifi=NO_SSID_AVAIL`, nova tentativa a cada 10 s; loop e diagnostico seguiram vivos por 90 s |
| Transicoes com a rede fora | jumper em GPIO25: `pending.bin` 52 B -> 68 -> 84 -> 100 -> 116 B (3 -> 7 registros) com `ntp=0` |
| Reconexao apos restaurar o SSID | `REDE: conectado - ip=192.168.68.68 rssi=-77 dBm` e NTP real `12:22 (epoch=1796743337)` |
| Regra da Etapa 7 em cenario real | os 4 registros escritos sem rede voltaram como `LostSession`, com os millis originais (115504/118709/122776/127029) |
| Ordem com arquivo misto | `fora-de-ordem=0` em 7 registros (1 `LostSession` antigo + 2 `Epoch` + 4 `LostSession`) |

### Limitacoes registradas

- A queda do AP em pleno funcionamento (retentativa de `update()` depois de `WL_CONNECTION_LOST`) nao foi
  exercitada: o caminho de retentativa e o MESMO da indisponibilidade testada, mas o evento fisico
  exigiria desligar o roteador durante o ensaio.
- O NTP levou de ~30 a ~56 s para sincronizar depois da conexao (primeira consulta SNTP). E normal, mas
  significa que os primeiros registros de cada sessao tendem a nascer `SessionMillis`.
- TLS/MQTT (Etapa 9) e Telegram (Etapa 10) ainda nao entraram.


## Etapa 9 - ThingsBoard (MQTT sobre TLS) e fila de telemetria

Escopo do plano: adaptar MQTT/TLS e as APIs de rede ao ESP32, preservando snapshots de boot,
transicoes dos quatro sinais, historico offline em ordem, timestamps originais, `reboot_reason`,
heartbeat e comportamento com fila cheia; medir a duracao das chamadas de rede e confirmar que nao ha
perda de monitoramento dos GPIOs.

### Arquivos

| Arquivo | Origem | Situacao |
|---|---|---|
| `include/telemetry.h` | `Monitora_DG` | adaptado (comentario de `closeConnection`) |
| `src/telemetry.cpp` | `Monitora_DG` | adaptado (TLS do core ESP32, CA propria, `setTimeout` em segundos, client id por efuse) |
| `include/tb_ca_cert.h` | `MoniRes_ESP32` | **copia identica** (`ShA-256 1ABF25C3...`, conferido) - e a CA do mesmo broker `mqtt.datalog.top` |
| `include/boot_reason.h` | **novo** | classificador PURO `esp_reset_reason` -> codigo publicado (decisao 4) |
| `include/config.h` | novo conteudo | `ENV_TAG_FILE`, `TB_HEAD_SAVE_EVERY`, `MQTT_RECONNECT_MS/MAX`, `TB_HEARTBEAT_MS`, `ALIVE_INTERVAL_MS`, `REDE_FAIL_GRACE_MS`, topico e chaves do payload |
| `src/main.cpp` | adaptado | `enqueue`, `handleTransition`, `serviceRedeFailGrace`, `reconcileBoot`, `updateAlive`, `publishPendingTb`, fence de ambiente e diagnostico de bloqueio |
| `platformio.ini` | novo conteudo | `lib_deps = knolleary/PubSubClient@^2.8` |
| `test/host/test_logic.cpp` | acrescimo | `testResetCauseMapping()` (18 verificacoes) |

### Deltas registrados

1. **TLS endurecido**: `WiFiClientSecure::setCACert(DATALOG_MQTT_CA)` com a CA do broker. O ESP8266
   usava `setInsecure()` para ThingsBoard; nao ha `setInsecure()` neste codigo (decisao 1 herdada).
2. `tlsClient.setTimeout()` no ESP32 conta em **segundos** (no ESP8266 era milissegundos): o valor de
   referencia de 1500 ms virou `2`. `setHandshakeTimeout(10000)` foi acrescentado para limitar o caso
   patologico de handshake pendurado.
3. `setBufferSizes(4096, 512)` (BearSSL do ESP8266) **removido**: nao existe no core ESP32; o
   `closeConnection()` libera socket + contexto TLS para a Etapa 12.
4. `String(ESP.getChipId(), HEX)` (nao existe no ESP32) -> `DEVICE_ID` + a metade do MAC do dispositivo
   lida do efuse (`DG-01-B471F0`).
5. `heapDiag()` do ESP8266 -> `ESP.getFreeHeap()` direto (decisao 5: sem `heap_diag.h`).
6. `publishPendingTb()` publica **UM** registro por iteracao (a origem tambem) e nunca trunca a fila com
   registros pendentes; ao drenar, a fila e **recriada com o header** (`resetQueueKeepingHeader()`).
   Motivo descoberto em bancada: deixar `pending.bin` ausente faz cada `count()`/`readAt()` falhar o
   `open()` e o VFS do ESP32 imprimir `[E][vfs_api.cpp] open(): ... does not exist` (log nao silenciavel)
   - foram 9.389 linhas em 50 s no primeiro ensaio.
7. **Revisao exigida pelo aceite** (operacao sincrona que ameaca a aquisicao): o connect MQTT e um
   handshake TLS sincrono e foi medido em **2,8 s a 7,9 s** nesta placa. Mitigacoes aplicadas: a
   amostragem vem ANTES de qualquer chamada de rede no loop; `setHandshakeTimeout(10000)`; e backoff
   exponencial 5 -> 10 -> 20 -> 40 -> 60 s (cap) enquanto o broker esta fora, resetando no sucesso.
   O diagnostico imprime o **maior intervalo entre amostras** e avisa quando passa de 350 ms.
8. `reboot_reason` por CODIGO: `classifyResetCause(esp_reset_reason(), marcadorOTA)` em
   `include/boot_reason.h`, `static_assert` no firmware conferindo os valores de `esp_reset_reason_t`.
   O classificador por string de `types.h` continua intacto (arquivo identico a origem) e testado.

### Build

| Item | Valor |
|---|---|
| `pio run` | **SUCCESS**, zero warnings |
| Flash | **969.649 B de 1.572.864 B (61,6% do slot de 1,5 MiB)** |
| RAM | **48.336 B de 327.680 B (14,8%)** |
| Harness host | **493 verificacoes, 0 falhas** (475 + 18) |

### Evidencia de bancada (2026-12-08, COM3, unidade `24:62:AB:F0:71:B4`)

| Ensaio | Resultado |
|---|---|
| Conexao TLS com CA propria | `TB: mqtt conectado (client=DG-01-B471F0, heap=203436)`; `connect fim ok=1` |
| Replay ordenado do historico | 13 registros publicados em ordem, `head=0..12`, 3-5 ms cada (`publishPending fim ok=1`) |
| Fila drenada | `pending.bin=4 B (0 reg)` apos o dreno; arquivo recriado com header |
| Boot snapshot | `evento ts=SessionMillis value=2029 reboot=1` e `STATE: head=0 gaps=0 | boot_reason=1 (Energizacao)` |
| Heartbeat | `v1/devices/me/attributes` a cada `TB_HEARTBEAT_MS` com `last_alive`, `uptime_s`, `wifi_rssi` |
| **Broker indisponivel** | `mqtt falhou (state=-2)`; backoff 5 -> 10 -> 20 -> 40 -> 60 s (cap) visivel na serial |
| Fila preservada com o broker fora | `pending.bin=36 B (2 reg)` durante toda a indisponibilidade (nada descartado) |
| **Continuidade da aquisicao** | broker fora: `LOOP: maior intervalo entre amostras = 638ms`; broker ativo (handshake): **7920 ms** - o valor real do bloqueio, medido |
| NTP independente do TB | `RELOGIO: sincronizado via NTP - 08/12/2026 14:07` com o broker fora |

### Limitacoes registradas

- O connect MQTT e **sincrono**: durante o handshake (2,8-7,9 s medidos) a amostragem para. Um pulso
  inteiramente contido nessa janela pode ser perdido; um nivel mantido e lido na amostra seguinte. A
  solucao estrutural (rede numa task FreeRTOS no segundo nucleo, com o estado protegido) fica registrada
  para a Etapa 13, junto do ensaio prolongado.
- Uma linha `[E][vfs_api.cpp] open(): /littlefs/pending.bin does not exist` continua aparecendo **uma vez**
  a cada dreno completo da fila (o `begin()` sonda o arquivo antes de recriar). Nao e silenciavel.
- Telegram (Etapa 10/11) ainda nao existe: os pontos do `reconcileBoot`/`handleTransition` que pertencem a
  ele estao marcados no codigo.
- Codigos publicados de `reboot_reason` sem granularidade para brownout/task-wdt/int-wdt (decisao
  registrada em `MIGRATION_DECISIONS.md`).


## Etapa 10 - Telegram e comandos

Escopo do plano: adaptar o cliente HTTPS/TLS sem relaxar validacao de certificado e hostname, preservar
autorizacao por chat, polling, tratamento de erros, backoff, limites por etapa e a liberacao dos
comandos quando uma operacao trava; testar `/reboot`, `/ota` e `/s`, incluindo a persistencia do offset
quando o comando pode reiniciar.

### Arquivos

| Arquivo | Origem | Situacao |
|---|---|---|
| `include/telegram.h` | `Monitora_DG` | **identico** (`290FA66921E9BB655583759B07069618BE24E81DE4DF49B3A51FE46AB9BC2740`) |
| `src/telegram.cpp` | `Monitora_DG` | adaptado (6 deltas, todos de plataforma) |
| `include/telegram_ca.h` | `MoniRes_ESP32` | **identico** (`AC36E1CF96BC31D376EFB31ADC844B4B2B6C30966F7AD3676DDD3DAC2E6510C6`) - GoDaddy Root CA G2 |
| `include/tg_updates.h` | `Monitora_DG` | **identico** (`A9DA4493E811A0B449B500D46936BA972F0942DCB1F6C7C2E34D256BEAEF5373`) |
| `src/main.cpp` | adaptado | `telegram.begin(persisted.tgUpdateOffset)`, `handleTelegramCommands()` com gate de fase travada, gate de credencial e `/s` |
| `include/config.h` | novo conteudo | constantes do Telegram (poll, getUpdates, timeouts, backoff, limites, fase travada) |
| `platformio.ini` | novo conteudo | `bblanchon/ArduinoJson@^6.21.5` |
| `test/host/test_logic.cpp` | - | `testGetUpdatesParsing()` passou a ser COMPILADA e executada (493 -> 519) |

### Deltas registrados

1. `#include <ESP8266WiFi.h>` -> `#include <WiFi.h>`; `heap_diag.h` removido.
2. `client->setInsecure()` -> `client->setCACert(TELEGRAM_CA)` (GoDaddy Root CA G2): a decisao 1 herdada
   e cumprida - certificado, hostname e SNI sempre validados.
3. `setTimeout(TELEGRAM_RESPONSE_TIMEOUT_MS)` -> `setTimeout(2)`: no core ESP32 o timeout e em SEGUNDOS
   (no ESP8266 era ms); o deadline da resposta continua sendo o do laco de leitura (6000 ms).
4. `setBufferSizes(4096, 512)` **removido**: chamada BearSSL, nao existe no ESP32.
5. `stackThunkDiag()` (2 chamadas) e `getMaxFreeBlockSize()`/`getHeapFragmentation()` removidos
   (decisao 5: heap por free/min-free); `getLastSSLError()` -> `lastError()`;
   `WiFi.hostByName(host, ip, timeout)` -> `hostByName(host, ip)` (o core ESP32 nao aceita timeout).
6. `/ota`: o comando e reconhecido e responde **explicitamente** que o canal de atualizacao entra na
   Etapa 12, sem persistir nada e sem reiniciar. Uma OTA pela metade colocaria a imagem em risco; o
   caminho real (checkVersion + runPendingOtaIfRequested) depende do modulo `ota` da Etapa 12.

### Build

| Item | Valor |
|---|---|
| `pio run` | **SUCCESS**, zero warnings |
| Flash | **993.949 B de 1.572.864 B (63,2% do slot)** |
| RAM | **48.440 B de 327.680 B (14,8%)** |
| Harness host | **519 verificacoes, 0 falhas** (493 + 26 da suite `getUpdates` que nunca havia rodado) |

### Evidencia de bancada (2026-12-08)

| Ensaio | Resultado |
|---|---|
| Handshake TLS com a CA do Telegram | `TG HTTP: getUpdates fim ok=1 http=200 duracao=2831ms`, `TG UPD JSON ... parse=OK`, `framed=1`, 23 bytes |
| `/s` real no chat de teste (15:05 e 15:07) | resposta "MoniDG / Firmware: 1.6.1 / Uptime: 39m 29s / Energia: ..." e depois "41m 44s" com o estado das entradas atualizado (mensagem silenciosa) |
| Offset avancado e sem repeticao | `TG UPD REQUEST offset=406423153` e `TG UPD RESULT received=0 processed=0 ... offset_before=406423153 offset_after=406423153` |
| Credencial ausente | com placeholder o bot nunca e consultado (gate em `setup()` e em `handleTelegramCommands()`) |
| Custo medido | cada `getUpdates` fecha a conexao (`allowReuse=false`, comportamento da origem): ~2,3 s por poll a cada 20 s; o diagnostico `LOOP` mostrou **5798 ms** no pior ciclo (TB + TG) |

### Limitacoes registradas

- **`/reboot` nao exercitado ao vivo.** O caminho e o da origem (persiste `tgUpdateOffset` antes de
  reiniciar, para o comando nao repetir) e o codigo esta intacto, mas falta o ensaio.
- **Chat nao autorizado nao exercitado ao vivo.** A comparacao de chat vive em
  `Telegram::processUpdates()` e nao e testavel no host; o teste precisa de uma mensagem de outro chat.
- `/s` **nao** persiste o offset (so `/reboot` e `/ota` fazem isso, como na origem): um reboot imediato
  depois de um `/s` pode reentregar o ultimo update.
- `/ota` responde "pendente da Etapa 12" (ver delta 6).
- Visual/stickers/notificacoes continuam na Etapa 11.


## Etapa 11a - aviso de boot no Telegram (fatia da Etapa 11)

Escopo desta fatia: a **mensagem de boot** (uma por boot, com informacoes basicas), com o modelo de
retencao e o gate de retentativa da origem. A linha visual, os stickers (Oliver/Huno) e a manutencao de
stickers continuam na Etapa 11 completa.

### Arquivos

| Arquivo | Origem | Situacao |
|---|---|---|
| `src/main.cpp` | `Monitora_DG` | `serviceBootNotice()`, `buildBootText()` (era `buildBootMessage()`; desde o achado F36 o texto e' o texto-base da ancora e a faixa entra por `withBootBand()`), `adoptBootVisualCarrier()` (F36), `telegramRetryWaiting/Clear/Schedule()`, `resolvePendingDelete()` e o reset de `bootNoticeAbandoned` na transicao |
| `include/config.h` | - | `FIRMWARE_STAGE` da etapa; as constantes de backoff ja vieram na Etapa 10 |

Nenhum formato persistido muda: a retencao usa `lastBootMessageId` e `bootDeletePendingId`, campos que ja
existiam em `PersistedState` (types.h, copiado identico).

### Deltas / decisoes

1. **Retencao "Model B" preservada**: exatamente um aviso de boot fica no chat. O id novo e o anterior
   pendente sao persistidos **antes** de apagar; enquanto a exclusao do anterior nao e confirmada, nenhum
   aviso novo e criado. Exclusao recusada de forma permanente (mais de 48 h / bot sem direito) descarta o
   id em vez de travar o caminho do Telegram.
2. **Texto enriquecido (pedido do responsavel, inspirado no MoniRes)**: alem de "reiniciado / versao /
   motivo" da origem, o aviso traz identificacao do aparelho, rede (IP e RSSI), heap livre/minimo, hora e
   os quatro estados. Tudo ja disponivel poucos segundos apos o boot.
3. **`Hora` explicita quando nao ha NTP**: o aviso sai ~2 s apos o boot, antes da primeira sincronizacao
   SNTP; em vez de um hifen (que parece defeito) a linha diz `sem NTP (sincroniza depois)`.
4. **Gate de retentativa da origem** (3 s dobrando ate 60 s, respeitando `retry_after`): um envio falho
   nao se transforma em rajada. Falha **fatal** (401/403/400/409) abandona o aviso neste boot ate a
   proxima transicao confirmada.

### Evidencia de bancada (2026-12-08)

| Ensaio | Resultado |
|---|---|
| `/reboot` real (15:13) | `Comando /reboot recebido. Reiniciando.` enviado, placa reiniciou e o comando **nao repetiu** (offset persistido antes do reset) |
| Aviso de boot apos o reboot | `TG: sendMessage chat_id=-5556602858 result.message_id=811`, `http=200` e `TG: notificacao de boot enviada (motivo=Energizacao) id=811` |
| Retencao Model B | no boot seguinte: `id=812` enviado e `TG: notificacao de boot anterior apagada` (a 811 saiu do chat) |
| Build | `pio run` **SUCCESS**, 998.661 B (63,5% do slot), RAM 48.448 B (14,8%), zero warnings |

### Limitacoes registradas

- **Aviso de boot antes do NTP**: a linha `Hora` mostra `sem NTP` no boot normal (o aviso e imediato; a
  sincronizacao chega depois). Um aviso que esperasse o NTP poderia nunca sair em rede sem NTP.
- **"Rodou Xh Ym" do MoniRes nao existe aqui**: exigiria persistir um registro de boot anterior (o
  `boot_record.h` do MoniRes); registrado como pendencia da Etapa 11 completa.
- **Linha visual, stickers e manutencao nao portados** (Etapa 11 completa). O `enqueueVisual()` do
  caminho do aviso esta marcado no codigo.


## Etapa 11 - notificacoes, stickers e linha visual (completa)

Escopo do plano: adaptar a execucao das fases persistidas, retentativas e IDs de mensagem **sem mudar a
politica funcional**: FALTA apaga os stickers do ciclo anterior, envia Oliver, persiste o ID e envia o
texto; RETORNO envia Huno sem apagar/substituir FALTA, persiste o ID e envia o texto; textos nunca sao
apagados; as operacoes retomam apos reboot. Preservar a fila visual, a manutencao de stickers/textos e a
retencao dos avisos, com os mesmos tratamentos de falha. A fatia 11a (aviso de boot) ja foi registrada
acima; esta secao fecha o restante.

### Arquivos

| Arquivo | Origem | Situacao |
|---|---|---|
| `include/telegram_notifier.h` | `Monitora_DG` | copia **identica** (`47C20A80...`) |
| `src/telegram_notifier.cpp` | `Monitora_DG` | adaptado (5 deltas, todos de plataforma/build) |
| `include/tg_random.h` | **novo** | listas (94/17/17) + Fisher-Yates extraidos para logica compartilhada |
| `include/boot_record.h` | `MoniRes_ESP32` | copia **identica** |
| `src/boot_record.cpp` | `MoniRes_ESP32` | adaptado (1 delta: namespace NVS) |
| `src/main.cpp` | adaptado | `enqueueVisual`, `visualLine`, `serviceVisualNotice`, `stickerAttemptEdit`, `stickerSlotStep`, `serviceStickerMaint`, `notifier` no caminho das transicoes e diagnostico `TG estado` |
| `include/config.h` | novo conteudo | `BOOT_RECORD_CHECKPOINT_MS` (5 min) |
| `test/host/test_logic.cpp` | acrescimo | `testTgRotation()` (6 verificacoes) |

### Deltas registrados

1. `telegram_notifier.cpp`: `#include <ESP8266WiFi.h>` -> `<WiFi.h>`.
2. `randomSeed(ESP.getCycleCount() ^ micros())` -> `randomSeed(esp_random() ^ micros())`: o ESP32 tem RNG
   de hardware, que e' melhor fonte para o mesmo fim (embaralhar as listas).
3. `buildShortText()`: `when[40]` -> `when[24]` e truncamento **explicito** para o campo de 44 bytes
   (`%.*s`). O toolchain do ESP32 avisa sobre `snprintf` que trunca em silencio; o do ESP8266 nao avisava.
   Nenhuma mudanca de comportamento no caso normal.
4. **Listas e Fisher-Yates extraidos** para `include/tg_random.h` (puro, RNG injetado por template): fecha
   a pendencia de aceite da Etapa 4 ("falta extrair para logica compartilhada + teste") e permite provar no
   host que **nao ha repeticao dentro do ciclo**. O conteudo das 94/17/17 entradas e' o mesmo, com
   `static_assert` de tamanho e um teste que percorre 8 ciclos completos.
5. `boot_record.cpp`: namespace NVS `monrst` (MoniRes) -> `monidg`, para nao compartilhar contador com o
   outro firmware no mesmo chip.

### Build

| Item | Valor |
|---|---|
| `pio run` | **SUCCESS**, zero warnings |
| Flash | **1.017.513 B de 1.572.864 B (64,7% do slot)** |
| RAM | **49.228 B de 327.680 B (15,0%)** |
| Harness host | **525 verificacoes, 0 falhas** (519 + 6 da rotacao) |

### Evidencia de bancada (2026-12-08, chat de teste)

| Ensaio | Resultado |
|---|---|
| RETORNO reconstruido no boot (CASE C) | `sendSticker chat_id=-5556602858 result.message_id=818 date=1796755140`, `SEND_RET resultado=OK`, `TEXT_RET resultado=OK message_id=819` |
| FALTA com janela de graca | queda as `33305`, FALTA confirmada as `48309` com `ts=1796755162` (**o instante original da queda**, nao o fim da graca) |
| Sequencia FALTA completa | `DEL_OLD` (apagou o sticker anterior), `SEND_FALL` e `TEXT_FALL`; estado final `fallSticker=822` |
| RETORNO seguinte | `retSticker=825` (Huno sem apagar/substituir o FALTA) |
| Estado persistido | `TG estado: fase=none pending=0 notified=1 force=0 faseStuck=0 fallSticker=822 retSticker=825 visualFila=0 (perdidos=0) bootMsg=831 visualMsg=832` |
| Linha visual (LEDs) | `LEDs enviados rede=1 alim_rede=1 offgrid=0 gerador=0 id=832`, sempre `silent=1`, com Model B (`LEDs antigos apagados`) |
| Registro de boot (NVS) | `BOOT: registro #3 | execucao anterior: sim (0s, heap 241660, min 241356, rssi 0)` |
| Rotacao sem repeticao | 8 ciclos de 94 qualidades sem nenhum indice repetido (host) |

### Limitacoes registradas

- **Manutencao de 36 h nao exercitada ao vivo** (levaria 36 h). A politica pura esta coberta pelo harness
  (`testStickerPolicy`, `testStickerFlow`) e o caminho de rede usa as mesmas funcoes de delecao/edicao ja
  validadas aqui.
- **"Rodou 0s"** nos ensaios: o checkpoint e' de 5 min e cada execucao durou menos. Depois de uma execucao
  mais longa o aviso mostra as horas/minutos reais.
- **Retomada apos reboot fase a fase** nao foi ensaiada uma a uma; cada passo e' persistido (`saveState`)
  e as transformacoes da fila/estado tem teste host, mas o ensaio de reboot em cada fase fica pendente.
- `minfree` do heap chegou a ~110 KB com Telegram + ThingsBoard ativos (folga confortavel, mas e' o numero
  a acompanhar antes da Etapa 12).


## Etapa 12 - OTA real (protocolo github_ota)

Escopo do plano: implementar/adaptar o fluxo OTA no ESP32 depois de aprovadas as particoes e o
mecanismo, verificando tamanho, destino, integridade, timeouts, falha de download e reboot apos sucesso;
uma falha deve preservar a imagem funcional, nao pode ser repetida automaticamente e o funcionamento
normal continua quando a atualizacao nao pode ocorrer.

### Arquivos

| Arquivo | Origem | Situacao |
|---|---|---|
| `include/ota.h`, `src/ota.cpp` | **novo** | fluxo OTA do ESP32 (`Update`/`HTTPClient`); protocolo da origem preservado |
| `include/ota_version.h` | `MoniRes_ESP32` | **copia identica** (`996B064D...`) - politica semver pura |
| `include/github_ota_ca.h` | `MoniRes_ESP32` | **copia identica** (`40281D05...`) - bundle Sectigo E46 + ISRG X1 + Root YR |
| `src/main.cpp` | adaptado | `runPendingOtaIfRequested()` (espera de rede + instalacao) e `/ota` real |
| `include/config.h` | novo conteudo | `OTA_ASSET_NAME`, `OTA_USER_AGENT`, timeouts, `OTA_BOOT_WIFI_WAIT_MS`, `BENCH_OTA_URL`, `FIRMWARE_VERSION` 1.7.0 |
| `test/host/test_logic.cpp` | acrescimo | `testOtaVersion()` (20 verificacoes) |

**Por que nao um porte linha a linha do `ota.cpp` de origem (47 KB):** aquele arquivo e'
`ESPhttpUpdate` + BearSSL + `Updater`, APIs que **nao existem** no core ESP32. O *protocolo* foi
preservado (checkVersion sem gravar flash -> pedido persistido + reboot -> instalacao no boot seguinte
com o heap limpo) e o motor foi reescrito sobre `Update`/`HTTPClient`, seguindo o `github_ota` do
MoniRes. A politica de versao e a CA sao copias identicas, com teste host.

### Deltas e decisoes

1. **Marcador consumido ANTES da tentativa**: uma falha de rede/GitHub/download/imagem nunca vira ciclo
   de reinicializacoes. A origem faz o mesmo.
2. **Espera limitada pela rede** (`OTA_BOOT_WIFI_WAIT_MS`, 30 s): sem ela a tentativa roda em ~1,9 s,
   antes de a interface subir, e falha na hora. **Bug encontrado e corrigido na bancada** (detalhe
   abaixo).
3. **`Update.end(true)` e' o unico ponto que troca o slot de boot**: qualquer falha anterior aborta o
   `Update` e a imagem em execucao continua bootavel.
4. **Aviso de boot honesto**: quando a instalacao falha, o marcador e' limpo (o proximo boot e'
   classificado normalmente) e o aviso ganha a linha `OTA: tentativa falhou - imagem atual mantida`.
5. **`BENCH_OTA_URL`** (vazio em campo): modo de bancada que dispensa release publicada, dispara uma
   vez por boot e e' o UNICO caminho que aceita `http://`. A CA e' escolhida por host (Telegram GoDaddy
   para o host de arquivos do Telegram; bundle do GitHub para todo o resto). Permite provar a troca real
   de imagem sem publicar release.
6. **Sem rollback automatico**: `esp_ota_mark_app_valid_cancel_rollback()` exige
   `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE` (bootloader customizado). A garantia implementada e' outra e
   igualmente forte: o slot so muda depois de a imagem inteira ser gravada e verificada.

### Build

| Item | Valor |
|---|---|
| `pio run` | **SUCCESS**, zero warnings |
| Flash | **1.057.849 B de 1.572.864 B (67,3% do slot)** |
| RAM | **50.712 B de 327.680 B (15,5%)** |
| Harness host | **545 verificacoes, 0 falhas** (525 + 20 da politica de versao) |

### Evidencia de bancada (2026-12-08) - **atualizacao real de uma versao para outra**

```text
[2027] OTA: pedido pendente; iniciando instalacao (modo bancada) apos 200ms de espera pela rede
[2028] OTA: inicio alvo=app1 @0x190000 (1572864 B) (TLS)
[5563] OTA: http=200
[90624] OTA: imagem gravada (1062352 B) e slot de boot atualizado
OTA: imagem instalada; reiniciando.

 MoniDG_ESP32 - Etapa 11 - Telegram: aviso de boot
 fw=1.7.0 dev=DG-01 plataforma=ESP32 build=Dec  8 2026 16:32:48
SLOT  : app1 @0x190000 (1536 KiB, subtipo 0x11)
STATE: head=0 gaps=0 | boot_reason=9 (Atualizacao OTA (/ota))
[5682] TG: notificacao de boot enviada (motivo=Atualizacao OTA (/ota)) id=870
```

A placa saiu da **1.6.1 em `app0`** e passou a rodar a **1.7.0 em `app1`**, com o `boot_reason` OTA
correto e o aviso de boot reportando a atualizacao.

### Falhas exercitadas (as duas preservaram a imagem)

| Cenario | Resultado |
|---|---|
| Firewall/isolamento de clientes bloqueando o servidor local | nenhuma requisicao chegou; `http=-1`; imagem 1.6.1 mantida; sem ciclo |
| Tentativa antes de a interface subir (bug do porte) | `http=-1` em **17 ms**; imagem mantida; corrigido com a espera de rede |
| `/ota` sem release publicada (GitHub 404) | previsto: `checkVersion` devolve `Unknown` e o aparelho responde "nao foi possivel verificar" sem reiniciar |

### Segundo bug de bancada (2026-12-08) - `/ota` real contra a release v1.7.1

Depois de a 1.7.0 estar na placa, um `/ota` de verdade consultou o GitHub com sucesso
(`Nova versao disponivel: v1.7.1 (instalada: 1.7.0)`) e **falhou na instalacao**.

- **Causa**: `checkVersion()` persiste `asset["url"]`, o endpoint **de asset da API**
  (`api.github.com/repos/<dono>/<repo>/releases/assets/<id>`). Essa URL so devolve o binario quando o
  cliente pede `Accept: application/octet-stream`; sem o cabecalho a API responde **200 com 1.477 B de
  JSON** de metadados, e o `Update` recusou por tamanho (`OTA_MIN_IMAGE_BYTES` = 256 KiB). Confirmado do
  PC no mesmo asset: sem `Accept` -> 1.477 B; com `Accept` -> 1.064.112 B.
- **Correcao**: `Accept: application/octet-stream` quando o host e' `api.github.com` (o endpoint estavel
  `github.com/.../releases/download/<tag>/<asset>` nao precisa dele) e **fallback** para
  `OTA_FIRMWARE_URL` (endpoint estavel) quando o estado nao tem a URL do asset.
- **Prova em placa**: o mesmo URL travado no estado passou a gravar a imagem
  (`OTA: http=200`, `OTA: imagem gravada (1064112 B)`) e o reboot entrou em `app1` com `boot_reason=9`;
  o download levou **~45 s** (CDN do GitHub, contra 85 s do host do Telegram).
- **Atencao**: o binario publicado como asset da v1.7.1 foi construido **antes** desta correcao; um
  aparelho rodando exatamente aquele asset falharia no proximo `/ota`. O build deste repositorio (com a
  correcao, `fw=1.7.1`) e' o que deve ser gravado/publicado.

### Limitacoes registradas

- **Consulta real ao GitHub**: **exercitada em 08/12/2026** contra a release v1.7.1 - `checkVersion`
  devolveu `Newer`, localizou `MoniDG.bin`, o download gravou 1.064.112 B e o aparelho reiniciou em
  `app1`. O caso "sem release" (HTTP 404 -> `Unknown`) segue previsto e nao instala nada.
- **Sem rollback automatico** (ver delta 6).
- O download de 1 MB levou **~85 s** (host de arquivos do Telegram, TLS no ESP32); um asset do GitHub/CDN
  tende a ser mais rapido.
- A imagem instalada por OTA foi construida antes do ajuste do `FIRMWARE_STAGE`, entao o banner dela
  ainda diz "Etapa 11" - apenas cosmetico; a versao (`1.7.0`) e' o dado que conta.
- `/ota force` nao foi exposto: `tg_commands.h` (copia identica) reconhece apenas `/ota`; a politica pura
  `ota_version::shouldInstall(..., force)` ja suporta o modo forcado quando o comando for estendido.


Convencao de fim de linha e verificacao por hash. Os arquivos criados nesta migracao
(`include/config.h`, `src/main.cpp`, `src/input_monitor.*`, docs) usam CRLF; os arquivos **copiados** das
origens mantem os bytes originais - e eles nao sao todos LF (`types.h`, `tb_queue.h`, `time_source.h` e
`state_store.h` sao LF; `env_tag.h`, `status_msg.h`, `tg_updates.h`, `telegram_ca.h` e outros sao CRLF).

**Descoberta da Etapa 10:** com `core.autocrlf=true` o Git convertia CRLF -> LF ao gravar o blob, entao
sete copias cujo original e CRLF NAO batiam com a origem mesmo com o arquivo de trabalho identico. A
correcao foi travar a conversao por caminho em `.gitattributes` (`-text` em cada arquivo copiado) e rodar
`git add --renormalize include`.

Verificacao correta (blob do repositorio vs bytes crus da origem, nunca o arquivo de trabalho):
`git rev-parse :<arquivo>` e comparar com `git hash-object --no-filters <origem>/<arquivo>`. Resultado
atual: **15 dos 16 arquivos copiados batem**; a unica excecao e `input_group.h`, que tem o delta
documentado da Etapa 5 (`inputLogicalLevel()`). Os adaptados (`src/state_store.cpp`, `src/tb_queue.cpp`,

## Etapa 13 - Integracao e regressao

Escopo do plano: provar que as 12 etapas funcionam **juntas** - compilacao limpa, reboots, servicos
indisponiveis, nenhuma regressao funcional - e observar o conjunto por um periodo longo. A matriz
completa, com o que ja esta provado e o que falta, fica em `docs/ETAPA13_CHECKLIST.md`; o passo a passo
executavel fica em `docs/ETAPA13_ROTEIRO_BANCADA.md`.

### Compilacao

| Item | Comando | Resultado |
|---|---|---|
| Build limpo (do zero) | `pio run -t clean` + `pio run` | **SUCCESS em 51 s, 0 warnings, 0 erros** - 1.057.849 B (67,3%), RAM 50.712 B (15,5%) |
| Harness host | `g++ -std=c++1z -Wall -Wextra -Iinclude -I<ArduinoJson>` | **782 verificacoes, 0 falhas** |
| Origem intacta | `pio run -e nodemcuv2` no `Monitora_DG` | **SUCCESS** - 511.019 B (48,9%), RAM 48.168 B (58,8%) |

### Ensaio prolongado - 2 h em placa real (2026-12-08)

Janela `19:10:47` -> `21:10:47` (7200 s), uptime `116.629` -> `7.302.654` ms, **6.268 linhas**
(6.255 com carimbo), captura sem resetar a placa.

| Metrica | Resultado |
|---|---|
| Reinicios | **0** - nenhum banner de boot; uptime monotonico, **0 quedas de carimbo** |
| Watchdog / panic | **0** |
| Fila e historico | `gaps=0` nos **120** diagnosticos; `pending.bin` constante em 4 B (0 registros) - a fila nunca acumulou |
| Sistema de arquivos | **0** erro de VFS/FS |
| Heap | minimo por faixa de 20 min entre **141.340 B e 144.108 B**; minimo global **108.424 B** nos primeiros minutos (pico de TLS do boot). **Sem deriva** |
| Maior intervalo do loop | **9.469 ms**; 332 avisos de `amostragem atrasada` (~1 por ciclo de `getUpdates`, 316 polls OK) |
| Telegram | **316 ok / 3 falhas (0,94%)** - todas `start_ssl_client: -1` (CONNECT_FAIL ~2 s) em 389 s, 2.367 s e 3.054 s; recuperadas no ciclo seguinte, sem reinicio e sem perder comando |
| ThingsBoard | **0 tentativas de conexao em 2 h** (sessao MQTT nunca caiu), **4** chamadas de servico da fila com `ok=1`, **0** falhas de publish |
| Eventos de entrada | nenhum no periodo (entradas estaveis), como esperado |

### Indisponibilidade de rede real (09/12/2026, 900 s, 07:44-07:59)

Evento nao induzido: queda de energia (boot #24, `POWERON_RESET`, sessao anterior de **5.104 s**) seguida,
aos ~378 s, de uma indisponibilidade de rede de ~90 s que derrubou DNS, Telegram e Wi-Fi.

Comportamento correto observado:

| Item | Evidencia |
|---|---|
| Queda de energia | `BOOT: registro #24 \| execucao anterior: sim (5104s, heap 195584, min 118340, rssi -64)`, `boot_reason=1 (Energizacao)`, aviso id=920 e o anterior (912) apagado |
| Relogio | `RELOGIO: sincronizado via NTP` e `HISTORICO: timestamps de sessao convertidos para Epoch` (`ordem=ok`, ts=1796813068233) |
| ThingsBoard fora do ar | DNS de `mqtt.datalog.top` falhou 3x; backoff **10 -> 20 -> 40 s**; reconectou em **2,25 s** quando a rede voltou |
| Telegram fora do ar | 5 `CONNECT_FAIL` (`start_ssl_client: -1`, ~2 s), sempre recuperados no ciclo seguinte |
| Wi-Fi | 2 quedas (`REDE: sem conexao (status=DISCONNECTED)`), reconexao em **4,6 s** e **10,5 s**; aquisicao continuou |
| Integridade | `pending.bin` voltou a 4 B (0 reg), `gaps=0`, sem reinicio por watchdog em nenhum momento |

Achados (detalhe e severidade em `docs/ETAPA13_CHECKLIST.md`, secao 7):

- **F1 (P2) - falha de DNS bloqueia o loop por 13-15 s**: `WiFiClientSecure::connect()` resolve por
  `hostByName()` e, sem internet, espera o timeout do lwIP. As 3 tentativas custaram **13,3 / 14,0 /
  6,9 s** e cegaram a amostragem por **15,4 / 14,0 / 7,0 s** (`LOOP: maior intervalo = 15444 ms`). E'
  pior que qualquer bloqueio em operacao normal (~9,5 s) e o core 2.0.17 nao oferece
  `WiFi.setDnsTimeout()`. **Corrigido**: `include/tb_backoff.h` guarda a politica pura e, quando a
  tentativa de conexao durou >= `MQTT_SLOW_FAIL_MS` (5 s), o espacamento **salta direto ao teto de
  60 s** em vez de dobrar 5 -> 10 -> 20. Coberto por `testMqttBackoff()` (11 verificacoes) e provado em
  placa nos dois caminhos (rapido: 5/10/20/40 s; lento: `falha lenta (2013ms); proxima tentativa em
  60000ms`, uma unica tentativa em 40 s).
- **F2 (P3) - linhas `[E][vfs]` em todo boot**: `reset()` + `begin()` removia e recriava `pending.bin`
  (o `open()` falhava e logava) e `remove()` de `state.tmp`/`pending.tmp` ausente tambem loga - e
  `LittleFS.exists()` nao resolve, porque abre para leitura e loga igual. **Corrigido** com
  `TbQueue::resetToEmpty()` (um open `"w"` que trunca e grava o cabecalho) e com
  `include/fs_scratch.h` (`removeScratchFile()` cria com `"w"` e remove em seguida). Evidencia: boot com
  **0 linhas `[E]`**, mantendo aviso de boot, drenagem da fila e TB conectado.
- **F3 (P3)** - ruido do driver (`sta is connecting, return error`, `begin(): connect failed!`) quando o
  retry coincide com uma tentativa em curso; nao afetou a reconexao.
- **F4/F5 (informativos)** - sem particao de coredump na tabela aprovada; `ssl_code` 48 -> 49 e' o ultimo
  codigo interno do core e nao teve efeito (todas as chamadas responderam `http=200`).



- **A entrega ao ThingsBoard nao e' observavel pelo Serial**: `Telemetry::publishHeartbeat()` e
  `publish()` nao logam sucesso nem falha - comportamento **identico ao da origem**, portanto paridade e
  nao regressao. A verificacao real e' no ThingsBoard (`last_alive`, `uptime` e `wifi_rssi` devem ter
  carimbo dos ultimos minutos). Sugestao para a Etapa 14: uma linha deduplicada (ex.: 1 a cada 10
  heartbeats) para tornar o caminho observavel no log.
- **O loop fica ~9,5 s cego durante as chamadas de rede (TLS)**, o mesmo bloqueio da origem. Com
  amostragem nominal de 100 ms, pulsos mais curtos que isso dentro da janela de bloqueio podem ser
  perdidos - limitacao do conjunto, registrada para o encerramento.
- **A linha visual de LEDs podia fechar no estado errado** (achado **F7** dos ensaios de 09/12): o snapshot
  da queda, capturado no instante da falta e confirmado so depois da carencia de 15 s, era enfileirado
  **pelo fim** da fila, atras dos estados que o ATS ja tinha estabilizado - a ultima mensagem do chat
  terminava mostrando o instante da queda. **Corrigido na 1.7.3**: `VisualQueue::pushFront()`
  (`include/types.h`) + `enqueueVisualFront()` (`src/main.cpp`) colocam o snapshot retro-datado no inicio e,
  com a fila cheia, recusam esse snapshot (`dropped`) em vez do estado atual. Coberto por
  `testVisualQueue()` (**577 verificacoes, 0 falhas**) e provado em placa no reteste de 09/12 10:01-10:08
  (`snapshot da queda coalescido (dropped=4)`, fila drenada em ordem ate `id=985` = estado atual).
  **Refinamento (09/12 11:39, 1.7.5)**: com a fila VAZIA o snapshot retro-datado fazia o espelho REGREDIR -
  "rede disponivel" e "alimentacao pela rede" caindo juntas produzem um snapshot "tudo apagado" que so' e'
  confirmado 15 s depois, quando o chat ja mostrava o offgrid ligado, e ele substituia a linha correta.
  `visualBackDatedAccepted()` (`include/tg_maint.h`) so' aceita o snapshot quando **ha transicao mais nova
  esperando**; com a fila vazia ele e' descartado (e' historia, nao espelho de estado).
  **Substituido no achado F33 (checklist, secao 16)**: com a espera do F16 a premissa "fila vazia => chat
  ja' mostra o estado atual" deixou de valer e o descarte passou a esconder a FALTA; a regra agora e'
  `visualEnqueuePlan()`.
- **O poll do Telegram nao espacava as falhas** (achado **F6** dos ensaios de 09/12): com o Wi-Fi de pe e o
  DNS morto cada `getUpdates` custava ~14,0 s e o poll continuava tentando a cada 20 s - o loop ficou cego
  em ~56 % de uma janela de 273 s, com pior intervalo de **28.118 ms**. **Corrigido na 1.7.3**:
  `include/tg_poll_backoff.h` (puro, mesma forma do `tb_backoff.h`) e `pollDelayMs_` em `Telegram` - falha
  lenta (>= 5 s) salta ao teto de 60 s, falha rapida dobra 20 -> 40 -> 60 s e o sucesso volta a 20 s; log
  novo `TG POLL: falha lenta (...)`. Coberto por `testTelegramPollBackoff()` e **provado em placa** na
  reexecucao de 09/12 10:32-10:40 (3 polls espacados de 74 s, `TG POLL: falha lenta (14048ms; DNS/rota);
  proximo poll em 60000ms`). O harness ficou em 588 verificacoes nesta etapa.
- **A FALTA e o RETORNO de uma mesma indisponibilidade se cancelavam** (achado **F11**): o notificador
  guardava UM evento pendente e derivava a direcao do estado ATUAL no momento do envio; com o par inteiro
  dentro de uma queda de Wi-Fi o RETORNO sobrescrevia o instante da FALTA e o coalescing descartava os
  dois (nada aparecia no chat). **Corrigido na 1.7.4**: `include/tg_event_queue.h` (puro) com duas
  posicoes, cada uma com direcao e instante; `PersistedState` cresceu de 764 para **776 B** (prefixo
  exato mantido, `kLegacySizes` ganhou 764) e `startSequence()` passou a usar a direcao do evento.
  Coberto por `testTgEventQueue()` (27 verificacoes) + a migracao do layout novo.
- **Os retries da notificacao nao tinham "falha lenta"** (achado **F15**): cada tentativa com o DNS morto
  custa ~14 s e a curva 3/6/12/24 s mantinha a sequencia insistindo - a FALTA levou **121 s**
  (`total=121176ms`) e o pior intervalo do loop voltou a 28.241 ms por retry empilhado com o TB.
  **Corrigido na 1.7.4**: `nextTelegramRetryDelay()` em `include/tg_poll_backoff.h` (falha >= 5 s salta ao
  teto de 60 s), alimentada pela duracao real da requisicao (`Telegram::lastRequestDurationMs()`).
  Coberto por `testTelegramRetryBackoff()` (13 verificacoes).
- **O aviso de RETORNO passou a publicar a duracao da queda** (1.7.5): `PersistedState::lastFallTs`
  (apensado) guarda o instante da FALTA confirmada e `formatEventElapsed()`
  (`include/event_duration.h`, puro) produz "3d 20h 36m 59s" com o `formatUptime()` do arquivo copiado
  `status_msg.h`. O aviso ganhou a linha `Duração: ...` e o texto simplificado que substitui a mensagem
  depois do apagamento do sticker (`💡Energia voltou em 09/12/2026 10:08, após 3d 20h 36m 59s`) preserva
  a informacao. Como esse texto nao cabe nos 44 B de `StickerEvent::shortText` e aumentar aquele array
  deslocaria o layout persistido, ele vive em `StickerLongTextStore` (apensado, indexado pelo `textId`,
  com o `shortText` como fallback): `sizeof(PersistedState)` foi de **776 para 1244 B**, ainda como
  prefixo exato do anterior (`kLegacySizes` ganhou 776). Duracoes impossiveis de medir (epoch x millis,
  `LostSession`) sao **omitidas**, nunca inventadas. Coberto por `testEventDuration()` e
  `testStickerLongText()`.
- **A linha visual entrava no chat antes do aviso da queda** (achado **F16**, validacao em placa da 1.7.5,
  09/12 13:27): o espelho `⚪ ⚪ 🟡 ⚪` era publicado assim que a transicao composta era confirmada, ~20 s
  **antes** do "FALTOU LUZ!" (o aviso so' sai quando a carencia de 15 s confirma a queda). **Corrigido na
  1.7.6**: `visualHoldPending(fallGraceActive, sequenceInFlight)` (`include/tg_maint.h`, puro) faz a linha
  esperar a carencia e a sequencia; `serviceVisualNotice()` registra `TG: LEDs aguardando o aviso da queda`
  uma vez por espera e a fila visual continua intacta (drena em ordem quando a sequencia termina).
  Coberto por `testVisualSendDecision()` (+4 verificacoes).
- **"Falha lenta" era medida pela duracao total da chamada** (achado **F17**, 09/12 13:30): um
  `deleteMessage` gastou 2 s no handshake e 6 s sem resposta (`NO_DATA_TIMEOUT`, `ssl_code=48`) e o criterio
  `duracao >= 5 s` o tratou como DNS/rota mortos, saltando o retry para **60 s** - a FALTA saiu com
  `total=76609ms` num link que respondia normalmente na tentativa seguinte. **Corrigido na 1.7.6**:
  `telegramSlowConnect(connectDurationMs)` (`include/tg_poll_backoff.h`, puro) decide pelo tempo da
  **conexao** (DNS + handshake), medido por `Telegram::lastConnectDurationMs()` em volta de
  `ensureConnection()`; `nextTelegramPollDelay()`, `nextTelegramRetryDelay()`,
  `TelegramNotifier::scheduleRetry()` e `telegramRetrySchedule()` passaram a receber essa medida e os logs
  mostram `conexao=Nms`. O caso do F6 (DNS morto, ~14 s dentro do `hostByName()`) continua saltando ao
  teto. Coberto por `testTelegramPollBackoff()` e `testTelegramRetryBackoff()` (+7 verificacoes).
- **Comandos: `/ota force` e `/help`** (1.7.7): o parser puro `include/tg_commands.h` passou a separar o
  TOKEN do comando dos argumentos, como o `parseTgCommand()` do `MoniRes_ESP32`: `/ota` aceita **apenas**
  `force` (qualquer outro argumento invalida o comando) e o par `/help | /h` foi adicionado. O flag segue
  por `Ota::checkVersion(remote, url, force)` ate' a funcao pura `ota_version::shouldInstall()`, entao a
  reinstalacao de uma versao igual/anterior nao muda nada no layout persistido (o pedido gravado continua
  sendo o mesmo: URL do asset + marcador de boot). A lista do `/help` (`buildHelpMessage()`, em
  `include/status_msg.h`) e' conferida pelo harness contra o parser, para as duas nunca divergirem.
- **Aviso de boot por ambiente e `/s` ampliado** (1.7.7): em PRODUCAO (`TEST_MODE` false) o aviso do
  Telegram ficou reduzido a tres linhas (`MoniDG reiniciado` / `Motivo:` / `Firmware:`) e o banner completo
  ficou restrito ao modo de TESTE. Nada se perdeu: motivo do boot, execucao anterior ("Rodou antes", do
  registro de boot em NVS), rede (IP/RSSI), heap, hora e os quatro estados passaram para o `/s`
  (`StatusInfo` + `buildStatusMessage()`, ambos puros e cobertos pelo harness), junto com o contador de
  boots. A nota `OTA: tentativa falhou` continua aparecendo nos dois modos: e' um evento operacional.
- **Pendencias de integracao** (todas executaveis por `docs/ETAPA13_ROTEIRO_BANCADA.md`): publicar a
  release `v1.7.7` com `dist/MoniDG.bin` (**1.070.688 B**), repetir a Fase 3 para confirmar F11 e F15 em
  placa e a Fase 6 para conferir a duracao no chat, a ordem aviso -> espelho (F16) e os comandos novos.
  Executados em
  09/12/2026: release v1.7.3 publicada e
  instalada por `/ota`; internet fora do ar (08:24-08:39 e 10:32-10:40); Wi-Fi fora do ar (09:17-10:08, 4
  quedas); **queda de energia (10:57-11:01, boot #38)**; a regressao de `/s`, `/reboot`, `/ota` e das
  entradas com a carencia de 15 s (08:57-09:04); e a regressao de 13:26-13:30 com a 1.7.5, que provou a
  duracao no chat (`após 1m 1s`) e expos F16/F17. Harness host: **829 verificacoes, 0 falhas**.


`src/time_source.cpp`, `src/telegram.cpp`) divergem de proposito e tem os deltas listados por etapa.

## Rodada final para producao (12/12/2026) - achado F37

Delta desta rodada (detalhes em `docs/ETAPA13_CHECKLIST.md` secao 21 e riscos/decisoes em
`docs/PENDENCIAS_PRODUCAO.md`). Nenhum layout persistido mudou.

| Arquivo | Delta | Motivo |
|---|---|---|
| `src/ota.cpp` | download em duas etapas (`HTTPC_DISABLE_FOLLOW_REDIRECTS` + `getLocation()` + `OTA_MAX_REDIRECTS`), token so' na origem; consulta em HTTP/1.0 com `OtaBody::effectiveCap()/classify()`; leitura do download limitada ao restante do `Content-Length`; selecao do asset exige uma unica ocorrencia e valida `OTA_ASSET_URL_MAX` | F37a-F37d |
| `include/config.h` | `OTA_MAX_REDIRECTS`, `TELEGRAM_OTA_FORCE_CONFIRM_MS`, `BENCH_FEATURES` (false); remocao de `FIRMWARE_STAGE` | F37e/F37j/F37k |
| `include/tg_commands.h` | `TgCommand::OtaForceConfirm` (`/ota force ok`), comparacao de argumentos por token (`sameTokens`) e `otaForceConfirmValid()` (pura) | F37e |
| `include/telegram.h`, `src/telegram.cpp` | flag de confirmacao do `/ota force`, politica `Connection: close` aplicada, comentario da ancora removido | F37e/F37g |
| `src/main.cpp` | `/ota force` em dois passos + validacao de `OTA_ASSET_URL_MAX`, `printHistory()` limitado (`HISTORY_DIAG_MAX`/`HISTORY_DIAG_FULL_SCAN`) e sem a chamada no `onTimeSynced()`, uptime do `/s` pelo `esp_timer_get_time()`, log da troca de ambiente sem underflow, remocao de `FIRMWARE_STAGE` do banner | F37d/F37f/F37h/F37i |
| `include/credentials.h`, `include/secrets.h.example` | remocao de `ACTIVE_TELEGRAM_CHAT_ID2`/`TELEGRAM_CHAT_ID2_*` | F37k |
| `include/status_msg.h` | `/help` lista `/ota force ok`; `formatUptimeSeconds()` e `StatusInfo::uptimeSeconds` para o uptime do `/s` sem o limite de 49,7 dias | F37e/F37f |
| `test/host/test_logic.cpp` | `/ota force ok` e invalidos, `testOtaForceConfirmation()`, `/help` atualizado | F37e |
| `tools/test_host.ps1` | **novo**: compila/executa o harness em `%TEMP%` com deteccao real de compilador de host | F37l |
| `docs/PENDENCIAS_PRODUCAO.md` | **novo**: pre-voo de producao, riscos aceitos e pendencias de validacao | - |

> O harness compilou sem avisos (`-c`, g++ 8.4 do ESP32, C++17), mas nao foi executado nesta maquina:
> nao ha compilador de host (ver F37l). `pio run`: SUCCESS, 0 warnings, Flash 1.069.753 B (68,0%),
> RAM 51.632 B (15,8%).

### Ajustes de produto (12/12/2026) - /s e /ota force

| Arquivo | Delta | Motivo |
|---|---|---|
| `include/types.h` | `PersistedState::powerSince` (apendado no fim; `sizeof` 1636 -> 1644) | duracao do estado atual no /s |
| `include/state_store.h` | `1636` em `kLegacySizes` | migracao de um state.bin de 1.8.0 |
| `include/session_lifecycle.h` | rebaixa `powerSince` (SessionMillis -> LostSession; Epoch permanece) | regra de sessao |
| `include/status_msg.h` | `StatusInfo::stateSinceText`; ultima linha do /s vira `Estado inalterado por ...`; `/help` com prazo de 30 s | pedido de produto |
| `src/main.cpp` | `powerSince` nos caminhos de transicao/boot/ambiente, resolucao no sync, duracao no /s; `/ota force` consulta a release antes de armar e mostra as duas versoes; janela de 30 s | pedidos de produto |
| `include/config.h` | `TELEGRAM_OTA_FORCE_CONFIRM_MS` 120000 -> 30000 | 30 s |
| `test/host/test_logic.cpp` | layout 1644 + prefixo 1636, `powerSince` no rebaixamento, linha nova do /s, janela de 30 s | cobertura |

### `/s` sem resposta (12/12/2026)

| Arquivo | Delta | Motivo |
|---|---|---|
| `src/main.cpp` | `sendCommandReply()` (usado por `/s` e `/help`) guarda a resposta num slot de RAM quando o envio falha de forma transitoria; `servicePendingReply()` reenvia no loop, antes da faixa, com o mesmo gate de backoff; log `TG POLL: adiado (fase/notificando/retry)` a cada 15 s | o comando ja' tinha sido consumido e a resposta nao era retentada (risco aceito); o poll adiado nao deixava rastro |

### Mensagens enxutas (12/12/2026)

| Arquivo | Delta | Motivo |
|---|---|---|
| `include/status_msg.h` | `StatusInfo::previousRun`/`clockText` removidos; `buildStatusMessage()` sem `Rodou antes` e `Hora` | pedido de produto: as duas linhas saiam sempre como `0h 00m / RSSI 0` e `sem NTP` |
| `src/main.cpp` | `formatPreviousRun()` removido; `buildBootText()` (modo teste) sem `Rodou:`/`Hora:`; `/s` sem os dois campos | pedido de produto |
| `src/telegram.cpp` | `ssl_code` so' imprime valor NEGATIVO (erro mTLS); sucesso sai `ssl_code=ok` | o core guarda o descritor do socket em `lastError()` (48/49), o que parecia erro de TLS |
| `test/host/test_logic.cpp` | `testStatusMessage` confere a AUSENCIA das duas linhas | cobertura |




