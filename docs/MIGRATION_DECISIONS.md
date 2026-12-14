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
- **Mudanca posterior: LEDs indicadores fisicos (GPIO16..19)**: quatro LEDs no gabinete espelham o
  `PowerState` confirmado (o mesmo da faixa do Telegram e do ThingsBoard), com `include/led_indicators.h`
  (mascara/nivel puros, cobertos por teste host) e `src/led_indicators.cpp` (escrita de GPIO, so quando a
  mascara muda). Nao ha impacto em `state.bin`/`pending.bin` nem no contrato de comunicacao.
- **Mudanca posterior da interface de campo (PC817C)**: a deteccao de 220 V deixou de ser feita por rele
  mecanico (fechado -> 3,3 V no GPIO) e passou a modulos optoacopladores PC817C, que entregam 3,3 V
  quando **nao** ha tensao na entrada. A interface ficou eletricamente ACTIVE-LOW e as quatro inversoes
  passaram a `true` em `include/config.h`; a normalizacao continua concentrada em `inputLogicalLevel()`,
  e `PowerState`, debounce, carencia, `state.bin` e `pending.bin` nao mudaram. Ver
  `docs/HARDWARE_OTA_DECISIONS.md`.

## Decisoes herdadas do MoniRes_ESP32 (referencia para as etapas seguintes)

O responsavel definiu (2026-12-06) que, **em caso de duvida**, a implementacao de referencia e a do
`MoniRes_ESP32`. As escolhas abaixo ficam registradas agora e serao aplicadas nas etapas indicadas;
nenhuma delas altera as regras funcionais invariaveis deste projeto.

1. **Acesso a Telegram e ThingsBoard (Etapas 9-11)**: `WiFiClientSecure` + `setCACert()` com a CA
   embutida em header proprio (padrao `telegram_ca.h`, `tb_ca_cert.h`, `github_ota_ca.h`).
   **Nao se usa `setInsecure()`**: certificado, hostname e SNI sempre validados. No ESP8266 atual o
   ThingsBoard usa `setInsecure()`; no ESP32 isso sera endurecido, nao relaxado.
2. **`secrets.h` (Etapas 8-10)**: um unico `include/secrets.h` (nao versionado) com valores
   `constexpr char ...[]`, modelo versionado em `include/secrets.h.example` usando placeholders
   `COLOQUE_...`, e um `include/credentials.h` que deriva `ACTIVE_*` de um unico `USE_TEST_ENDPOINTS`
   via `selectValue()`/`constexpr`, mais os helpers `*Pending()` que impedem tentar conectar com
   credencial nao preenchida. Adaptacao necessaria: no `MoniRes` o seletor deriva de `OPERATION_MODE`;
   aqui o seletor continua sendo o `TEST_MODE` do `Monitora_DG` (uma unica chave, em `config.h`).
3. **LittleFS (Etapa 6, concluida)**: `LittleFS.begin(false)` (nunca formata automaticamente),
   `board_build.filesystem = littlefs` + `partitions.csv` + `pio run -t uploadfs` documentado na
   primeira gravacao, espaco livre por `totalBytes()`/`usedBytes()` (nao pelo `FSInfo` depreciado) e
   leitura de volta do que foi gravado. A arquitetura de dados continua a do `Monitora_DG`: `state.bin`
   (temporario + rename) e `pending.bin` append-only, **sem CRC e sem slots A/B**.
4. **Motivo de boot (Etapas 9/12)**: adotar o padrao do `MoniRes`: `ResetCause` com os mesmos valores
   numericos de `esp_reset_reason_t`, codigos `BOOT_REASON_*` estendidos (brownout, task watchdog,
   interrupt watchdog, OTA) e classificacao PURA testavel no host. O marcador de OTA vai para a NVS
   (`Preferences`, `ota_marker` - dois marcadores: `request` com `force` e `applied`), nao para o
   LittleFS. O `classifyBootReason()` por string do `Monitora_DG` (que depende de
   `ESP.getResetReason()`) sera substituido; o codigo numerico publicado em `reboot_reason` continua o
   mesmo contrato de telemetria.
