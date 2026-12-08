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

- `include/config.h` substitui aliases ESP8266 por GPIO25/26/32/33, com active-high, inversoes
  individuais configuraveis e os intervalos originais (100/150/400/1000 ms).
- `include/input_monitor.h` e `src/input_monitor.cpp` implementam a camada `pinMode(INPUT)` /
  `digitalRead()` no ESP32 e mantem `InputGroup` como portao do snapshot composto. A funcao pura
  `inputLogicalLevel()` torna a inversao host-testavel.
- `src/main.cpp` inicializa o monitor, amostra a cada 100 ms e so loga transicoes quando os quatro
  canais estao settled. Apos timeout de estabilizacao, o primeiro snapshot composto assentado e
  baseline de boot, nao transicao.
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

Convencao de fim de linha (importante para a verificacao por hash): os arquivos copiados da origem
mantem **LF**, para que o SHA-256 continue comparavel ao `Monitora_DG`; os arquivos criados nesta
migracao (`include/config.h`, `src/main.cpp`, `src/input_monitor.*`, docs) usam CRLF. Converter um
arquivo copiado para CRLF muda todos os bytes e invalida a comparacao - aconteceu durante este ensaio
e foi revertido: `types.h`, `tb_queue.h`, `time_source.h` e `state_store.h` voltaram a bater SHA-256
com a origem.