5. **Diagnostico de heap (Etapas 9-12)**: no lugar do `heap_diag.h`/BearSSL (`getMaxFreeBlockSize`,
   `getHeapFragmentation`, stack thunk), usar `ESP.getFreeHeap()`/`ESP.getMinFreeHeap()` como no
   `MoniRes`, junto do uptime e do RSSI ja registrados.
6. **OTA (Etapa 12)**: protocolo do `github_ota` do `MoniRes`: CA propria, um `WiFiClientSecure` por
   salto de redirecionamento, endpoint estavel do asset, checagem de versao e **opcao `force`**
   (`/ota force`), com o marcador persistido em NVS para nao repetir a tentativa em ciclo. A tabela de
   particoes do projeto continua a aprovada na Etapa 2 (`docs/HARDWARE_OTA_DECISIONS.md`).

## Etapa 6 — persistencia LittleFS

- `partitions.csv` aplicado ao build com a tabela aprovada na Etapa 2. Detalhe tecnico descoberto e
  registrado: no core Arduino 2.0.17 o `LittleFS.begin()` monta a particao de label **`spiffs`**
  (`libraries/LittleFS/src/LittleFS.h`), portanto nome e subtipo da particao de dados sao `spiffs`.
  Usar `littlefs` como nome/subtipo faria a montagem falhar - e, pela regra de nunca formatar
  automaticamente, o dispositivo operaria sem persistencia.
- `src/state_store.cpp` e `src/tb_queue.cpp` portados; `include/tb_queue.h` e `include/time_source.h`
  copiados identicos; `src/time_source.cpp` portado como dependencia de compilacao de `tb_queue.cpp`
  (o aceite de timestamps continua na Etapa 7).
- Adaptacoes registradas em `docs/TRACEABILITY.md` (dois deltas em `state_store.cpp`, um em
  `tb_queue.cpp`, um comentario em `time_source.cpp`). Nenhuma muda o formato persistido nem a
  politica: sem CRC, sem A/B, sem formatacao automatica, sem descarte silencioso.
- `include/config.h` recebeu somente o necessario desta etapa: `NTP_SERVER`/`TZ_BRASILIA`, os quatro
  caminhos de arquivo e `TB_LOG_BUDGET_BYTES`. `ENV_TAG_FILE`, as constantes de Telegram/ThingsBoard e
  `TB_HEAD_SAVE_EVERY` chegam com as etapas de credenciais/telemetria.
- `src/main.cpp` virou alvo de bancada da persistencia: monta o FS (sem formatar), carrega o estado,
  recupera `pending.bin`, persiste cada transicao confirmada (evento antes de `state.bin`) e imprime o
  uso do filesystem a cada 60 s. Falha de armazenamento nao interrompe a aquisicao dos GPIOs.
- Validacao: `pio run` SUCCESS (426.817 B de 1.572.864 B no slot de 1,5 MiB; RAM 8,2%);
  `pio run -t buildfs` SUCCESS com `littlefs.bin` de 917.504 B (896 KiB); `partitions.bin` decodificado
  confere offsets/subtipos. Harness host: **440 verificacoes, 0 falhas**.
- Pendente: ensaio de bancada (queda de energia durante `append`/rename, falta de espaco, `state.bin`
  de tamanho desconhecido, migracao de formato) e o teste real de OTA/rollback. O upload do FS foi
  executado na placa real em 2026-12-08 e a montagem/persistencia foram confirmadas pela serial
  (ver `docs/TRACEABILITY.md`).
- Bancada (2026-12-08): banner de boot com a identidade da imagem (`FIRMWARE_VERSION`, `DEVICE_ID`,
  chip, slot OTA, MD5 do sketch, MAC, motivo do reset, heap, mapa de GPIOs e temporizacao) e
  `pending.bin` criado com o header `RDG2` no boot, com o tamanho real do arquivo impresso no
  diagnostico. Medido na unidade: **8 MiB de flash** (a tabela aprovada de 4 MiB permanece; a decisao
  de usar o restante fica pendente). O mute do log `vfs` do core nao e possivel pelo firmware.

## Etapa 7 — relogio e timestamps (TsKind)

- `include/time_source.h`, `src/time_source.cpp` e `include/tb_queue.h` **nao foram alterados**: o
  codigo de relogio do `Monitora_DG` (`configTzTime`/`time`/`localtime_r`) existe no core ESP32 2.0.17,
  entao a adaptacao de NTP e de API e nenhuma. O que mudou e o que o firmware FAZ com o `TimeSource`.
- A regra do reboot vive numa funcao pura compartilhada, `include/session_lifecycle.h`
  (`demoteSessionTimestamp`/`demotePersistedSessionTimestamps`). O `Timestamp` nao guarda de qual sessao
  veio, apenas o `TsKind`, portanto o chamador garante que so carimbos lidos do armazenamento passem
  pelo rebaixamento. Em `setup()` a ordem e obrigatoria: `load()` -> rebaixar -> `adoptBaseline()`.
- Nada e automatico por heranca: `invalidateSessionTimestamps()` no boot e
  `resolveSessionTimestamps(timeSource, persisted.tbLogHead)` no primeiro sync sao chamados
  explicitamente. Na Etapa 6 eles nao eram - e `TimeSource::update()` nunca era chamado, ou seja, a
  sincronizacao jamais aconteceria mesmo com Wi-Fi.
- Fila: registros ja publicados (`index < tbLogHead`) nunca sao reconvertidos, e `tbLogHead` e limitado a
  `tbQueue.count()` no boot (head alem do fim so vem de fila truncada/apagada).
- Seed de bancada (`BENCH_EPOCH_SEED_S` e `BENCH_EPOCH_SEED_DELAY_MS`, ambos **0 = desligado**): nao
  toca o `TimeSource`; apenas semeia o relogio do sistema para que `update()` percorra o caminho real,
  antes de o Wi-Fi da Etapa 8 existir. E evidencia de bancada (o banner avisa) e tem de ficar em 0 em
  qualquer gravacao de campo. Desde a 1.8.0 a semeacao so' existe com `BENCH_FEATURES = true`
  (`include/config.h`); com `false` o compilador elimina o caminho.
- Diagnostico permanente nesta etapa (nao e codigo de producao): `printClock()`, `printHistory()` com
  `kind`, `ts` publicado e checagem de ordem do arquivo inteiro, e a linha `ESTADO: alive/tg.timestamp`
  emitida na sincronizacao. O envio real (payload MQTT) continua na Etapa 9.

## Etapa 8 — Wi-Fi nao bloqueante

- `TEST_MODE` (`include/config.h`) continua sendo a UNICA chave de ambiente, herdada do `Monitora_DG`
  sem mudanca de significado. `include/credentials.h` deriva `ACTIVE_WIFI_SSID/PASSWORD`,
  `ACTIVE_TB_ACCESS_TOKEN`, `ACTIVE_TELEGRAM_*` e `ACTIVE_ENV_TAG` de `selectCredential()`/
  `envTagForMode()` (`env_tag.h`), e oferece `hasPlaceholderPrefix()`/`*Pending()`.
- `include/secrets.h` nao e versionado; o modelo `include/secrets.h.example` (versionado) usa
  placeholders `COLOQUE_`. O repositorio **so compila depois de o `secrets.h` existir** (copie o modelo).
  Com credencial pendente o firmware nao tenta conectar e o Serial avisa.
- Porte do `WiFiManager` com UMA adaptacao obrigatoria: `WiFi.persistent(false)` nao existe no core
  ESP32 2.0.17 (`WiFiSTA.h`); no ESP32 a gravacao em NVS e opt-in, entao a garantia de nunca persistir
  credenciais no chip continua valendo. O resto (modo STA, `setAutoReconnect`, retentativa por
  temporizador) e o mesmo da origem.
- `update()` e chamado a cada `loop()` e nunca espera conexao: `WiFi.disconnect(false)` + `WiFi.begin()`
  espacados por `WIFI_RETRY_MS` (10 s). O Wi-Fi roda no INICIO do loop para que o NTP sincronize o mais
  cedo possivel, mas nada bloqueia a amostragem de 100 ms.
- Medicao de tamanho registrada como dado de decisao: com Wi-Fi o firmware passou de 441.525 B para
  **811.681 B (51,6% do slot de 1,5 MiB)** e a RAM de 28.080 B para 46.908 B. E o primeiro numero real
  para a pendencia 3 de `docs/HARDWARE_OTA_DECISIONS.md`; TLS/MQTT/Telegram ainda nao entraram.
- O `include/secrets.h` do responsavel fixa `OTA_FIRMWARE_URL`/`OTA_VERSION_URL` para
  `jbacampos/MoniDG_ESP32` com o asset `MoniDG.bin`. Isso antecipa a decisao 6 (identidade/asset do
  `/ota`) e precisa ser reconciliado com `OTA_ASSET_NAME`/`include/ota_asset.h` na Etapa 12.
- Estado: build, conexao real, indisponibilidade de rede e reconexao verificados; queda do AP em pleno
  funcionamento nao exercitada (mesmo caminho de codigo da indisponibilidade).



## Etapa 9 — ThingsBoard (MQTT sobre TLS) e fila de telemetria

- **TLS do broker**: `WiFiClientSecure` + `setCACert(DATALOG_MQTT_CA)` (`include/tb_ca_cert.h`, copiado
  identico do `MoniRes_ESP32`, que usa o mesmo `mqtt.datalog.top`). **Sem `setInsecure()`** — esta e a
  decisao 1 herdada e o endurecimento do ThingsBoard que no ESP8266 era insecure. `setTimeout()` no ESP32
  conta em SEGUNDOS (o de referencia era 1500 ms) e `setHandshakeTimeout(10000)` limita o caso patologico.
- **Motivo do boot por codigo** (decisao 4): `include/boot_reason.h` traduz `esp_reset_reason()` para o
  codigo ESTAVEL de `RebootReason`, com o marcador de OTA tendo prioridade. `types.h` continua byte a byte
  identico a origem: a granularidade de brownout/task-wdt/int-wdt (que exigiria codigos novos) fica
  **pendente**. O numero publicado nao muda.
- **Fila**: um registro por iteracao, somente a partir de `tbLogHead`, nunca truncando com registros
  pendentes; `tbLogHead` persistido a cada `TB_HEAD_SAVE_EVERY` (at-least-once). Registro em
  `SessionMillis` NAO e publicado (espera a conversao para `Epoch`) — nunca se inventa epoch. Ao drenar, a
  fila e recriada COM header (ver delta 6 na rastreabilidade: sem isso o VFS do ESP32 inunda a serial).
- **Fence de ambiente**: `ENV_TAG_FILE` (`/env.tag`) gravado em todo boot; um store do outro ambiente e
  descartado com log explicito (nunca silencioso), e um store sem tag e adotado sem perda (migracao).
- **Operacao sincrona — revisao exigida pelo aceite**: o connect MQTT e um handshake TLS sincrono medido
  em 2,8-7,9 s. Decisao tomada: manter o connect sincrono (como a origem), mas (a) amostrar ANTES de
  qualquer chamada de rede, (b) limitar o handshake, (c) backoff 5->60 s enquanto o broker esta fora, e
  (d) medir e imprimir o maior intervalo entre amostras como evidencia permanente. A passagem da rede para
  uma task FreeRTOS no segundo nucleo fica para a Etapa 13, com o ensaio prolongado.
- **Botao de boot**: o snapshot de boot e obrigatorio, carrega `reboot_reason` e e o primeiro registro da
  fila; `reconcileBoot()` cobre imagem ausente, janela de graca pendente e retorno observado so no boot
  (CASE C: instante reconciliado no boot, nunca retro-datado).
- **Estado**: publicacao real verificada (13 registros em ordem com o ThingsBoard ativo) e comportamento
  com o broker indisponivel verificado (nenhuma perda de fila, aquisicao seguindo, NTP independente).


## Etapa 10 — Telegram e comandos

- **TLS sem relaxar**: `WiFiClientSecure` + `setCACert(TELEGRAM_CA)` com a GoDaddy Root CA G2
  (`include/telegram_ca.h`, copiada identica do MoniRes). O `setInsecure()` da origem foi **substituido**,
  nao mantido — item 1 das decisoes.
- `include/telegram.h` e `include/tg_updates.h` sao copias **identicas**; as adaptacoes ficaram todas em
  `src/telegram.cpp` e sao de plataforma (timeout em segundos, sem BearSSL/stack thunk, `lastError()`,
  `hostByName` sem timeout). Nenhuma regra de autorizacao, retentativa ou limite por etapa foi alterada.
- **Autorizacao por chat** continua em `Telegram::processUpdates()` (comparacao com
  `ACTIVE_TELEGRAM_CHAT_ID`); nenhum outro ponto decide autorizacao. Com credencial placeholder o bot
  **nao e consultado** (`telegramCredentialsPending()` barra em `setup()` e em `handleTelegramCommands`).
- **Gate de fase travada** preservado: uma sequencia de notificacao em andamento nao pode bloquear o
  `getUpdates()`; se uma fase nao avanca por `TELEGRAM_PHASE_STUCK_MS`, os comandos sao liberados.
- **`/reboot`** persiste `tgUpdateOffset` antes de reiniciar (o comando nunca repete). **`/s`** responde
  em modo silencioso com `buildStatusMessage()` (fonte unica do estado + versao + uptime) e **nao**
  persiste nada. **`/ota`** apenas responde que o canal entra na Etapa 12 — nada e persistido nem
  reiniciado, porque uma OTA sem `ota.checkVersion`/`runPendingOtaIfRequested` poria a imagem em risco.
- **Custo medido**: `getUpdates` e chamado com `allowReuse=false` (como na origem), portanto cada poll
  paga um handshake TLS (~2,3 s) a cada 20 s; o pior ciclo medido (ThingsBoard + Telegram) deu **5798 ms**
  de intervalo entre amostras. Mantido por fidelidade, visivel no diagnostico `LOOP`.
- Harness: 519 verificacoes (a suite `testGetUpdatesParsing()` finalmente compila e roda no host, porque
  o ArduinoJson passou a ser dependencia do projeto).
- Pendente: ensaio de `/reboot` e de chat nao autorizado ao vivo; `/s` nao persiste offset (so os
  comandos que podem reiniciar) e um reboot imediato depois dele pode reentregar o ultimo update.


## Etapa 11a — aviso de boot no Telegram

- Retencao **"Model B"** da origem preservada: exatamente **um** aviso de boot no chat, com o id novo e o
  anterior pendente persistidos **antes** de apagar; enquanto a exclusao do anterior nao e confirmada,
  nenhum aviso novo e criado. Exclusao recusada permanentemente descarta o id (nunca trava o Telegram).
- **Texto enriquecido a pedido do responsavel** (referencia MoniRes): identificacao do aparelho, firmware,
  motivo do boot, rede (IP/RSSI), heap livre/minimo, hora e os quatro estados. A origem enviava apenas
  reiniciado/versao/motivo.
- **Sem NTP no momento do envio** (o aviso sai ~2 s apos o boot): a linha de hora diz
  `sem NTP (sincroniza depois)` em vez de um hifen. Esperar o NTP poderia suprimir o aviso em rede sem
  sincronizacao.
- **Gate de retentativa** da origem (3 s dobrando ate 60 s, respeitando `retry_after`): falha transitoria
  nao vira rajada; falha fatal (401/403/400/409) abandona o aviso neste boot, e uma nova transicao
  confirmada reabre a chance.
- Pendente nesta etapa: linha visual (VisualQueue), stickers Oliver/Huno com fases persistidas,
  manutencao de stickers/textos e o "Rodou Xh Ym" do MoniRes (exigiria um registro de boot persistido).


## Etapa 11 — notificacoes, stickers e linha visual (completa)

- **Politica funcional intacta**: FALTA = DEL_OLD (apaga os stickers do ciclo anterior) -> SEND_FALL
  (Oliver) -> persiste o ID -> TEXT_FALL; RETORNO = SEND_RET (Huno, sem apagar/substituir o FALTA) ->
  persiste o ID -> TEXT_RET. Textos **nunca** sao apagados, e cada passo e' persistido antes do seguinte,
  entao um reboot retoma a fase. O `notifier` (classe copiada) nao teve nenhuma regra alterada.
- **Listas e Fisher-Yates extraidos** para `include/tg_random.h`: fecha a pendencia de aceite da Etapa 4
  ("sem duplicacao") e torna a regra "nenhuma repeticao dentro do ciclo" testavel no host (8 ciclos de 94
  verificados). O RNG entra por parametro no header puro; o firmware passa `random()`, o ESP32 semeia com
  `esp_random()` (RNG de hardware) em vez de `ESP.getCycleCount()`.
- **Fila visual preservada**: toda transicao confirmada enfileira o snapshot do INSTANTE da transicao;
  a linha e' enviada em ordem cronologica, sempre `silent=1` (nunca toca o grupo) e com retencao "Model
  B" (a anterior e' apagada depois de a nova ser confirmada). Uma sequencia FALTA/RETORNO em andamento
  apenas ADIA os envios.
- **Manutencao de stickers**: 36 h -> exclui o sticker e simplifica o texto; 48 h sem sucesso -> desiste
  (a API nao exclui mais); recusa permanente descarta o id em vez de travar o caminho do Telegram. Tudo em
  tempo absoluto (epoch), nunca `millis()`.
- **Registro de boot (NVS)**: `boot_record` do MoniRes, namespace `monidg`, checkpoint a cada 5 min. Da o
  "Rodou ..." do aviso de boot e o contador de boots. NVS e nao LittleFS por desgaste (~20 B por commit).
- **Diagnostico**: a linha `TG estado` do log periodico expoe fase, ids de sticker, fila visual e ids de
  mensagem - e' o que prova que uma sequencia terminou (`fase=none`).
- Pendente: ensaio de manutencao ao vivo (exige 36 h) e reboot fase a fase.


## Etapa 12 — OTA real (protocolo github_ota)

- **Protocolo preservado, motor reescrito**: `ESPhttpUpdate`/BearSSL/`Updater` nao existem no core ESP32,
  entao o `ota.cpp` de 47 KB da origem **nao** foi copiado. O fluxo e' o mesmo (checkVersion sem gravar
  flash -> pedido persistido + reboot -> instalacao no boot seguinte com o heap limpo) e o motor usa
  `Update`/`HTTPClient`, como o `github_ota` do MoniRes. A CA (`github_ota_ca.h`) e a politica
  (`ota_version.h`) sao **copias identicas**, esta ultima com 20 verificacoes no harness.
- **Marcador consumido ANTES da tentativa**: falha de rede/GitHub/download/imagem nunca vira ciclo de
  reinicializacoes. Em falha, `pendingBootReason` tambem e' limpo, para o boot seguinte nao ser
  classificado como OTA, e o aviso ganha `OTA: tentativa falhou - imagem atual mantida`.
- **Espera limitada pela rede** (`OTA_BOOT_WIFI_WAIT_MS` = 30 s) antes de tentar: **sem ela a tentativa
  roda em ~1,9 s, antes de a interface subir, e falha em 17 ms com `http=-1`** — bug encontrado na
  bancada e corrigido (a origem ja fazia essa espera).
- **`Update.end(true)` e' o unico ponto que troca o slot de boot.** Qualquer erro anterior aborta o
  `Update`: a imagem em execucao continua bootavel. Rollback automatico do ESP-IDF
  (`esp_ota_mark_app_valid_cancel_rollback`) exigiria bootloader customizado e **nao** foi adotado.
- **Modo de bancada** (`BENCH_OTA_URL`, vazio em campo): dispensa release publicada, dispara uma vez por
  boot e e' o unico caminho que aceita `http://`. A CA e' escolhida pelo host (Telegram GoDaddy vs.
  bundle do GitHub), porque o roteador do local bloqueia trafego entre clientes da LAN (o servidor local
  nao era alcancavel: ping e HTTP falhavam).
- `/ota force` nao exposto nesta etapa: `tg_commands.h` e' copia identica e reconhece apenas `/ota`; a
  politica pura ja suporta o modo forcado.
- **Estado**: atualizacao real 1.6.1 -> 1.7.0 verificada em placa (app0 -> app1, `boot_reason=9`), depois
  **1.7.0 -> 1.7.1 pela release publicada no GitHub** (asset `MoniDG.bin`, 1.064.112 B) e dois caminhos de
  falha exercitados sem trocar a imagem.
- **Cabecalho `Accept` no download**: a URL de asset da API devolve o JSON de metadados se o cliente nao
  pedir `application/octet-stream`; sem esse cabecalho o `Update` recebe 1.477 B e recusa (bug real de
  bancada em 08/12/2026, corrigido). Fica tambem um fallback para o endpoint estavel
  (`OTA_FIRMWARE_URL`) quando o estado nao tem a URL do asset.
- **Credencial do GitHub renomeada** de `TELEGRAM_REPO_TOKEN` para `GITHUB_OTA_TOKEN`: mesmo valor e mesmo
  significado, mas o nome antigo (herdado do `Monitora_DG`) sugeria credencial de Telegram. O simbolo e' um
  Personal Access Token da CONTA do GitHub e e' **opcional** em repositorio publico (vazio/placeholder ->
  consulta anonima, 60 req/h). Renomeado tambem no `Monitora_DG`; o `MoniRes_ESP32` nao tem esse simbolo
  (o `github_ota.h` de la usa a API publica, sem `Authorization`).


## Etapa 13 — correções vindas do ensaio e do evento de rede real

- **Backoff do MQTT com política pura** (`include/tb_backoff.h`, incluído por `config.h`): sucesso → 5 s;
  falha rápida → dobra 5/10/20/40/60 s; **falha lenta** (tentativa que durou ≥ 5 s, sinal de DNS/rota
  morta) → salta direto ao teto de 60 s. Motivo medido em 09/12/2026: sem internet o `hostByName()` espera
  o timeout do lwIP e cada tentativa **cega o loop por ~13-15 s** (as 3 primeiras custaram 13,3 / 14,0 /
  6,9 s); dobrar 5 → 10 → 20 s colocaria a próxima janela cega poucos segundos depois. As constantes
  vivem no header puro (e não em `config.h`) para o harness host poder testar a função —
  `testMqttBackoff()`, 11 verificações.
- **Nenhum `[E][vfs]` no boot** (`include/fs_scratch.h` + `TbQueue::resetToEmpty()`): no ESP32 tanto
  `LittleFS.remove()` de um arquivo ausente quanto `LittleFS.exists()` (que abre para leitura) imprimem
  linha E-level que não pode ser silenciada, porque `log_e` do core ignora `esp_log`. A solução é criar o
  temporário com `"w"` (silencioso) antes de remover, e esvaziar a fila com **um** open `"w"` que já grava
  o cabeçalho, em vez de remover e recriar. Duas linhas E por boot viraram zero, sem mudar o comportamento
  (aviso de boot, drenagem da fila e reconexão do TB conferidos em placa).
- **Provado em hardware nos dois caminhos**: rápida (IP que descarta pacotes) 5 → 10 → 20 → 40 s; lenta
  (mesmo IP com limiar de 1,5 s no build de bancada) `TB: falha lenta (2013ms; DNS/rota); proxima
  tentativa em 60000ms`, uma única tentativa em 40 s. Build oficial restaurado em seguida.



## Aquisição em task própria — variante A do processamento paralelo (14/12/2026)

- **Decisão**: mover **somente** a aquisição dos quatro GPIOs para uma task FreeRTOS fixada no **núcleo 0**
  (o loop do Arduino e o TLS ficam no núcleo 1), em vez da variante estrutural que moveria a pilha de rede.
  Motivo: o requisito do produto é que a aquisição nunca pare; mover a rede exigiria sincronizar
  `PersistedState`, LittleFS, `TbQueue`, `TimeSource` e a máquina de fases do notifier (mutex e risco de
  race conditions) sem ganho de produto equivalente. O plano completo, com as duas variantes e o critério de
  aceite, está em `docs/PLANO_PROCESSAMENTO_PARALELO.md`.
- **Contrato**: a task é a única dona do `InputMonitor`; ela mantém o gate de sempre (`changed() &&
  settled()`) e entrega `{PowerState, Timestamp}` por uma fila do FreeRTOS (16 posições, envio sem
  bloqueio). O `loop()` drena a fila no início de cada passo, antes de qualquer chamada de rede, e chama
  `handleTransition()` na ordem dos eventos. `persisted`, LittleFS, Telegram, ThingsBoard e a escrita nos
  LEDs continuam exclusivamente no loop: **nenhum mutex** e nenhum layout persistido novo.
- **Instante do evento**: o `Timestamp` é capturado na confirmação (`timeSource.now()`), não no instante em
  que o loop desbloqueia. Antes o carimbo podia atrasar até 15,4 s (F1), o que subestimava a "Duração" do
  RETORNO, o `powerSince` do `/s` e o `ts` publicado no ThingsBoard.
- **`/s` e faixa do aviso de boot**: passaram a ler `persisted.power` (o estado CONFIRMADO, mesma fonte do
  espelho dos LEDs) em vez de `inputs.state()` — a leitura direta do `InputMonitor` deixaria de ser
  single-owner com a task no outro núcleo. Na prática é o mesmo dado: a fila é drenada antes dos comandos.
- **Diagnóstico**: `AQUISICAO: maior intervalo entre amostras = ...ms (nominal 100ms, atrasos=N,
  filaPerdida=M, modo=task nucleo 0)` mede a task (evidência de aceite) e `LOOP: maior intervalo do loop =
  ...ms (bloqueio de rede)` mede o que antes saía no diagnóstico de amostragem. O aviso `AVISO: amostragem
  atrasada` deixou de existir: atrasos viram `atrasos=N`.
- **Contingência**: se a fila ou a task não puderem ser criadas (heap), o loop volta a amostrar no bloco de
  100 ms (`modo=loop (contingencia)`) — o firmware nunca fica sem aquisição.
- **Build**: `SUCCESS`, zero warnings, Flash **1.074.133 B (68,3 %)** e RAM estática **52.336 B (16,0 %)**
  (+2.604 B / +688 B sobre a 2.0.0); a stack de 2,5 KiB e a fila são alocadas do heap no `setup()`. O
  harness compila pelo g++ do ESP32 (`-c`, C++17, sem avisos); a execução segue pendente onde houver
  compilador de host (F37l).
- **Pendente**: ensaio de bancada com as três janelas (handshake do TB, DNS morto e `/ota`) confirmando
  `AQUISICAO` ≤ ~120 ms e um pulso curto dentro da janela registrado no ThingsBoard, mais a repetição do
  ensaio de 2 h.

