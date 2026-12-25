# Etapa 13 - Checklist de integracao e regressao

Objetivo do plano: provar que as 12 etapas funcionam **juntas** - compilacao limpa, reboots, servicos
indisponiveis, nenhuma regressao funcional - e observar o conjunto por um periodo longo.

Convencoes desta lista:

- **PROVADO** - existe evidencia registrada (Serial, Telegram, harness ou logs de bancada).
- **PENDENTE** - ainda nao exercitado; diz exatamente o que falta e quem faz.
- Toda evidencia em placa usa o mesmo aparelho de bancada (dev `DG-01`, MAC `24:62:AB:F0:71:B4`,
  IP `192.168.68.68`).

## 1. Compilacao

| Item | Como | Resultado |
|---|---|---|
| Build limpo (do zero) | `pio run -t clean` + `pio run` | **PROVADO** - 51 s, **0 warnings**, **0 erros**, 1.057.849 B (67,3% do slot), RAM 50.712 B (15,5%) |
| Harness host | `g++ -std=c++1z -Wall -Wextra -Iinclude -I<ArduinoJson>` + executar | **PROVADO** - **782 verificacoes, 0 falhas** |
| Origem intacta | `pio run -e nodemcuv2` no `Monitora_DG` | **PROVADO** - SUCCESS, 511.019 B (48,9%), RAM 48.168 B (58,8%) |

## 2. Reinicios e persistencia

| Cenario | Como verificar | Resultado |
|---|---|---|
| Reinicio comandado (`/reboot`) | comando + aviso de boot + offsets | **PROVADO** (Etapa 10) - reinicia uma vez, nao repete o comando |
| Queda de energia | banner `BOOT: registro #N` + `boot_reason` | **PROVADO** - boots 11..20 e **#24 (09/12 07:44, sessao anterior de 5.104 s)**; estado em LittleFS/NVS sobreviveu, `gaps=0` |
| Boot sem sessao anterior | `Motivo` do aviso | **PROVADO** - `Energizacao` (1) quando nao houve sessao |
| Motivo OTA | `/ota` -> reboot | **PROVADO** - `Atualizacao OTA (/ota)` (9) |
| Relogio apos queda | `RELOGIO: sincronizado via NTP` + conversao do historico | **PROVADO** - boot #24: historico em `SessionMillis` convertido para Epoch no NVS (`ordem=ok`) |

## 3. Servicos indisponiveis

| Cenario | Como verificar | Resultado |
|---|---|---|
| Wi-Fi sem SSID | `TEST_MODE` com SSID inexistente | **PROVADO** (Etapa 8) - `NO_SSID_AVAIL`, retry sem travar o loop |
| Wi-Fi cai e volta | desligar AP / afastar placa | **PROVADO** (evento real 09/12 07:44-08:00 e ensaio 09/12 09:17-10:08) - no ensaio: **4 quedas** de 0,2 / 199,8 / 101,9 / 52,9 s, 3 diagnosticos `NO_SSID_AVAIL ip=0.0.0.0`, retry de 10 s sem travar o loop (pior intervalo **11,9 s**, na borda da reconexao), `REDE: conectado` automatico em todas, nenhum reboot, `gaps=0` |
| ThingsBoard fora do ar | host/porta inalcancavel | **PROVADO em evento real (09/12)** - DNS de `mqtt.datalog.top` falhou 3x, backoff **10 -> 20 -> 40 s**, reconectou em 2,25 s quando a rede voltou |
| Telegram fora do ar | token/host invalido em build de bancada | **PROVADO em evento real (09/12)** - 5 `CONNECT_FAIL` (`start_ssl_client: -1`, ~2 s cada), recuperados no ciclo seguinte, nenhum comando perdido |
| GitHub sem release | repositorio sem release | **PROVADO** (404 -> `Unknown`, nada instalado) |

## 4. Regressao funcional (o que o aparelho faz)

| Funcao | Evidencia | Resultado |
|---|---|---|
| Amostragem das entradas / estados | `Estado: rede=1 alim=1 offgrid=0 gerador=0` no aviso e no `/s` | **PROVADO** |
| Historico e fila de telemetria | `pending.bin`, `head`, `gaps` nos diagnosticos | **PROVADO** |
| Horario/NTP e janela de sessao | Etapa 7 (democao, mesma sessao, fila pre-sync ao ms) | **PROVADO** |
| Aviso de boot (Model B) | ids 811..896, retencao e linha `OTA: tentativa falhou` | **PROVADO** |
| FALTA/RETORNO com carencia | 15 s de carencia mantendo o instante original | **PROVADO** (Etapa 11) |
| Stickers e linha visual de LEDs | `fallSticker`, `retSticker`, `visualFila` no `TG estado` | **PROVADO** - FALTA/RETORNO com stickers e linha visual em ordem (09/12); a linha visual passou a fechar sempre no **estado atual** (correcao F7 da secao 8, `id=985` no reteste) |
| Aviso de RETORNO com a duracao da queda | linha `Duração:` no aviso e texto simplificado | **PROVADO no harness** (secao 9) - `Duração: 3d 20h 36m 59s` e `💡Energia voltou em ... após 3d 20h 36m 59s`; falta conferir no chat (1.7.5) |
| `/s` e `/reboot` | comandos reais no chat de teste | **PROVADO** |
| `/ota` | 1.6.1 -> 1.7.0 (Telegram) e 1.7.0 -> 1.7.1 (GitHub) | **PROVADO** |

## 5. Ensaio prolongado - **PROVADO** (2026-12-08, 19:10:47 -> 21:10:47)

Log: `%TEMP%\soak_e13.txt` (6.268 linhas). Saida de `tools\analisa_ensaio.ps1`:

```text
linhas                           6268
duracao observada (h)            2
banners de boot no log           0
amostragem atrasada (avisos)     332
maior intervalo do loop (ms)     9469
fila com gaps (!=0)              0
erros de VFS/FS                  0
MQTT conectado                   0
MQTT falhas/reconexoes           0
Telegram getUpdates ok=1         316
Telegram getUpdates ok=0         3
heap minimo visto (bytes)        108424
watchdog/panic                   0
```

| Item | Meta | Resultado |
|---|---|---|
| Duracao | 2 h sem reiniciar a placa | **PROVADO** - 7.200 s exatos, uptime 116.629 -> 7.302.654 ms |
| Reinicios inesperados | 0 banners novos | **PROVADO** - 0 banners, 0 quedas de carimbo de uptime |
| Heap | sem deriva | **PROVADO** - minimo por faixa de 20 min entre 141.340 B e 144.108 B; global 108.424 B so no inicio (pico de TLS do boot) |
| Fila/FS | `gaps=0`, fila drenando | **PROVADO** - `gaps=0` em 120 diagnosticos; `pending.bin` constante em 4 B (0 reg); 0 erro de VFS |
| Watchdog/panic | 0 | **PROVADO** |
| Maior intervalo do loop | comparar com a origem | **PROVADO (medido 9.469 ms)** - mesma ordem do bloqueio TLS da origem |
| Avisos de amostragem atrasada | contar e correlacionar | **PROVADO** - 332 (~1 por ciclo de `getUpdates`) |
| Telegram | falhas raras e recuperadas | **PROVADO** - 316 ok / 3 falhas (0,94%), todas `start_ssl_client: -1` transitórias |
| ThingsBoard | sem queda de sessao | **PROVADO no Serial** (0 reconexoes, 4 servicos de fila ok=1); entrega real so se confere no TB (heartbeat e' silencioso) |

## 6. Pendencias para encerrar a Etapa 13

Executavel sem depender de mim: **`docs/ETAPA13_ROTEIRO_BANCADA.md`** (passo a passo, com comandos,
resultado esperado e como reverter). Ferramentas de apoio: `tools/captura_serial.cmd` (captura a serial
por N segundos, com `-Reset` opcional, detectando a porta) e `tools/analisa_ensaio.cmd` (extrai as
metricas de um log). Os `.cmd` existem para contornar a ExecutionPolicy do PowerShell sem mudar a
politica da maquina.

1. Publicar a release corrente (**2.0.0**, ver secoes 21 e 22) com o asset `dist/MoniDG.bin` (nome exato) e
   conferir com `/ota` - **PENDENTE**: o binario de 2.0.0 precisa ser regerado depois da rodada final
   (os tamanhos citados nas secoes anteriores sao de versoes ja' publicadas e nao valem mais).
2. Internet fora do ar (ThingsBoard + Telegram) - **EXECUTADO** em 09/12 08:24-08:39 (`cap_sem_internet.txt`)
   e reexecutado em 10:32-10:40 com a 1.7.3 (F6 provado); resta confirmar **F15** e **F11** na 1.7.4.
3. Wi-Fi fora do ar - **EXECUTADO** em 09/12 09:17-10:08 (`cap_sem_wifi.txt`), com 4 quedas e fila offline.
4. Queda de energia deliberada - **EXECUTADO** em 09/12 10:57-11:01 (`cap_queda_energia.txt`), ver secao 8.
5. Regressao de comandos e entradas - **EXECUTADO** em 09/12 08:57-09:04 (`cap_regressao.txt`).
## 7. Achados do evento real de 09/12 (queda de energia + queda de rede)

Log: `%TEMP%\cap_*.txt` (900 s, 07:44:26 -> 07:59:29). Boot #24 (`POWERON_RESET`, sessao anterior de
5.104 s) e, aos ~378 s, uma indisponibilidade de rede que derrubou DNS, Telegram e Wi-Fi por ~90 s.

| # | Achado | Severidade | Situacao |
|---|---|---|---|
| F1 | **Falha de DNS bloqueia o loop por 13-15 s.** `WiFiClientSecure::connect()` resolve o nome por `hostByName()` e, sem internet, espera o timeout do lwIP: as 3 tentativas de TB custaram **13,3 s / 14,0 s / 6,9 s** e cegaram a amostragem por **15,4 s / 14,0 s / 7,0 s** (`LOOP: maior intervalo = 15444 ms`). O core 2.0.17 **nao** tem `WiFi.setDnsTimeout()`. | **P2** | **RESOLVIDO** - ver abaixo |
| F2 | **Linhas `[E][vfs]` a cada boot/esvaziamento da fila** (`remove()` de arquivo ausente e `open()` de `pending.bin` depois de `reset()`; `LittleFS.exists()` nao ajuda porque tambem abre para leitura e loga). | P3 | **RESOLVIDO** - ver abaixo |
| F3 | Ruido do driver: `E wifi:sta is connecting, return error` + `[E][WiFiSTA.cpp] begin(): connect failed!` quando o retry coincide com uma tentativa em curso. Nao atrapalhou a reconexao. | P3 | aberto - opcional |
| F4 | `E esp_core_dump_flash: No core dump partition found!` no boot: a tabela de particoes aprovada nao tem particao de coredump. Inofensivo; um coredump ajudaria a diagnosticar panic. | informativo | decisao da Etapa 14 (mudar a tabela exige regravar tudo) |
| F5 | `ssl_code` mudou de 48 para 49 depois da queda; e' o ultimo codigo interno do core (`lastError()`) e nao teve efeito: todas as chamadas voltaram `http=200`. | informativo | sem acao |

### Correcao de F1 (backoff)

Politica extraida para `include/tb_backoff.h` (pura, sem `Arduino.h`, para ser testavel no harness):
sucesso -> 5 s; **falha rapida** -> dobra 5/10/20/40/60 s; **falha lenta** (tentativa de conexao que
durou >= `MQTT_SLOW_FAIL_MS` = 5 s, sinal de DNS/rota morta) -> **salta direto ao teto de 60 s**.
Constantes movidas de `config.h` para `tb_backoff.h` (que `config.h` inclui, mantendo os nomes).

Evidencia:

- **Harness**: `testMqttBackoff()` (11 verificacoes) - **556 verificacoes, 0 falhas**.
- **Hardware, caminho rapido** (TB em IP que descarta pacotes, falha em 2,0 s): `5 s -> 10 s -> 20 s -> 40 s`.
- **Hardware, caminho lento** (mesmo IP, limiar baixado para 1,5 s no build de bancada):
  `TB: falha lenta (2013ms; DNS/rota); proxima tentativa em 60000ms` e **uma unica** tentativa em 40 s.
- Build oficial restaurado (`MQTT_SLOW_FAIL_MS` = 5 s, `TB_HOST` real): TB conecta em 1,9 s, backoff base.

### Correcao de F2 (VFS)

- `TbQueue::resetToEmpty()` substitui `reset()` + `begin()` no esvaziamento: **um** open com `"w"` que
  trunca e grava o cabecalho, sem janela em que `pending.bin` esteja ausente.
- `include/fs_scratch.h`: `removeScratchFile()` cria o temporario com `"w"` (silencioso) e o remove em
  seguida, porque `remove()` de arquivo ausente **e** `exists()` (que abre para leitura) imprimem
  `[E][vfs]`. Usado no boot de `tb_queue` e de `state_store`.
- **Evidencia**: boot com **0 linhas `[E]`** (antes: 2 por boot), mantendo `BOOT: registro #N`, aviso de
  boot, drenagem da fila (`head=0,1,2 ok=1`) e TB conectado em 1,9 s.

## 8. Achados dos ensaios de indisponibilidade e da linha visual (09/12/2026)

Logs: `%TEMP%\cap_sem_internet.txt` (08:24:05 -> 08:39:09), `%TEMP%\cap_sem_wifi.txt`
(09:17:19 -> 10:08:47, tres capturas: a primeira sem evento, a segunda com 3 eventos e o **reteste** com a
correcao de F7) e `%TEMP%\cap_regressao.txt` (08:57:23 -> 09:04).

| # | Achado | Severidade | Situacao |
|---|---|---|---|
| F6 | **O poll do Telegram nao tinha "falha lenta"**: com Wi-Fi de pe e DNS morto, cada `getUpdates` custava ~14,0 s (o `hostByName()` espera o timeout do lwIP) e continuava tentando a cada 20 s - sem o salto ao teto que o TB ganhou em F1. Medido: 9 falhas (98,4 s) + 4 falhas de TB (55,7 s) = **~154 s de loop cego em ~273 s (56 %)**, pior intervalo **28.118 ms**. | P2 | **RESOLVIDO na 1.7.3** - ver abaixo |
| F7 | **A linha visual de LEDs fechava no estado errado**: o snapshot da queda entrava na fila so na confirmacao da FALTA (15 s depois) e **pelo fim**, atras dos estados que o ATS ja tinha estabilizado. A linha mais antiga saia por ultimo e o chat terminava mostrando o instante da queda (`id=969`, `alim_rede=1`) em vez do estado atual (so o LED do offgrid). No 1o evento o mesmo mecanismo saturou a fila e um estado real ("tudo desligado") foi coalescido (`perdidos=1`). | **P2** | **RESOLVIDO na 1.7.3** - ver abaixo |
| F8 | Com a fila cheia, o snapshot retro-datado e' recusado (`pushFront` devolve falso e incrementa `dropped`), preservando o estado atual; num burst maior que 8 transicoes **algo** e' coalescido (agora o "flash" da queda, nunca o estado atual). | P3 | comportamento documentado |
| F9 | Na borda de uma queda de Wi-Fi o `WiFi.status()` voltou a `CONNECTED` por um instante: um `TB: connect` passou (`ok=1`, 2,1 s) e o `getUpdates` seguinte morreu **dentro do handshake** (`start_ssl_client: -76`) custando **9,7 s** - o pior intervalo do ensaio (**11,9 s**) veio dai, nao da queda em si. | P3 | aberto - limite conhecido do core 2.0.17 (o `connect()` nao tem timeout) |
| F10 | `[E][ssl_client.cpp:37] ... (-76) UNKNOWN ERROR CODE (004C)` a **cada** perda de link (8x no ensaio de Wi-Fi, 2x no de internet). Ruido do TLS em socket morto; as conexoes seguintes sao recriadas e voltam a `ok=1`. | P3 | aberto - opcional fechar os clientes TLS na borda `REDE: sem conexao` |
| F11 | Nos ensaios, os pares FALTA+RETORNO que aconteceram **inteiros dentro** da queda de Wi-Fi nao geraram mensagem no chat (o estado final coincidia com o ultimo notificado). So o evento que continuou em falta depois da volta gerou FALTA (sticker `965`, texto `966`). | **P2** | **RESOLVIDO na 1.7.4** - ver abaixo |
| F15 | **Os retries da notificacao nao tinham "falha lenta"**: com o DNS morto cada tentativa da sequencia custa ~14 s e a curva 3/6/12/24 s insistia rapido, somando 4 tentativas (56 s) em `DEL_FALL`. A FALTA (`total=121176ms`) so saiu quando a internet voltou, e o pior intervalo do loop (**28.241 ms**) veio de um retry empilhado com uma tentativa do TB. | **P2** | **RESOLVIDO na 1.7.4** - ver abaixo |
| F16 | **A linha de estado entrava no chat antes do aviso da queda**: em 09/12 13:27 a rede caiu, o ATS transferiu a carga e o espelho `⚪ ⚪ 🟡 ⚪` foi publicado ~20 s **antes** do "FALTOU LUZ!" (o aviso so' sai quando a carencia de 15 s confirma; a linha visual nao sabia esperar). No chat o operador via o estado novo antes do aviso. | **P2** | **RESOLVIDO na 1.7.6** - ver abaixo |
| F17 | **"Falha lenta" pelo tempo errado**: uma exclusao de sticker (`deleteMessage`) gastou 2 s no handshake e 6 s sem resposta (`NO_DATA_TIMEOUT`, `ssl_code=48`) e o criterio antigo (`duracao total >= 5 s`) a classificou como DNS/rota mortos, saltando o retry para **60 s**: a FALTA ficou na fila e saiu com `FALTA concluida total=76609ms` num link que respondia normalmente na tentativa seguinte. | **P2** | **RESOLVIDO na 1.7.6** - ver abaixo |
| F3 | `E (...) wifi:sta is connecting, return error` + `[E][WiFiSTA.cpp:278] begin(): connect failed!` confirmados nos dois ensaios (2-3 linhas por queda, ~21 tentativas reais). Nao atrapalha a reconexao. | P3 | aberto - opcional |

**Cobertura finalmente provada neste ensaio**: fila de telemetria crescendo com a rede fora
(`pending.bin` de `4 B (0 reg)` -> `148 B (9 reg)`) e drenando na volta (`publishPending head=0..8 ok=1`,
`pending.bin=4 B (0 reg)`), sempre com `gaps=0`; e reconexao de Wi-Fi 4x sem reiniciar a placa.

### Correcao de F7 (linha visual em ordem cronologica)

- `include/types.h`: `VisualQueue::pushFront()` insere um snapshot **retro-datado** no inicio da fila. Com
  a fila cheia ele e' **recusado** (falso, contado em `dropped`): quem nunca pode ser sacrificado e' o
  estado atual, que e' o fim da fila.
- `src/main.cpp`: `enqueueVisualFront()` (mesma supressao de duplicata de `enqueueVisual()`) e
  `serviceRedeFailGrace()` passa a usa-la; log novo
  `TG: fila visual cheia; snapshot da queda coalescido (dropped=N)`.
- **Harness**: `testVisualQueue()` +21 verificacoes - **577 verificacoes, 0 falhas**.
- **Hardware (09/12 10:01-10:08, build 1.7.3)**: `snapshot da queda coalescido (dropped=4)` e a fila
  drenou em ordem (`id=979..985`), **terminando em `rede=0 alim_rede=0 offgrid=1 gerador=0`** (o chat fecha
  no estado atual); as transicoes seguintes (`986`, `989`) mantiveram a ordem.
- **Refinamento (09/12 11:39, 1.7.5)**: quando "rede disponivel" e "alimentacao pela rede" caem **juntas**,
  o snapshot da queda e' "tudo apagado" e so' e' confirmado 15 s depois - tempo suficiente para o offgrid
  ser ligado e a linha do chat ja estar correta. O `pushFront` colocava esse snapshot **velho** como a
  unica linha da fila, e ele substituia o estado atual (o operador viu os 4 LEDs apagados). Agora
  `visualBackDatedAccepted()` (`include/tg_maint.h`) so' aceita o snapshot retro-datado quando **ja existe
  transicao mais nova esperando**; com a fila vazia ele e' descartado
  (`TG: snapshot da queda descartado (fila vazia; o chat ja mostra o estado atual)`). Sem nenhuma linha
  enviada ainda o snapshot continua valendo. `testVisualSendDecision()` +3 verificacoes.
  **Substituido no achado F33 (secao 16)**: com a espera do F16 a premissa "fila vazia => chat ja' mostra
  o estado atual" deixou de valer e o descarte passou a esconder justamente a FALTA; a regra agora e'
  `visualEnqueuePlan()`.
- Build: `SUCCESS`, 0 warnings, Flash 1.058.501 B (67,3%), RAM 50.712 B (15,5%); `dist/MoniDG.bin` =
  **1.065.072 B**.

### Correcao de F6 (espacamento do poll do Telegram)

- `include/tg_poll_backoff.h` (**novo**, puro e testavel no host, mesma forma do `tb_backoff.h`):
  `TELEGRAM_GETUPDATES_INTERVAL_MS` (20 s, movida de `config.h`), `TG_POLL_MAX_MS` (60 s) e
  `TG_POLL_SLOW_FAIL_MS` (5 s), mais a funcao `nextTelegramPollDelay()`: sucesso -> 20 s; **falha lenta
  (>= 5 s)** -> salta ao teto (60 s); falha rapida -> dobra 20 -> 40 -> 60 s.
- `include/telegram.h` / `src/telegram.cpp`: `pollDelayMs_` (RAM) substitui o intervalo fixo no gate do
  poll, o tempo da chamada e' medido e o espacamento atualizado a cada poll; `begin()` volta ao regime
  normal. Log novo: `TG POLL: falha lenta (14040ms; DNS/rota); proximo poll em 60000ms`.
- **Harness**: `testTelegramPollBackoff()` (11 verificacoes) - **588 verificacoes, 0 falhas**.
- **Efeito esperado**: numa queda de 5 min como a de 09/12 os polls que bloqueiam caem de ~13 para ~4
  (~56 % -> ~19 % do tempo cego). Se um poll do Telegram coincidir com uma tentativa do TB no MESMO passo
  do loop ainda somam ~28 s, mas isso deixa de ser sistematico (hoje acontecia a cada ~22 s).
- **Custo**: depois da volta da internet o primeiro poll pode demorar ate 60 s (mesma ordem do TB); o
  primeiro sucesso volta a 20 s.
- Build: `SUCCESS`, 0 warnings, Flash 1.058.501 B (67,3%); `dist/MoniDG.bin` = **1.065.072 B**.
- **A confirmar em placa**: repetir a Fase 3 (internet fora do ar) e conferir a linha `TG POLL: falha
  lenta` a cada ~74 s (14 s de chamada + 60 s de espera) e a reducao dos avisos `amostragem atrasada`.

### Correcao de F11 (fila de avisos FALTA/RETORNO)

- `include/tg_event_queue.h` (**novo**, puro, testavel no host): `TgEventQueue` com **DUAS** posicoes,
  cada uma com direcao (`pendingRede`) e **instante proprio**. `tgEventPush()` preserva o evento de
  direcao oposta na segunda posicao (mesma direcao apenas coalesce o instante) e `tgEventPop()` promove
  o segundo evento ou reconcilia o estado atual.
- `include/types.h`: tres campos e um `Timestamp` apendados no fim de `PersistedState`
  (`tgPendingRede`, `tgPending2`, `tgPending2Rede`, `tgPending2Ts`) - o layout vai de **764** para
  **776 B** e o `state.bin` antigo continua sendo um prefixo exato (`kLegacySizes` ganhou 764 em
  `include/state_store.h`).
- `src/telegram_notifier.cpp`: `onRedeTransition()` enfileira com a direcao do evento, `startSequence()`
  usa a direcao **do evento** (nao a do estado atual, que ja pode ter voltado), `finishSequence()`
  consome a fila e `abortSequence()` limpa as duas posicoes; a coalescencia do `update()` respeita a
  segunda posicao. `include/session_lifecycle.h` e o NTP tambem rebaixam/resolvem `tgPending2Ts`.
- **Efeito**: FALTA e RETORNO de uma mesma indisponibilidade saem **os dois** no chat, cada um com o seu
  instante; o log mostra `TG: inicio FALTA ... fila=2` e, ao terminar, `TG: proximo aviso na fila`.
- **Harness**: `testTgEventQueue()` (27 verificacoes) + 21 da migracao do layout novo - **683
  verificacoes, 0 falhas**.

### Correcao de F15 (retries da notificacao com falha lenta)

- `include/tg_poll_backoff.h`: `TELEGRAM_RETRY_BACKOFF_MIN_MS/MAX_MS` movidas de `config.h` para la e
  nova funcao pura `nextTelegramRetryDelay(attempts, attemptDurationMs, retryAfterMs)`: falha rapida
  dobra 3/6/12/24/48/60 s; **falha lenta (>= 5 s) salta direto ao teto de 60 s**; `retry_after` (429)
  continua vencendo quando pede mais.
- `include/telegram.h` + `src/telegram.cpp`: `lastRequestDurationMs()` expoe a duracao da ultima
  requisicao; `TelegramNotifier::scheduleRetry()` e `telegramRetrySchedule()` (aviso de boot, linha de
  LEDs, exclusoes) usam a funcao pura e marcam o log com `(falha lenta; DNS/rota)`.
- **Efeito**: numa queda de internet os retries ficam espacados de ~60 s em vez de 3/6/12/24 s - a
  cadeia de `DEL_FALL` cai de 4 tentativas (56 s de loop cego) para ~1 a cada 74 s, e o pior intervalo
  deixa de somar dois blocos de 14 s.
- **Harness**: `testTelegramRetryBackoff()` (13 verificacoes).
- Build: `SUCCESS`, 0 warnings, Flash 1.059.533 B (67,4%), RAM 50.728 B; `dist/MoniDG.bin` =
  **1.066.112 B** (MD5 `68663c81...`).

### Pendencias que sobraram deste ensaio

1. Publicar a release **v1.7.6** com `dist/MoniDG.bin` (**1.068.320 B**) e conferir `/ota` (Fase 1 do
   roteiro). A **1.7.4** e a **1.7.5** nao foram publicadas: cada uma foi superada pela correcao seguinte
   antes de ir para o GitHub (webhook/`/ota` comparam versao, entao publicar uma imagem ja' corrigida com
   o numero antigo quebraria a rastreabilidade).
2. **Repetir a Fase 3** (internet fora do ar) para confirmar em placa as correcoes **F6** (`TG POLL: falha
   lenta`), **F15** (`TG: retry ... (falha lenta; DNS/rota)` a cada ~60 s) e **F11** (FALTA **e** RETORNO
   saindo os dois depois da volta, com a FALTA no instante original).
3. Fase 5 (queda de energia) - **PROVADA** em 09/12 10:57-11:01 (`cap_queda_energia.txt`): boot #38,
   `boot_reason=1`, estado/fila preservados, aviso de boot `id=1001`, NTP + historico convertidos,
   `pending.bin` drenado e LEDs `id=1002` no estado atual.
4. Opcionais P3: F9 (9,7 s na borda da reconexao), F10 (`[E][ssl_client] -76`) e F3 (ruido do driver).

### Fase 5 - registro da captura valida (09/12 10:57:59 -> 11:01:59)

`%TEMP%\cap_queda_energia.txt`, 22 s de log depois de religar:

| Item | Evidencia |
|---|---|
| Banner / motivo | `fw=1.7.3`, `MD5 bb0cbb75…` (asset da release), `BOOT: registro #38`, `execucao anterior: sim (301s, heap 195892, min 125172, rssi -73)`, `boot_reason=1 (Energiza????o)` |
| Estado persistido | `Entradas iniciais: rede=0 alim_rede=0 offgrid=1 gerador=0` = o deixado pelo ensaio anterior |
| Fila/historico | `pending.bin=20 B (1 reg)`, `head=0`, **`gaps=0`** -> drenado (`TB: publishPending fim head=0 ok=1`) |
| Relogio | `RELOGIO sem referencia` (TsKind=SessionMillis) -> `sincronizado via NTP` -> `HISTORICO ... convertidos para Epoch` -> `ordem=ok` |
| Aviso de boot | `notificacao de boot enviada (motivo=Energiza????o) id=1001` + `notificacao de boot anterior apagada` (999) |
| Linha visual | `LEDs enviados rede=0 alim_rede=0 offgrid=1 gerador=0 id=1002` + `LEDs antigos apagados` (1000) |
| Sem loop de reinicio | `getUpdates ok=1` aos 22 s, `offset=406423169` inalterado, um unico banner |




## 9. Duracao da queda nos avisos de RETORNO (1.7.5)

Pedido: o aviso de RETORNO passa a publicar **quanto tempo a energia ficou fora**, e essa informacao
sobrevive ao apagamento do sticker (texto simplificado).

```text
O incansável Sr. Huno comunica:
💡 A LUZ VOLTOU! 💡
🕒 09/12/2026 11:12
⏳ Queda: 3d 20h 36m 59s
```

e, depois de o sticker ser apagado e a mensagem simplificada:

```text
💡Energia voltou em 09/12/2026 10:08, após 3d 20h 36m 59s
```

| Item | Como ficou |
|---|---|
| Janela medida | `PersistedState::lastFallTs` (novo, apendado) guarda o instante da **FALTA confirmada**; a duracao e' `formatEventElapsed(lastFallTs, tgTimestamp)` |
| Padrao da linha | `⏳` (ampulheta, U+23F3) + espaco + `Queda: ...`, igual as linhas anteriores (💡 ... / 🕒 ...). **O rotulo era `Duração:` ate' 14/12/2026 - ver a secao 27** |
| Formato | `formatUptime()` de `include/status_msg.h` (arquivo copiado, nao alterado): "3d 20h 36m 59s", sem zeros a esquerda, omitindo unidades por magnitude |
| Instantes nao comparaveis | A duracao e' **omitida** (nunca inventada): epoch x millis, `LostSession` (sessao anterior sem NTP) ou retorno antes da queda. O Serial registra `TG: TEXT_RET duracao da queda=desconhecida` |
| Texto simplificado | Nao cabe nos 44 B de `StickerEvent::shortText` e **aumentar aquele array deslocaria todo o layout persistido**; o texto longo vive em `StickerLongTextStore` (novo, apendado no fim, 6 entradas de 72 B indexadas pelo `textId`) e o `shortText` fica como fallback truncado |
| Edicao | `stickerAttemptEdit()` usa o texto longo quando existe (`... resultado=0 (com duracao)`) e remove a entrada depois de aplicada |
| Migracao | `sizeof(PersistedState)`: **776 -> 1244 B**; `kLegacySizes` ganhou 776 (o `state.bin` da 1.7.4 continua sendo prefixo exato) |
| Logica pura | `include/event_duration.h` (`eventElapsedMs`, `formatEventElapsed`) com teto de 49 dias (limite do `formatUptime`, uint32) |
| Harness | `testEventDuration()` (22) + `testStickerLongText()` (20) + 24 das migracoes - **782 verificacoes, 0 falhas** |
| Build | `SUCCESS`, 0 warnings, Flash 1.061.445 B (67,5%), RAM 51.208 B (15,6%); `dist/MoniDG.bin` = **1.068.016 B** (MD5 `b858ff00...`) |

Nuance registrada no codigo: um **RETORNO reconstruido no boot** (a luz voltou com o aparelho desligado)
usa o mesmo `lastFallTs`, entao a duracao termina no instante do boot - que e' exatamente o instante que a
mensagem publica como "voltou em".

**Hardware (09/12 13:26-13:30, build 1.7.5, queda de 61 s)**: `TG: TEXT_RET duracao da queda=1m 1s`
instantes depois do `SEND_RET` do Huno (`message_id=1056`), e `TG: sticker: texto simplificado id=1057
resultado=0 (com duracao)` depois do apagamento do sticker. No chat: `💡Energia voltou em 09/12/2026 13:28,
após 1m 1s`. A duracao nunca foi inventada nos casos incomparaveis (o RETORNO reconstruido no boot desta
mesma sessao registrou `duracao da queda=desconhecida`, como previsto).

## 10. Ordem do espelho de estado e retry sem falso "DNS morto" (1.7.6)

Dois defeitos observados na validacao em placa da 1.7.5 (log de 09/12/2026 13:26-13:30, queda de 61 s
seguida de outra queda as 13:30):

```text
[56213] Transicao confirmada: rede=0 alim_rede=0 offgrid=1 gerador=0
[56981] TG HTTP: sendMessage inicio          <- linha visual (id=1053)
[60195] TG: LEDs enviados ... id=1053        <- "⚪ ⚪ 🟡 ⚪" ~20 s ANTES do aviso
[69656] REDE: FALTA confirmada (graca vencida)
[76309] TG: SEND_FALL inicio                 <- o sticker so' sai 9 s depois do espelho
```

e, na queda seguinte:

```text
[255290] TG: DEL_FALL inicio id=1054
[263333] TG HTTP: deleteMessage ... first_byte=NONE ... result=NO_DATA_TIMEOUT duracao=8042ms
[263382] TG: retry fase=del_old tentativa=1 em=60000ms (falha lenta; DNS/rota)
[331417] TG: FALTA concluida total=76609ms
```

| Item | Como ficou |
|---|---|
| F16 - filtro do espelho | `visualHoldPending(fallGraceActive, sequenceInFlight)` (`include/tg_maint.h`, puro): a linha de LEDs nao sai enquanto a **carencia da queda** corre (a queda ainda pode ser confirmada e virar sticker + mensagem) nem enquanto ha **sequencia FALTA/RETORNO em voo** (`tgPhase != NONE`) |
| F16 - efeito | a ordem no chat passa a ser **aviso -> espelho**: `FALTOU LUZ!` (sticker + texto) e so' depois `⚪ ⚪ 🟡 ⚪`; a fila visual nao perde nada, `enqueueVisual()` continua enfileirando e ela drena em ordem cronologica quando a sequencia termina |
| F16 - log | `TG: LEDs aguardando o aviso da queda (graca=1 fase=none fila=1)` - uma vez por espera, nao a cada passo do loop |
| F17 - criterio de falha lenta | `telegramSlowConnect(connectDurationMs)` (`include/tg_poll_backoff.h`, puro): "falha lenta" e' o tempo gasto **antes do envio** (DNS em `hostByName()` + handshake TLS), nao a duracao total da chamada |
| F17 - medida | `Telegram::lastConnectDurationMs()` (novo, RAM): `request()` conta em volta de `ensureConnection()`; conexao reusada custa ~0 e `NO_WIFI` registra 0 |
| F17 - efeito | `NO_DATA_TIMEOUT` (link vivo, servidor lento) volta a curva curta **3 s** em vez de 60 s: a FALTA do log acima sairia em ~12 s, nao em 76 s. O caso do F6 (DNS morto, ~14 s dentro do `hostByName()`) continua saltando ao teto |
| F17 - log | `TG: retry ... em=3000ms ... conexao=2020ms` (sem o rotulo) e `TG POLL: falha lenta (conexao 14040ms de 15500ms; DNS/rota); proximo poll em 60000ms` quando e' lento de verdade |
| Harness | `telegramSlowConnect` +7 verificacoes e `visualHoldPending` +4 - **793 verificacoes, 0 falhas** |
| Build | `SUCCESS`, 0 warnings, Flash 1.061.737 B (67,5%), RAM 51.208 B (15,6%); `dist/MoniDG.bin` = **1.068.320 B** (MD5 `683a0827...`) |

**A confirmar em placa (1.7.6)**: repetir a Fase 6 (jumper de 40 s) e conferir no chat a ordem
`FALTOU LUZ!` -> `⚪ ⚪ 🟡 ⚪`, o Serial com `LEDs aguardando o aviso da queda` e, na Fase 3, o
`TG POLL: falha lenta` com o campo `conexao`.

## 11. Comandos (/ota force, /help) e aviso de boot por ambiente (1.7.7)

Pedido: (a) `force` no `/ota` para instalar mesmo sem versão superior; (b) banner completo de boot só no
modo de teste, com o de produção reduzido a três linhas; (c) as informações que saíram do banner vão para
o `/s`; (d) `/help | /h` nos mesmos moldes do `MoniRes_ESP32`.

| Item | Como ficou |
|---|---|
| Parser | `include/tg_commands.h` (puro) separa TOKEN e argumentos como o `parseTgCommand()` do MoniRes: `/ota` aceita **só** `force` (`TgCommand::OtaForce`), qualquer outro argumento invalida o comando; `/help` e `/h` entram como `TgCommand::Help`; `@bot` continua recusado (mesma regra da origem). O comando é classificado **uma vez** por mensagem (`cmdClass`) em vez de três |
| `/ota force` | `Ota::checkVersion(remote, url, force)` passa o flag para `ota_version::shouldInstall(tag, instalada, force)` (já existente e testado): tag válida é aceita mesmo igual/anterior; rascunho, pré-lançamento e tag malformada seguem recusados. **Nada muda no layout persistido** - o flag só decide a checagem; depois do pedido gravado o download é o mesmo |
| Respostas do `/ota force` | aceito: `Reinstalando a versão publicada: X (instalada: Y). Reiniciando para atualizar.`; tag inválida: `Forçado, mas a versão publicada (X) não é uma versão válida. Nada foi instalado.`; sem rede: a mensagem de sempre |
| Aviso de boot | `buildBootMessage()` (main.cpp) escolhe pelo `TEST_MODE`: **produção** = `MoniDG reiniciado` / `Motivo: ...` / `Firmware: ...`; **teste** = o banner de bancada (dev + boot #, motivo, rede, heap, faixa). A nota de falha de OTA aparece nos dois (evento operacional). **Desde a secao 24 nao ha mais `Rodou:` nem `Hora:`** |
| `/s` ampliado | `StatusInfo` (novo, em `include/status_msg.h`) + `buildStatusMessage()`: `MoniDG DG-01 \| boot #43`, `Firmware`, `Motivo`, `Uptime`, `Rede` (ou `sem conexao`), `Heap`, `Energia` (4 glifos) e, desde a secao 22, `Estado inalterado por <duracao>` (ou `duração desconhecida`). **A secao 24 removeu `Rodou antes` e `Hora`** |
| ~~`Rodou antes`~~ | **Removida na secao 24**: `formatPreviousRun()` deixou de existir; o dado continua no Serial (`BOOT: registro #N \| execucao anterior: ...`) |
| `/help` | `buildHelpMessage()` em `include/status_msg.h` (puro), no molde do MoniRes: `<b>Comandos disponíveis</b>`, blocos `<u>Operacionais:</u>` / `<u>Administrativos:</u>` e ` - ` antes da descrição. Enviado em silêncio, como o `/s` |
| Harness | `testTgCommandParsing()` 10 -> 23 verificações, `testStatusMessage()` 22 -> 30 e `testHelpMessage()` (novo, 15) - **829 verificações, 0 falhas**. O teste do `/help` confere que a lista publicada e o parser aceitam **exatamente** os mesmos comandos |
| Build | `SUCCESS`, 0 warnings, Flash 1.064.109 B (67,7%), RAM 51.208 B (15,6%); `dist/MoniDG.bin` = **1.070.688 B** (MD5 `047f9dde...`) |

**A confirmar em placa (1.7.7)**: `/help` no chat de teste; `/ota` (deve dizer que já está atualizado) e
`/ota force` (deve reinstalar a mesma versão e reiniciar) — **este só depois de publicar a v1.7.7**, porque
enquanto a `latest` for a 1.7.3 o force instala a 1.7.3 (downgrade real, exige nova gravação por USB);
`/s` com as linhas novas; e, com `TEST_MODE = false`, o aviso de boot de três linhas. Nenhuma migração de
`state.bin` é necessária (layout inalterado em 1244 B).

## 12. Revisão estática de dez/2026 - lote 1 (fila de telemetria, `editQueue`, TLS, sentinela e marcador OTA)

Revisão do código da 1.7.7 voltada aos caminhos de falha (rede, flash, reboot e combinações de estado), não
ao caminho feliz. Cinco correções, todas isoladas: nenhuma altera o layout persistido (`state.bin` continua
em 1244 B) nem o contrato de telemetria publicado no ThingsBoard.

| # | Achado | Como ficou |
|---|---|---|
| F18 | **A FALTA confirmada depois do primeiro sync podia parar a fila do ThingsBoard.** `onTimeSynced()` resolvia `alive.timestamp`, `tgTimestamp`, `tgPending2Ts` e `lastFallTs`, mas **não** `redeFailStarted`. Se o NTP sincronizasse DURANTE a carência de 15 s, a FALTA era enfileirada com `SessionMillis` e `publishPendingTb()` parava nesse registro - a fila é FIFO, então **nenhum evento posterior** chegava ao ThingsBoard até um reboot (o sync só acontece uma vez por sessão). O aviso saía como "horário desconhecido" e a duração do RETORNO ficava impossível de calcular | `onTimeSynced()` resolve `redeFailStarted` quando `redeFailGraceActive`; `serviceRedeFailGrace()` resolve de novo (defensivo) antes do `enqueue()`/`onRedeTransition()`, e o log passa a mostrar o `kind` já resolvido |
| F19 | **A `editQueue` ignorava o próprio agendamento.** `stickerAttemptEdit()` grava `nextAttemptEpoch` (900 s ou o `retry_after`), mas `serviceStickerMaint()` chamava a edição da cabeça da fila **sem** `stickerDecide()`: com link ruim cada passo do loop fazia um HTTPS bloqueante (cegando a aquisição) e, na falha, um `saveState()` que reescreve `state.bin` | a cabeça da fila passa pela MESMA decisão pura dos slots (`stickerDecide(...) == StickerAction::Edit`), então a falha transitória agenda a próxima tentativa como nos demais jobs |
| F20 | **`setHandshakeTimeout()` recebido em milissegundos.** O core multiplica o argumento por 1000 (`handshake_timeout = valor * 1000` em `WiFiClientSecure.cpp`), então `10000` no MQTT significavam **2 h 46 min**, `OTA_HTTP_TIMEOUT_MS` no OTA significavam **4 h 10 min** e o Telegram ficava com o default de 120 s. Um handshake pendurado (TCP conectado com perda silenciosa) congelava o loop por minutos, sem o Task WDT intervir | `include/config.h` ganhou `TLS_HANDSHAKE_TIMEOUT_S = 10` (unidade documentada, medida em placa: 2-3 s); MQTT (`telemetry.cpp`) e Telegram (`telegram.cpp`) usam-na; o OTA passa `OTA_HTTP_TIMEOUT_MS / 1000UL` nos dois clientes |
| F21 | **`lastFallTs` vazio virava epoch no primeiro sync.** `resolveSessionTimestamp()` aceita qualquer `SessionMillis <= syncMillis`, inclusive `value == 0` - a sentinela de "nunca houve FALTA". Sem guarda, o campo vazio era resolvido para o instante do boot e podia produzir uma duração fictícia num RETORNO sem queda prévia | `onTimeSynced()` só resolve quando `lastFallTs.value != 0`, o mesmo critério que `include/session_lifecycle.h` já aplica no rebaixamento; `testLastFallSentinel()` documenta o perigo e a guarda |
| F22 | **O marcador de OTA podia contaminar o boot seguinte.** `pendingBootReason` só era limpo quando o aviso de boot era **entregue** ao Telegram; sem credencial, sem rede ou com queda de energia antes do envio, o boot seguinte (POWERON/WATCHDOG) era classificado como "Atualização OTA (/ota)" no chat e no ThingsBoard | `setup()` zera o marcador logo após `runPendingOtaIfRequested()`: o motivo já está em `bootReasonCode` (RAM), usado pelo snapshot obrigatório e pelo aviso. No caminho de sucesso o OTA já reiniciou, então o trecho só roda quando nada foi instalado |

| Item | Valor |
|---|---|
| Harness | `testLastFallSentinel()` (novo, 11 verificações) - **840 verificações, 0 falhas** (814 sem ArduinoJson) |
| Build | `SUCCESS`, 0 warnings, Flash 1.064.213 B (67,7%), RAM 51.208 B (15,6%) |
| Persistência | `sizeof(PersistedState)` inalterado (1244 B) - sem migração, `kLegacySizes` intocado |

**A confirmar em placa**: (a) FALTA confirmada **depois** do primeiro sync (a fila do ThingsBoard deve
drenar, sem parar no registro da queda); (b) sticker apagado com link instável (a edição deve respeitar
`nova tentativa em 900s`, sem repetir a cada passo do loop); (c) um boot após `/ota` sem Telegram (o motivo
publicado deve ser o real, não "Atualização OTA").

## 13. Revisão estática de dez/2026 - lote 2 (integridade do `pending.bin`, comandos que reiniciam, troca de ambiente)

Segundo lote da mesma revisão: tudo o que pode **perder histórico** ou **reiniciar sem cumprir o comando**.
Nenhuma mudança de layout persistido (`state.bin` continua 1244 B; `pending.bin` continua RDG2 16 B/registro).

| # | Achado | Como ficou |
|---|---|---|
| F23 | **A reescrita de `pending.bin` podia promover um arquivo truncado.** `migrateLegacyFormat()` e `transformRecords()` (usada no saneamento do boot, no rebaixamento de sessão e na conversão pós-NTP) gravavam o temporário **sem conferir o retorno de `dst.write()`** e promoviam com `rename()`. Com a partição cheia, a cópia parava no meio e o histórico íntegro era substituído por um truncado. Agravante: o orçamento de 512 KiB numa partição de 896 KiB impedia a convivência das duas cópias acima de ~430 KiB | (a) cada escrita é conferida e o tamanho do temporário é validado contra os bytes escritos; qualquer escrita curta remove `PENDING_TMP` e **preserva o original**, com log explícito; (b) `include/tb_copy_budget.h` (novo, puro e testado no host) decide se há espaço para as duas cópias **antes** de criar o temporário; (c) `TB_LOG_BUDGET_BYTES` passou de 512 KiB para **384 KiB**, para o pior caso caber com margem |
| F23b | **`begin()` reprovado pulava o rebaixamento de sessão.** O `setup()` só chamava `invalidateSessionTimestamps()` quando `tbQueue.begin()` retornava `true`; com o reparo recusado, um `SessionMillis` de sessão anterior sobrevivia e a conversão pós-NTP o resolveria contra a referência nova - exatamente a "época inventada" que a arquitetura proíbe | o rebaixamento passou a ser chamado **independentemente** do reparo (`transformRecords()` é no-op seguro para formato desconhecido/arquivo ausente) |
| F24 | **`/reboot` e `/ota` reiniciavam sem confirmar a persistência.** `saveState()` era `void` (gravava ou não, só logava). Sem gravar o `tgUpdateOffset`, o `/reboot` volta no boot seguinte e se repete; no `/ota`, o aparelho respondia *"Reiniciando para atualizar"* e reiniciava **sem o pedido gravado** - nada era instalado | `saveState()` devolve `bool` (a gravação já inclui verificação por leitura de volta em `state_store.cpp`). Os dois comandos agora **gravam primeiro, conferem, e só então** respondem/reiniciam; em falha fazem rollback dos campos (`tgUpdateOffset`, `otaRequested`, `otaAssetUrl`, `pendingBootReason`) e avisam o operador |
| F25 | **A troca de ambiente herdava a carência da queda e o espelho da linha visual.** `resetCrossEnvironmentStore()` limpava filas, IDs e offsets, mas não `redeFailGraceActive`/`redeFailStarted`/`redeFailState`: uma queda medida no ambiente anterior podia ser confirmada no novo (ThingsBoard e chat recebendo um evento que nunca mediram). O espelho em RAM da linha visual também sobrevivia, e `enqueueVisual()` suprimiria por "duplicata" a **primeira** linha do chat novo | a troca de ambiente zera a carência e o snapshot (`redeFailState`), reinicia a referência monotônica e invalida o espelho (`visualStateKnown = false`, `lastVisualState` zerado), de modo que a primeira transição do destino novo é sempre publicada |

| Item | Valor |
|---|---|
| Harness | `testTbCopyBudget()` (novo, 8 verificações) - **848 verificações, 0 falhas** |
| Build | `SUCCESS`, 0 warnings, Flash 1.065.529 B (67,7%), RAM 51.208 B (15,6%) |
| Persistência | `state.bin` 1244 B e `pending.bin` RDG2 inalterados - sem migração |

**A confirmar em placa**: (a) partição cheia (`pending.bin` no teto de 384 KiB) com migração pendente - o log
deve dizer `original preservado` e o histórico não pode encolher; (b) `/reboot` e `/ota` com `state.bin`
ilegível (por exemplo, partição cheia) - devem **recusar** e continuar operando, sem repetir o comando;
(c) trocar `TEST_MODE` com uma carência aberta - o chat/ThingsBoard do destino novo não pode receber a
FALTA do ambiente anterior e a primeira linha visual deve aparecer.

## 14. Revisão estática de dez/2026 - lote 3 (relógio de longo prazo, `getUpdates` e primeiro poll)

Terceiro lote: o que só aparece depois de **semanas de uptime** ou quando o **poll de comandos** encontra um
lote que não cabe. Layout persistido e contrato de telemetria inalterados (as chaves publicadas são as
mesmas; `uptime_s` passou a ter uma fonte monotônica).

| # | Achado | Como ficou |
|---|---|---|
| F26 | **Lote que não cabe no documento travava todos os comandos.** O `DynamicJsonDocument` do `getUpdates()` é dimensionado para 5 itens com texto de 48 B (`tg_updates.h`). Se o lote não couber (mensagem longa no grupo ou falha de alocação com heap fragmentado), `deserializeJson()` falha **sem avançar o offset**: o mesmo lote volta em todo poll e `/s`, `/reboot`, `/ota` e `/help` ficam inalcançáveis até o Telegram expirar o update (~24 h). Um lote fora de ordem também podia **regredir** o cursor | (a) `include/tg_offset_skip.h` (**novo**, puro e testado no host): filtro mínimo (`result[i].update_id`) e `maxUpdateOffset()`, que devolve o maior `id + 1` ignorando ids ≤ 0 e > INT32_MAX−1; (b) `Telegram::skipUnparseableBatch()` relê o **mesmo** corpo com esse filtro, avança o offset além do lote e registra `TG UPD SKIP: lote descartado ...; comandos do lote perdidos`; (c) o offset ficou **monotônico** no laço normal (`id > 0 && id < INT32_MAX && id + 1 > offset`) |
| F27 | **O primeiro poll desistia da proteção cedo demais.** Bastava a resposta estar *enquadrada* para `firstPoll_ = false`; como `processUpdates()` podia falhar depois (JSON inválido, `ok=false`), o poll seguinte pedia `offset=0` e reentregava o backlog antigo | `processUpdates()` devolve `bool` (lote realmente consumido: parse `ok=true`, ou contingência que avançou o offset) e só então `firstPoll_` é encerrado. `Telegram` (header adaptado, não é mais cópia byte a byte) ganhou o método privado da contingência |
| F28 | **O relógio Epoch retrocedia a cada 49,7 dias e ignorava o SNTP.** `TimeSource::now()` derivava o instante de `epochAtSync_ + (millis() - millisAtSync_)`: no estouro de `millis()` (uint32) o epoch publicado **voltava ~49,7 dias**, levando junto a carência da queda, as janelas de 36/48 h dos stickers e a ordem do histórico; e como a referência era fixada uma única vez, a deriva do cristal (20-100 ppm) se acumulava. No diagnóstico, `uptime_s` (heartbeat) e o checkpoint em NVS também zeravam no mesmo prazo | `now()` passou a ler o **relógio do sistema** (`gettimeofday`, que o SNTP do ESP-IDF mantém e corrige), preservando a fração de milissegundo em `tv_usec`; se `gettimeofday` falhar, cai na referência do primeiro sync. O uptime de diagnóstico (`uptime_s` do heartbeat e o `Rodou ...` da NVS) passou a vir de `esp_timer_get_time()`, um contador de 64 bits que só reinicia em reset real |

| Item | Valor |
|---|---|
| Harness | `testOffsetSkipContingency()` (novo, 13 verificações: transbordo do documento completo, contingência com 5 mensagens longas, ids fora de ordem e ids inutilizáveis) - **861 verificações, 0 falhas** |
| Build | `SUCCESS`, 0 warnings, Flash 1.066.809 B (67,8%), RAM 51.208 B (15,6%) |
| Persistência | `state.bin` 1244 B e `pending.bin` RDG2 inalterados - sem migração |

**A confirmar em placa**: (a) mandar ao grupo uma mensagem de ~300 caracteres seguida de `/s` - o log deve
mostrar `TG UPD SKIP` uma vez e o `/s` seguinte já deve funcionar; (b) conferir no ThingsBoard que `uptime_s`
cresce de forma contínua (sem salto para zero) e que `ts` dos eventos acompanha a hora real após um dia de
operação; (c) deixar o aparelho ligado por mais de 49 dias (ensaio longo) e confirmar que o epoch publicado
não retrocede.

## 15. Revisão estática de dez/2026 - lote 4 (fila de avisos, queda transitória, estado inicial e edições)

Quarto lote: consistência do que o chat mostra e do que o histórico registra. Layout persistido e contrato de
telemetria inalterados.

| # | Achado | Como ficou |
|---|---|---|
| F31 | **O terceiro evento alternado invertia a cronologia e fechava o chat no estado errado.** Em `tgEventPush()`, um evento com a mesma direção do primeiro apenas atualizava `pendingTs` **sem olhar a segunda posição**. Em `FALTA t0 → RETORNO t1 → FALTA t2` a fila ficava `FALTA@t2` + `RETORNO@t1`: o chat recebia a FALTA de t2 **antes** do RETORNO de t1 (fora de ordem, duração inválida) e terminava em "A LUZ VOLTOU" durante um apagão - e, como a FALTA não é reconciliada pelo estado, ela não seria reenviada depois | com duas posições e três eventos, o evento do **meio** é descartado (`droppedSecond`, registrado no Serial por `onRedeTransition`): fica `FALTA@t2`, com ordem cronológica e estado atual corretos (o par completo continua no ThingsBoard). `tg_event_queue.h` ganhou o campo transiente `droppedSecond` (não persistido) |
| F32 | **Queda transitória com comutação do ATS deixava histórico e espelho no estado intermediário.** Durante a carência, a comutação (`rede=0, offgrid=1`) é uma transição confirmada e entra em `pending.bin` e na fila visual. Se a rede voltasse dentro dos 15 s, o cancelamento só atualizava `persisted.power` e retornava: o ThingsBoard e a linha de LEDs ficavam presos em `rede=0/offgrid=1` com a instalação já normalizada | nova flag de RAM `redeGraceSubEventRecorded` (zerada ao abrir/encerrar a janela e no boot): ao cancelar a carência, se houve sub-evento, o estado **atual** é registrado em `pending.bin` e na fila visual. O aviso FALTA/RETORNO continua suprimido — corrige-se histórico e espelho, não se anuncia evento |
| F30 | **A supressão do estado inicial podia dessincronizar tudo.** Se as entradas oscilassem além de `INPUT_STABILIZE_MAX_MS` no boot, `reconcileBoot()` gravava o estado **provisório** e o `InputMonitor` suprimia a primeira composição completa (`initialStatePending_`): `persisted.power` ficava preso no provisório, podendo omitir uma FALTA real e manter o `alive` com a rede caída | a supressão foi removida (`initialStatePending_` deixou de existir). O `main.cpp` já descarta o evento redundante com `samePowerState()`; se o estado estabilizado for outro, ele vira transição normalmente |
| F29 | **Recusa permanente de edição ficava na fila para sempre.** `editMessageText()` devolvia `Failed` para erros que nenhum retry resolve (403 sem direito, 400 "message can't be edited"/`message_id_invalid`/"too long"), então o job ficava na cabeça da fila de edições, tentando a cada 15 min indefinidamente | essas recusas passam a ser `EditResult::Gone` ("nada a editar"), o que faz o job sair da fila com log explícito (`edicao descartada`); o texto original permanece no chat. Erros de **configuração** (401 token, 409 webhook) continuam `Failed`, para o job não ser perdido enquanto a credencial estiver errada |

| Item | Valor |
|---|---|
| Harness | `testTgEventQueue()` reescrito para a política do terceiro evento (+8 verificações, inclui o espelho `RETORNO → FALTA → RETORNO`) - **866 verificações, 0 falhas** (827 sem ArduinoJson) |
| Build | `SUCCESS`, 0 warnings, Flash 1.067.945 B (67,9%), RAM 51.208 B (15,6%) |
| Persistência | `state.bin` 1244 B e `pending.bin` RDG2 inalterados - sem migração |

**A confirmar em placa**: (a) três quedas/retornos em sequência rápida (jumper no GPIO25) - o chat deve
terminar no estado real e o log deve registrar `terceiro evento alternado`; (b) queda de ~5 s com comutação
do ATS: após a rede voltar, ThingsBoard e a linha de LEDs devem mostrar o estado normalizado, **sem** aviso
de FALTA; (c) ligar o aparelho com os contatos oscilando por mais de 1 s: o estado publicado deve convergir
para o real; (d) apagar um sticker cuja mensagem já não é editável (antiga) - o job deve sair da fila com
`edicao descartada` em vez de repetir.
## 16. Correcao F33 - o espelho de estado do chat nao publicava a queda (10/12/2026)

Falha observada no ensaio de bancada com a 1.7.7 (build `Dec  9 2026 18:20:06`): **o chat nunca mostrou a
linha de LEDs do apagao** e, no retorno, a linha nova tambem nao saiu. A queda e o retorno em si (sticker +
texto) chegaram corretamente - o defeito era so' do espelho de estado.

Log do ensaio (trecho):

```
[22649] Transicao confirmada: rede=0 alim_rede=0 offgrid=0 gerador=0
[22649] REDE: queda detectada (graca 15000ms) ts kind=Epoch value=1796853536
[22818] TG: LEDs aguardando o aviso da queda (graca=1 fase=none fila=0)
[37659] REDE: FALTA confirmada (graca vencida) ts kind=Epoch value=1796853536
[37745] TG: snapshot da queda descartado (fila vazia; o chat ja mostra o estado atual)   <- defeito
...
[124586] TG: TRANSICAO rede=1
[125084] TG: LEDs aguardando o aviso da queda (graca=0 fase=send_ret fila=0)              <- nada enfileirado
[182831] TG estado: ... visualMsg=1154                                                   <- a linha do boot
```

| # | Achado | Como ficou |
|---|---|---|
| F33 | **O espelho de estado descartava justamente a FALTA.** `handleTransition()` retorna na transicao `rede 1 -> 0` (ela so' abre a carencia) e **nao** enfileira a linha visual; a unica linha capaz de publicar o apagao era o snapshot retro-datado de `serviceRedeFailGrace()`. Mas `visualBackDatedAccepted()` (F7, 1.7.5) descarta o snapshot quando a fila esta' **vazia**, supondo que "fila vazia => o chat ja' mostra o estado atual". Isso valia enquanto o espelho era publicado na hora; desde a espera do F16 (`visualHoldPending`) **nada e' enviado durante a carencia**, portanto a fila vazia passou a significar o contrario: que a FALTA era a **unica** linha faltando. Pior: no RETORNO a linha era suprimida como **duplicata** do espelho velho (o espelho continuava em `rede=1`, exatamente o estado de volta), entao o chat nunca registrava o apagao - `visualMsg` ficou em `1154` a sessao inteira | nova regra pura `visualEnqueuePlan()` (`include/tg_maint.h`), usada pelos dois caminhos (`enqueueVisual()` e `enqueueVisualSnapshot()`), com tres desfechos: **Skip** (fila vazia + espelho conhecido + mesmo estado), **Append** (entra no fim) e **Prepend** (snapshot retro-datado **somente** quando uma transicao confirmada dentro da janela - o ATS comutou - ja' pos um estado mais **novo** na fila: `redeGraceSubEventRecorded`). Com a fila vazia o snapshot agora **entra**, publicando o apagao depois do aviso (ordem F16 preservada) |
| F33 - efeito na queda | `FALTOU LUZ!` (sticker + texto) e, em seguida, a linha `⚪ ⚪ ⚪ ⚪`; `visualMsg` novo e o anterior apagado |
| F33 - efeito no retorno | o espelho ja' esta' em `rede=0`, entao a linha do retorno **nao** e' mais duplicata: `A LUZ VOLTOU!` e depois a linha com `🟢` |
| F33 - F7 preservado | quando o ATS comuta durante a janela, o snapshot vai para a **frente** (`Prepend`) e a ultima linha continua sendo o **estado atual** (caso medido em 09/12 11:39) |
| F33 - queda transitoria | inalterado: a carencia cancelada nao chama o snapshot, entao um piscar de rede nao publica linha nenhuma |
| F33 - sobras anteriores | se havia uma linha anterior a queda ainda na fila (ex.: a do boot), o snapshot entra **depois** dela (`Append`), preservando a ordem cronologica - caso que o `pushFront` cego inverteria |
| F33 - log | `TG: snapshot da queda dispensado (nada pendente e o chat ja mostra este estado)` (so' quando nada falta') e `TG: fila visual cheia; snapshot da queda coalescido (dropped=N)` |

| Item | Valor |
|---|---|---|
| Harness | `testVisualSendDecision()` trocou as 3 verificacoes de `visualBackDatedAccepted` por 7 de `visualEnqueuePlan` (Skip/Append/Prepend, inclui o caso da fila vazia e o das sobras anteriores) - **870 verificacoes, 0 falhas** (831 sem ArduinoJson) |
| Build | `SUCCESS`, 0 warnings, Flash 1.067.953 B (67,9%), RAM 51.208 B (15,6%) |
| Persistencia | `state.bin` 1244 B e `pending.bin` RDG2 inalterados - `VisualQueue` e `PersistedState` sem mudanca de layout |
| Contrato TB | inalterado (a fila visual nunca foi para o ThingsBoard) |

**A confirmar em placa**: (a) queda de ~40 s no jumper do GPIO25 com a queda confirmada - depois do
`FALTOU LUZ!` deve entrar a linha `⚪ ⚪ ⚪ ⚪` e o log mostrar `LEDs enviados rede=0`; (b) soltar o jumper -
depois de `A LUZ VOLTOU!` deve entrar a linha com `🟢` e `LEDs antigos apagados`, sem `fila=0` no log de
espera; (c) queda de ~5 s com comutacao do ATS: a linha deve fechar no estado normalizado (nunca no estado
da queda); (d) conferir que `TG estado: ... visualMsg=` muda em toda queda e todo retorno.

Observacao do mesmo ensaio (nao e' defeito desta correcao): a tentativa de `sendSticker` as 18:59 caiu em
`[E][WiFiClientSecure.cpp:144] connect(): start_ssl_client: -1` - falha do `connect()` do core 2.0.17 (mesma
familia do F9, `-76`), sem relacao com heap (194.260 B livres). O retry de 3 s da F17 recuperou na primeira
tentativa (`SEND_RET resultado=OK ... duracao=5564ms`), como projetado.

## 17. Correcao F34 - aviso de queda demorado e faixa de estado DUPLICADA (10/12/2026)

Ensaio de bancada com a 1.7.7 (`build=Dec  9 2026 19:12:47`): o aviso da queda demorou **27,0 s** depois de
confirmado e o chat ficou com **duas faixas de LEDs**. A queda foi detectada em 44,9 s e confirmada
(carencia de 15 s) em 59,9 s; o `FALTOU LUZ!` (sticker + texto) so' saiu em 81,9-87,4 s, e a faixa em 100,4 s.

```text
[44861] Transicao confirmada: rede=0 ...            <- queda
[59883] REDE: FALTA confirmada (graca vencida)     <- carencia vencida
[60888] TG: DEL_FALL inicio id=1155
[63699] TG: DEL_RET inicio id=1157                  <- exclusao do sticker de RETORNO ANTERIOR
[70293] TG HTTP: deleteMessage ... first_byte=NONE ... result=NO_DATA_TIMEOUT
[70340] TG: retry fase=del_old tentativa=1 em=3000ms
[73357] TG: DEL_RET inicio id=1157                  <- 12,3 s perdidos ANTES do aviso
[76324] TG: SEND_FALL inicio                        <- o sticker da FALTA
[82063] TG: TEXT_FALL inicio                        <- o texto
[87431] TG: FALTA concluida total=26993ms
[87576] TG DIAG: sendMessage write_ret=240          <- faixa #1: saiu inteira, resposta perdida
[94134] TG HTTP: sendMessage ... result=NO_DATA_TIMEOUT
[97175] TG: sendMessage inicio                      <- faixa #2 (a MESMA linha, enviada de novo)
[100092] TG: sendMessage ... result.message_id=1165 <- a #1 (1164) ficou orfa no chat
```



| # | Achado | Como ficou |
|---|---|---|
| F34a | **A exclusao do sticker de RETORNO anterior estava no caminho critico do aviso.** `stepDelOld()` apagava FALTA e RETORNO antes de `SEND_FALL`, e a exclusao do RETORNO gastou 12,3 s (NO_DATA_TIMEOUT de 6,6 s + espera de 3 s + nova tentativa de 2,7 s) - 46% do atraso depois da confirmacao. Apagar o sticker do RETORNO anterior nao e' necessario para o "FALTOU LUZ!" sair | `stepDelOld()` apaga SO' o sticker da FALTA. O id do RETORNO anterior passa para o campo persistido **`retDeletePendingId`** (apendice de `PersistedState`, 1244 -> 1248 B) em `stepSendFall()`, e `TelegramNotifier::serviceStickerCleanup()` o resolve **depois** da sequencia, com o chat livre (`tgPhase=NONE`, sem retry pendente). Falha transitoria agenda a proxima tentativa pela mesma curva F15/F17; slot de RETORNO ja' reutilizado nao e' aposentado (o vinculo sticker <-> texto do evento novo se mantem) |
| F34b | **Envio repetido depois de resposta perdida duplicava a mensagem.** O `request()` devolvia um unico `bool`, entao "nao saiu" e "saiu sem resposta" eram indistinguiveis. A faixa de LEDs saiu com `write_ret=240` (requisicao inteira aceita pelo TLS), a resposta nao chegou em 6 s e o retry criou outra mensagem; o `message_id` da primeira nunca foi lido, portanto ela nao podia ser apagada. A prova de que o servidor executa sem responder esta' no mesmo log: a exclusao de `1161` deu timeout e a repeticao respondeu `message to delete not found` | `include/tg_transport.h` (novo, puro e coberto pelo harness): `classifyTgRequest()` -> **Confirmed / Ambiguous / NotSent**. `Telegram::request()` devolve esse veredito (`lastTransport()`), `AMBIGUO` sai no log explicitamente (`... transporte=AMBIGUO`), e a escrita PARCIAL aborta na hora (`ESCRITA_PARCIAL`, sem esperar o deadline). Os pedidos que MUDAM o chat usam conexao TLS nova (`allowReuse=false`): o handshake concluido prova que o peer esta' vivo imediatamente antes do envio, eliminando a classe "socket keep-alive morto + escrita aceita + zero bytes" |
| F34c | **A faixa de estado era recriada a cada atualizacao** ("envia nova + apaga a anterior"), modelo que nao sobrevive a um resultado ambiguo: sem o id, a faixa anterior fica orfa | a faixa passa a ser publicada como EDICAO de uma **mensagem-ancora** (`lastVisualMessageId`) - **idempotente**, segura de repetir. `visualPublishStep()`/`tgEditOutcome()` (puros) decidem: `Edited`/`AlreadyText` = aplicado, `Gone` = ancora perdida (libera o id e republica na passagem seguinte), `Failed` = repete sem criar mensagem. A ancora deixou de ser uma faixa editada para sempre: a secao 18 (F35) mostra que ela passou a ser a **mensagem do aviso** |
| F34d | **`getUpdates()` entrava entre a falha de um envio e a retentativa**: um poll de 2,6 s no meio da sequencia | `handleTelegramCommands()` nao faz poll enquanto `telegramRetryWaiting()` estiver ativo (o envio pendente tem prioridade) |
| F34e | **O deadline de 6 s cortava respostas legitimas**: o sticker da FALTA foi confirmado com `body=5094ms` e o texto com `4802ms`; vencer o deadline com a requisicao ja' escrita e' justamente o caso ambiguo | `TELEGRAM_RESPONSE_TIMEOUT_MS` 6000 -> **8000 ms**, com teto de corpo `TELEGRAM_RESPONSE_BODY_MAX` (16 KiB) em `readBodyInto()` |


| Item | Valor |
|---|---|
| Harness | `testTgTransport()` novo (`classifyTgRequest`, `tgTransportName`, `visualPublishStep`, `tgEditOutcome`) e `testVisualBand()` (secao 18) - **975 verificacoes, 0 falhas** (936 sem ArduinoJson) |
| Build | `SUCCESS`, 0 warnings, Flash 1.071.021 B (68,1%), RAM 51.616 B (15,8%) |
| Persistencia | `PersistedState` 1244 -> **1248** -> **1636 B** (secao 18); 1244 e 1248 reconhecidos como prefixos legados (`state.bin` migra no primeiro save) |
| Artefato | `dist/MoniDG.bin` 1.077.600 B (MD5 `4F6D989B...`) |
| Diagnostico | `TG estado: ... retSticker=N retApagar=N visualFila=... faixa=N bootMsg=N visualMsg=N` (`retApagar` = exclusao adiada pendente; `faixa` = 0 nenhuma / 1 avulsa / 2 aviso) |
| Versao | 1.7.9 |

**A confirmar em placa**: (a) queda de ~40 s no jumper do GPIO25 - o texto `FALTOU LUZ!` deve sair **sem**
`DEL_RET` antes dele (o log mostra `DEL_RET` so' depois de `FALTA concluida`); (b) forcar link ruim
(afastar a placa) ate' um `transporte=AMBIGUO`: a faixa nao pode aparecer duas vezes; (c) `/s` deve
continuar respondendo, com um retry de envio pendente, em poucos segundos.


## 18. Correcao F35 - a faixa de estado viaja com o aviso e continua sendo a ultima (10/12/2026)

A correcao F34 editava a faixa no mesmo lugar para sempre: uma unica mensagem de LEDs, nunca movida. Na
bancada isso tem um defeito obvio - **depois de algumas quedas a faixa fica perdida acima de varios
avisos** e deixa de ser vista. O modelo abaixo preserva o ganho do F34 (nada de faixa duplicada) e devolve
a regra de ordem do F16.

Regras pedidas:

1. **apenas a ultima faixa e' alterada** numa transicao. As faixas anteriores ficam congeladas como
   historico dentro do aviso respectivo.
2. **a reducao dos avisos (36 h) leva a faixa junto**: o texto simplificado substitui o texto antigo, que
   era o que continha a faixa.
3. **uma faixa permanece no chat como ultima mensagem**, exceto quando depois dela houver a resposta a um
   comando (`/s`, `/h`).

| Item | Como ficou |
|---|---|
| Onde a faixa mora | `TelegramNotifier::withVisualBand()` publica o texto do aviso FALTA/RETORNO com a faixa dos LEDs no **FIM, na MESMA mensagem** (`composeVisualText()`, `include/visual_line.h`). O aviso e a faixa sao uma mensagem so', portanto o aviso continua sendo a ultima coisa do chat sem custar requisicao extra |
| Qual faixa e' editavel | a **mensagem-ancora** (`lastVisualMessageId`) carrega a faixa mais nova. `visualCarrierKind` (novo, persistido) diz o que ela e': `STANDALONE` (mensagem so' com a faixa) ou `ALERT` (texto do aviso). `visualCarrierBase` (novo, 384 B, persistido) guarda o texto do aviso SEM a faixa, para uma transicao reeditar a mesma mensagem com a faixa nova. `visualCarrierUsable()` (puro) so' aceita a ancora quando o texto-base e' conhecido - nunca reescreve uma mensagem cujo texto se perdeu |
| Regra 1 na pratica | `serviceVisualNotice()` edita SO' `lastVisualMessageId`; nada toca nas faixas antigas. E publica o estado **mais NOVO** da fila (`VisualQueue::back()`, novo) e limpa o resto: a faixa e' um espelho, reescreve-la 3 vezes numa rajada so' gastaria requisicoes |
| Regra 2 na pratica | a reducao dos 36 h (`stickerAttemptEdit`) troca o texto do aviso pelo texto simplificado - que nao tem faixa. Se aquela mensagem era a ancora, `clearVisualCarrier()` a libera e o estado atual e' enfileirado de novo (`visualStateKnown = false` forca a republicacao): a faixa volta como mensagem propria, no fim do chat |
| Regra 3 na pratica | queda/retorno: a faixa vai no fim do proprio aviso. Transicao sem aviso: a ancora e' editada (continua a ultima). Sem ancora (primeira faixa da sessao, ambiente trocado ou ancora reduzida): `serviceVisualNotice()` publica a faixa como mensagem propria, depois do aviso de boot. Resposta de `/s` ou `/h` fica depois da faixa - a unica excecao permitida |
| Faixa avulsa anterior | quando um aviso passa a ser a ancora, a faixa avulsa anterior (mensagem so' com os LEDs) fica redundante e entra em `visualDeletePendingId` (`adoptVisualCarrier()`), que o `serviceVisualNotice()` ja' drenava. Faixa dentro de aviso ANTIGO nao e' apagada: e' historico |
| Fila | `adoptVisualCarrier()` limpa a fila visual quando o estado mais novo dela e' exatamente o que a faixa acabou de mostrar - nada do que esperava precisa ser publicado |

| Item | Valor |
|---|---|
| Harness | `testVisualBand()` novo: `visualLine()` (as duas faixas medidas), `composeVisualText()` (aviso + faixa numa mensagem; faixa sozinha), `visualCarrierUsable()` (avulsa, aviso com e sem texto-base, imagem anterior ao F35) e `VisualQueue::back()` - **975 verificacoes, 0 falhas** |
| Build | `SUCCESS`, 0 warnings, Flash 1.071.021 B (68,1%), RAM 51.616 B (15,8%) |
| Persistencia | `PersistedState` 1248 -> **1636 B** (`visualCarrierKind` + `visualCarrierBase[384]` no FIM do layout; 1244 e 1248 sao prefixos legados) |
| Artefato | `dist/MoniDG.bin` 1.077.600 B (MD5 `4F6D989B...`) |
| Versao | 1.7.9 |

**Roteiro de bancada (o que observar)**

1. Queda de ~5 s (so' carencia): **nenhuma** mensagem e **nenhuma** faixa nova no chat.
2. Queda de ~40 s: o chat recebe `FALTOU LUZ!` + a faixa `⚪ ⚪ ⚪ ⚪` **na mesma mensagem** (uma bolha, nao
   duas); o log mostra `TEXT_FALL`/`TEXT_RET` e logo depois `TG: LEDs atualizados ... id=N`.
3. Soltar o jumper: `A LUZ VOLTOU!` + `⏳ Queda: ...` + a faixa nova, tudo numa mensagem; a faixa da queda
   anterior continua visivel no aviso anterior (historico congelado).
4. Comutar o ATS com a rede caida: **a faixa do ultimo aviso e' reescrita** (`LEDs atualizados`, mesmo
   `id`) e o chat continua com uma unica faixa no fim.
5. Duas quedas seguidas: cada aviso tem a sua faixa; a ultima faixa e' a da ultima mensagem.
6. `/s` e `/h`: a resposta entra depois da faixa (excecao permitida); uma transicao seguinte reescreve a
   faixa e a resposta continua ali.
7. `TG estado`: `faixa=2` com a ancora num aviso, `faixa=1` com faixa avulsa, `faixa=0` sem ancora.

**Decisao de produto a validar na bancada**: com a faixa dentro do aviso, o chat acumula uma faixa por
aviso (o que da historico) - se a bancada mostrar que isso polui, o caminho e' publicar a faixa sempre como
mensagem propria logo depois do aviso, mantendo a mesma ancora e as mesmas tres regras.

**Resposta da bancada (10/12/2026)**: a faixa por aviso foi ACEITA (o chat nao foi considerado poluido); o
que faltava era outra coisa - ver a secao 19 (achado F36): a faixa do ULTIMO retorno nao era atualizada e o
aviso de boot ainda trazia a descricao textual `Estado:`.

---

## 19. Correcao F36 - espelho do chat depois do aviso e aviso de boot com a faixa (10/12/2026)

Ensaio de bancada com o binario `build=Dec  9 2026 23:01:02` (`fw=1.7.8` - a constante `FIRMWARE_VERSION`
nao tinha sido incrementada junto com o F35). Dois defeitos, os dois no espelho de estado do chat:

1. no **ultimo RETORNO** a faixa nao foi atualizada. `TEXT_RET` publicou `id=1187` com a faixa de
   `rede=1 alim=1 offgrid=1 gerador=0` (estado contraditorio do ATS) e a transicao seguinte
   (`rede=1 alim=1 offgrid=0 gerador=0`) **nao gerou nenhum `LEDs atualizados`**: a faixa ficou com o estado
   intermediario ate' o proximo aviso.
2. o aviso de boot trazia a **descricao textual** `Estado: rede=.. alim=.. offgrid=.. gerador=..`, e a faixa
   continuava sendo uma mensagem a parte, editada num ponto antigo do chat (a faixa avulsa da sessao
   anterior) - uma segunda faixa, mostrando um estado que ja' nao era o atual.

Log do ensaio (trecho do defeito 1):

```text
[296276] TG: SEND_RET inicio
[298930] TG: TEXT_RET inicio
[301391] TG: TEXT_RET resultado=OK message_id=1187
[301684] Transicao confirmada: rede=1 alim_rede=1 offgrid=0 gerador=0
[301888] TB: publishPending fim head=0 ok=1                  <- ...e nenhum "LEDs atualizados" depois
[310979] TG estado: ... faixa=2 bootMsg=1179 visualMsg=1187  <- a faixa ficou no estado de 298930
```


| # | Achado | Como ficou |
|---|---|---|
| F36a | **O espelho do chat ficava no estado da ultima faixa AVULSA, nunca no da faixa do aviso.** `applyVisualEnqueue()` decide se uma transicao e' novidade comparando com `lastVisualState`, alimentado **so'** por `serviceVisualNotice()`. Desde o F35 a faixa tambem viaja dentro do texto do aviso (`withVisualBand()`), caminho que nao tocava esse espelho. No ensaio o espelho estava em `1,1,0,0` (ultima faixa avulsa), a faixa do aviso de RETORNO mostrava `1,1,1,0` e a transicao de volta para `1,1,0,0` foi descartada como **duplicata** com a fila vazia (`visualEnqueuePlan` -> Skip) | `TelegramNotifier::takePublishedBand()` (novo, RAM only): ao adotar a mensagem do aviso como ancora, o notifier guarda o estado que a faixa publicou e o `main.cpp` atualiza `lastVisualState`/`visualStateKnown` logo depois de `notifier.update()`. A transicao para aquele estado volta a ser publicada |
| F36b | **A fila visual sobrevivia ao aviso e podia reescrever a faixa com um estado ANTERIOR.** `adoptVisualCarrier()` so' limpava a fila quando o estado mais novo dela era exatamente o do aviso; com o snapshot retro-datado da queda (F33) ainda na fila, a passagem seguinte de `serviceVisualNotice()` editava a faixa recem-publicada com o estado do INSTANTE da queda - a faixa "pulava para tras" | a faixa do aviso e' composta de `state_->power` (o estado ATUAL, sempre o mais novo que existe), portanto a fila e' **sempre** dispensada ao adotar a ancora |
| F36c | **O aviso de boot nao era a ancora da faixa e trazia a descricao textual do estado** | `buildBootText()` (texto SEM a faixa - e' o texto-base da ancora) + `withBootBand()` (texto publicado: base + faixa no FIM, `composeVisualText()`) + `adoptBootVisualCarrier()`: o aviso de boot passa a ser `lastVisualMessageId` com `visualCarrierKind=ALERT` desde o inicio da sessao. A linha `Estado: rede=.. alim=.. offgrid=.. gerador=..` saiu do texto (nos dois modos): a faixa diz o mesmo, sem rotulo. `enqueueVisual(inputs.state())` no boot deixou de existir - publicaria uma SEGUNDA faixa |
| F36d | **Faixa avulsa da sessao anterior ficava orfa** (editada num ponto antigo do chat) | `visualSupersededStandalone()` (novo, puro, `include/visual_line.h`): quando outra mensagem passa a carregar a faixa, a faixa avulsa anterior entra em `visualDeletePendingId` e e' apagada por `serviceVisualNotice()`. Faixa dentro de um aviso ANTIGO e' historico e nao e' tocada. Id **sem tipo** (imagem anterior ao F35) tambem nao e' apagado: pode ser mensagem de outro ambiente/chat |
| F36e | **O `Estado:` dos avisos era texto e podia divergir da faixa** | nao existe mais: o estado publicado nos avisos (FALTA/RETORNO e boot) e' **so'** a faixa. O `/s` continua com `Estado: rede=.. alim=..` (ali e' relatorio sob demanda, nao espelho) |
| Diagnostico | - | `TG estado: ... faixa=N espelho=1100` - campo novo: estado da ultima faixa publicada (`-` quando nenhuma foi publicada na sessao). E' ele que decide se a proxima transicao e' novidade |

| Item | Valor |
|---|---|
| Harness | `testVisualBand()` +9 verificacoes (aviso longo composto sem truncar, `visualSupersededStandalone()` e o espelho que faz a transicao voltar a ser publicada) - **984 verificacoes, 0 falhas** |
| Build | `SUCCESS`, 0 warnings, Flash 1.071.469 B (68,1%), RAM 51.616 B (15,8%) |
| Persistencia | `PersistedState` **1636 B** - nenhum campo novo: o F36 usa `visualCarrierKind`/`visualCarrierBase` do F35 (o `visualCarrierBase` agora tambem guarda o texto do aviso de boot; o buffer e' o mesmo `VISUAL_CARRIER_BASE_MAX` = 384 B, e o banner de bancada mede ~290 B no pior caso) |
| Artefato | `dist/MoniDG.bin` 1.078.048 B (MD5 `11E0B9CC...`) |
| Versao | 1.7.9 (a constante estava em `1.7.8` no ensaio: o F35 nao a incrementou - o binario do ensaio era o do F35) |

**Roteiro de bancada (o que observar)**

1. Boot: o aviso termina na faixa dos LEDs (`🟢 🔵 ⚪ ⚪`), **sem** `Estado:`; o log mostra
   `TG: notificacao de boot enviada ... id=N` e, no diagnostico, `faixa=2 espelho=<estado> visualMsg=<esse N>`.
   `TG: LEDs enviados` **nao** aparece no boot (a faixa ja' foi com o aviso) e a faixa avulsa da sessao
   anterior sai com `TG: LEDs antigos apagados`.
2. Queda de ~40 s: `FALTOU LUZ!` + a faixa na **mesma** bolha; depois `TEXT_FALL` e
   `LEDs atualizados id=<o do aviso>`.
3. ATS comutando com a rede caida: a faixa do aviso e' reescrita (`LEDs atualizados`, mesmo `id`) **inclusive
   quando o ATS volta a um estado que ja' foi o de uma faixa anterior** - era exatamente o defeito do ensaio.
4. Retorno: `A LUZ VOLTOU!` + `⏳ Queda:` + faixa na mesma bolha; **a transicao seguinte tem de gerar
   `LEDs atualizados`** (defeito 1) e o `espelho=` do diagnostico tem de acompanhar.
5. `/s` e `/h`: continuam com `Estado: rede=..` (relatorio) e entram depois da faixa - excecao permitida.
6. Reducao dos 36 h: o texto simplificado leva a faixa junto e o estado atual e' publicado de novo como faixa
   avulsa (regra 2 do F35, inalterada).

---

## 20. Retrocesso do espelho de estado - a faixa volta a ser uma MENSAGEM por transicao (11/12/2026)

Decisao de produto, depois da bancada da 1.7.9: o modelo do F34c/F35 (publicar a faixa como **edicao** de uma
mensagem-ancora, para nunca duplicar mensagem) resolveu o problema errado. **O Telegram nao notifica uma
edicao**, e o operador precisa ser avisado de cada mudanca de estado. O espelho volta a ser uma mensagem nova
por transicao, com tres regras pedidas:

1. os avisos de queda e retorno continuam com a faixa no fim, mas com os estados do **momento da composicao**
   (uma queda detectada no segundo 0 e avisada no segundo 15 traz os LEDs do 15);
2. perder uma transicao quando a proxima chega logo depois e' aceitavel - e' melhor UMA faixa com o estado
   final do que duas faixas quase iguais (offgrid desliga aos 0 s, gerador entra aos 2 s);
3. as faixas **ficam no chat**: uma faixa nova nao apaga a anterior. Unica excecao: a reducao dos 36 h, que
   substitui o texto do aviso antigo e leva junto a faixa que viajava nele (confirmado como aceitavel).

| Item | Como ficou |
|---|---|
| Publicacao da faixa | `serviceVisualNotice()` (main.cpp) sempre cria uma mensagem NOVA (`sendText`), com notificacao (`VISUAL_BAND_SILENT = false`). Nao existe mais edicao da faixa nem "mensagem-ancora" |
| Estado mostrado | `persisted.power` (o ultimo estado confirmado) no instante do envio. A fila visual passou a ser so' o **sinal** de que houve mudanca - o snapshot guardado nela continua sendo o do instante da transicao (historico e ordem cronologica), mas nao e' mais o que se publica |
| Coalescencia | `visualBandQuietElapsed()` (novo, puro, `include/tg_maint.h`): enquanto a ultima transicao entrou ha' menos de `VISUAL_BAND_COALESCE_MS` (2 s), a faixa espera - a rajada vira uma mensagem com o estado final e o grupo nao e' inundado (limite de 20 msg/min) |
| Faixa do aviso | `withVisualBand(base, state_->power)` inalterado em forma, agora documentado como "estado do instante da composicao". O aviso de boot tambem continua terminando na faixa (`withBootBand`). **SUPERADO pelo achado F40 (secao 31): a faixa do aviso passou a ser o snapshot do EVENTO congelado na confirmacao - o estado do envio pintava um "FALTOU LUZ!" com a rede ja' de volta (25/12/2026)** |
| Faixas anteriores | nao sao mais apagadas. `visualSupersededStandalone()` e `visualCarrierUsable()` (puros) foram REMOVIDOS junto com `adoptVisualCarrier`/`clearVisualCarrier`/`editVerdict` |
| Exclusao herdada | `discardLegacyBandDeletion()` (main.cpp, chamado no `setup()`): um `visualDeletePendingId` de uma imagem 1.7.9 e' apenas **descartado**, com log (`faixa id=N mantida no chat ... exclusao pendente da 1.7.9 descartada`). Nada e' apagado |
| Reducao dos 36 h | o texto simplificado continua substituindo o aviso e levando a faixa junto. O bloco que **republicava** o estado atual depois da reducao foi removido: republicar criaria uma mensagem (com notificacao) para um estado que nao mudou |
| Resposta ambigua | `visualBandOutcome()` (novo, puro, `include/tg_maint.h`): `Published` / `Ambiguous` / `Retry` / `Abandon`. Um `AMBIGUO` conta como publicado (o pedido saiu inteiro; repetir criaria uma segunda mensagem igual e nao ha' mais ancora idempotente) e sai no log. `Retry` mantem a fila; `Abandon` marca o boot como sem entrega |
| Retencao do aviso de boot | INALTERADA (Model B: um aviso no chat). E' a unica exclusao que sobrou no caminho da faixa e ela **funciona** - ver abaixo |
| Diagnostico | `TG estado` perdeu a coluna `faixa=` (nao ha' mais ancora); `espelho=` e `visualMsg=` (id da ultima faixa publicada) continuam |
| Camada pura | `TgEditVerdict`/`TgEditOutcome`/`tgEditOutcome`/`VisualPublishStep`/`visualPublishStep` REMOVIDOS de `include/tg_transport.h` (so' a faixa usava; a reducao dos 36 h fala direto com `Telegram::EditResult`) |

### A pergunta da regra 3: as exclusoes antigas funcionam?

Sim, e estao nos registros dos ensaios:

| Ensaio | Evidencia | Veredito |
|---|---|---|
| Fase 5 (09/12 10:57) | `notificacao de boot enviada ... id=1001` + `notificacao de boot anterior apagada` (999) | o bot apaga o aviso de boot anterior |
| Fase 5 (09/12 10:57) | `LEDs enviados ... id=1002` + `LEDs antigos apagados` (1000) | a exclusao da faixa antiga tambem funcionava (modelo antigo) |
| Etapa 11a (15:13) | `id=812` enviado + `notificacao de boot anterior apagada` (811) | confirmado de novo, com outro id |

Ou seja: **nao e' preciso permissao de administrador** para apagar mensagem que o proprio bot enviou dentro de
48 h - esse e' o limite da Bot API (`deleteMessage`), e a manutencao dos stickers trabalha em 36 h justamente
para caber nele. A recusa permanente (`403` / `400 message can't be deleted`) so' aparece para mensagem de outro
autor ou fora da janela, e ja' e' tratada como `DeleteResult::Impossible` (o id e' descartado e a sequencia
segue).

O que **nunca** foi exercitado ao vivo e' a manutencao de 36 h (exigiria 36 h de bancada): a politica pura esta'
coberta por `testStickerPolicy`/`testStickerFlow`, e o caminho de rede usa as mesmas funcoes de delecao/edicao ja'
provadas nos ensaios acima. Fica registrado como pendencia de bancada longa.

| Item | Valor |
|---|---|
| Harness | `testTgTransport()` (vereditos do transporte + `visualBandOutcome`) e `testVisualBand()` (composicao, espelho e a janela `visualBandQuietElapsed`, inclusive perto do rollover de `millis()`) - **1022 verificacoes, 0 falhas** |
| Build | `SUCCESS`, 0 warnings, Flash 1.070.565 B (68,1%), RAM 51.624 B (15,8%) |
| Persistencia | `sizeof(PersistedState)` **inalterado em 1636 B** (nenhum campo novo; os campos da ancora viraram legado) |
| Versao | 1.8.0 (a constante estava em 1.7.9; o retrocesso muda comportamento observavel no chat) |

**Roteiro de bancada (o que observar)**

1. Boot: o aviso termina na faixa; `visualMsg=<id do aviso>`; o aviso de boot ANTERIOR sai
   (`notificacao de boot anterior apagada`) e **nenhuma** faixa e' apagada.
2. Cada transicao confirmada gera **uma mensagem nova** com a faixa e **notifica** o grupo
   (`TG: LEDs enviados ... id=N`), com a faixa anterior preservada logo acima.
3. Duas transicoes em menos de 2 s: **uma** mensagem, com o estado final.
4. Queda de ~40 s: `FALTOU LUZ!` + faixa (estados do instante do envio - **superado pelo F40/secao 31**: desde a 2.1.6 e' o snapshot do evento, congelado no fim da carencia) na mesma bolha; soltar o jumper:
   `A LUZ VOLTOU!` + `⏳ Queda:` + faixa, e a transicao seguinte publica **outra** mensagem de faixa.
5. Forcar link ruim ate' um `transporte=AMBIGUO`: aparece o log `resposta AMBIGUA ... (nao sera repetida)` e
   **nenhuma** segunda faixa igual e' enviada.
6. `/s`, `/h`, `/reboot`: inalterados. A resposta do `/s` continua com `Estado: rede=..` (relatorio).
7. `TG estado`: sem `faixa=`; `espelho=` acompanha a ultima faixa publicada.

> Nota de compatibilidade: quem sobe da 1.7.9 para a 1.8.0 mantem o estado (mesmo `sizeof`). O chat continua
> com as faixas antigas, inclusive as que estavam dentro dos avisos, e a primeira faixa da sessao nova e' a do
> aviso de boot.

## 21. Rodada final para producao (12/12/2026) - achado F37

Ultima revisao antes de colocar em producao. Cada achado dos tres relatorios foi conferido **ja' corrigido**
no codigo atual (ver secoes 12 a 15); os itens que ainda estavam abertos foram tratados nesta rodada, com
numeracao unica **F37**.

| # | Achado | Como ficou |
|---|---|---|
| F37a | **O `Authorization` do `/ota` vazava para o CDN.** `Ota::run()` usava `HTTPC_FORCE_FOLLOW_REDIRECTS` e o `setURL()` do HTTPClient do core troca a URL **sem limpar `_headers`**: o PAT configurado para `api.github.com` era reenviado ao host do asset | download em DUAS ETAPAS: cada salto e' uma requisicao nova (`HTTPC_DISABLE_FOLLOW_REDIRECTS`), o token vai SO' na origem e `OTA_MAX_REDIRECTS` (2) limita os saltos; `Location` relativo e' recusado |
| F37b | **A consulta de versao podia bloquear 15 s e aceitar corpo cortado.** `readBoundedBody()` ignorava `Content-Length`, nao tratava `chunked` e o `OtaBody` (puro, testado) nao era usado | consulta em HTTP/1.0 (`Connection: close`), leitura limitada por `OtaBody::effectiveCap()` e veredito unico por `OtaBody::classify()` (vazio/grande/incompleto/JSON invalido/sem memoria), com o resultado no log |
| F37c | **O ultimo bloco do download pedia sempre 1024 B** e esperava o timeout do socket antes do `Update.end()` | leitura limitada ao que falta do `Content-Length` + `setReuse(false)` |
| F37d | **URL do asset truncada em silencio** e o asset escolhido pelo primeiro `break` (nome duplicado passava) | exige UMA ocorrencia do nome (politica de `selectAssetUrl`) e valida `OTA_ASSET_URL_MAX` antes de persistir (em `checkVersion()` e no `/ota`) |
| F37e | **`/ota force` sem confirmacao**: um unico comando podia reinstalar/downgrade | dois passos: `/ota force` **consulta a release, arma** (RAM, `TELEGRAM_OTA_FORCE_CONFIRM_MS` = 30 s) e mostra as duas versoes; `/ota force ok` **confirma**. `tg_commands.h`/`telegram`/`main`/`/help`; janela pura `otaForceConfirmValid()` coberta no harness |
| F37f | **`/s` mostrava uptime de `millis()`** (voltava a zero em 49,7 dias, contra o heartbeat do ThingsBoard). Trocar so' a fonte nao bastava: o `formatUptime()` copiado recebe **ms** em uint32 - exatamente 49,7 dias | `StatusInfo::uptimeSeconds` (contador monotonico de 64 bits, em segundos) + `formatUptimeSeconds()` (formato identico ao copiado, sem o limite); `formatUptime(ms)` fica intocado para o contrato e os testes antigos |
| F37g | **`Connection: close` do Telegram era apenas logado**; o socket era reusado e custava um `NO_DATA_TIMEOUT` de 8 s | a conexao e' descartada ao fim da resposta |
| F37h | **Underflow no log da troca de ambiente** (`count() - head` com a fila truncada imprimia ~4 bilhoes) | subtracao protegida |
| F37i | **Instrumentacao pesada no caminho do loop**: `printHistory()` varria o `pending.bin` inteiro (um open/seek/read/close por registro, ate' ~24,5 mil) no boot **e** dentro de `onTimeSynced()` | varredura limitada a `HISTORY_DIAG_MAX`, com aviso de "varredura limitada"; `HISTORY_DIAG_FULL_SCAN` reativa o modo completo e a chamada dentro de `onTimeSynced()` foi removida |
| F37j | **Instrumentacao de bancada na imagem de campo** | `BENCH_FEATURES` (false no repositorio) dobra fora `BENCH_EPOCH_SEED_*`, `BENCH_OTA_URL`, `isPlainHttp()` e o desvio de CA para `api.telegram.org` (flash **-1.648 B**) |
| F37k | **Configuracao sem efeito**: `ACTIVE_TELEGRAM_CHAT_ID2` era derivado e documentado, mas nenhum codigo o consultava (segundo chat nunca funcionou) | removido, junto de `TELEGRAM_CHAT_ID2_*` (`credentials.h`, `secrets.h.example`, `secrets.h`). `FIRMWARE_STAGE` tambem saiu: o banner de uma 1.8.0 dizia "Etapa 12" |
| F37l | **Harness impossivel de reconstruir na maquina atual**: o README mandava usar um MinGW do PlatformIO que nao esta mais instalado, e o `clang++` 18.1.8 existe mas nao tem SDK/libc de host | `tools/test_host.ps1` (novo): testa o compilador candidato com uma compilacao real, compila em `%TEMP%` (sem binario no repositorio) e explica o que instalar quando nao ha nenhum |

| Item | Valor |
|---|---|
| Build | `SUCCESS`, **0 warnings**, Flash 1.069.753 B (68,0%), RAM 51.632 B (15,8%) |
| Harness | compilado com `-c` pelo g++ do ESP32 (8.4, C++17): **sem avisos** (as suites novas e a alterada compilam). A EXECUCAO depende de um compilador de host, ausente nesta maquina (F37l) - pendente de rodar onde houver um |
| Persistencia | nenhum campo novo: `sizeof(PersistedState)` inalterado (1636 B); `state.bin`/`pending.bin` sem mudanca de layout |
| Versao | 1.8.0 nesta rodada (o bump para **2.0.0** veio em commit separado, junto do esquema eletrico) |

Decisoes e riscos aceitos para o campo estao em **`docs/PENDENCIAS_PRODUCAO.md`**.

## 22. Ajustes de produto no /s e no /ota force (12/12/2026)

Pedidos da revisao de produto, sem mudanca de arquitetura e sem tocar na logica de transicoes/carencia.

| Item | Como ficou |
|---|---|
| `/s` sem a linha `Estado: rede=.. alim=.. offgrid=.. gerador=..` | a linha repetia os quatro glifos da linha `Energia`. Saiu |
| `/s` com a duracao do estado atual | `Estado inalterado por 1d 2h 5m 7s`, a partir do novo campo persistido `PersistedState::powerSince` (instante da ultima mudanca CONFIRMADA - o mesmo carimbo do registro de historico). A duracao so' e' publicada quando os carimbos sao comparaveis (Epoch com Epoch, ou SessionMillis do mesmo boot) - a MESMA regra do `Queda:` do RETORNO; caso contrario a linha diz `duração desconhecida` |
| `powerSince` e o reboot | um Epoch NAO e' rebaixado (a contagem continua entre reinicios); um SessionMillis de sessao anterior vira `LostSession` (`session_lifecycle.h`). No boot o campo so' muda quando o estado REALMENTE mudou (ou quando nao havia historico confiavel/reset de ambiente) |
| `/ota force` com as duas versoes | o primeiro comando CONSULTA a release (sem instalar) e responde `Versão instalada: X` / `Versão publicada no GitHub: Y` / `Tem certeza? ... em até 30s: /ota force ok`. Consulta falhando ou tag invalida/rascunho/pre-lancamento NAO armam o pedido, cada caso com mensagem propria |
| Janela de confirmacao | `TELEGRAM_OTA_FORCE_CONFIRM_MS` 2 min -> **30 s**, no texto do comando, na mensagem de expiracao e no `/help` |

| Item | Valor |
|---|---|
| Persistencia | `sizeof(PersistedState)` 1636 -> **1644 B** (`powerSince` apendado no fim); `1636` entrou em `kLegacySizes`, entao um `state.bin` de 1.8.0 e' migrado no primeiro save (prefixo exato) |
| Build | `SUCCESS`, 0 warnings, Flash 1.071.529 B (68,1%), RAM 51.648 B (15,8%) |
| Versao | **2.0.0** (bump em commit separado, `bcc77cd`); este build ja' compila com 2.0.0 |
| Harness | compila sem avisos (`-c`, g++ do ESP32): `testStatusMessage` cobre a linha nova (com e sem duracao), `testStateMigration` cobre 1644 B + o prefixo de 1636, `testSessionLifecycle` cobre o rebaixamento de `powerSince` e `testOtaForceConfirmation` usa a janela de 30 s |

## 23. `/s` sem resposta (12/12/2026) - retentativa da resposta e rastro do poll adiado

Sintoma: depois do aviso de boot (**boot #75**, 08:23), um `/s` enviado em seguida nao foi respondido.

O que o proprio aviso mostra:
- `Motivo: Watchdog de hardware` = `ESP_RST_WDT` do boot **anterior** e `Rodou: 0h 00m` (o checkpoint
  zera uptime/RSSI em todo boot): a sessao anterior durou **menos de 5 min** e terminou num reset por
  watchdog. Vale investigar aquela sessao com o log dela (o `/s` e' outro assunto).
- `Hora: sem NTP` mas o aviso saiu: o relogio do sistema veio do **RTC** (o `TimeSource` e' que ainda nao
  sincronizou), portanto o TLS estava valido e o envio do aviso confirma a conectividade.

Duas causas possiveis para o `/s` ficar sem resposta, com o que foi feito em cada uma:

| Causa | Como reconhecer no Serial | O que mudou |
|---|---|---|
| O comando ainda NAO foi lido: `getUpdates` adiado por uma sequencia FALTA/RETORNO em voo (ate' `TELEGRAM_PHASE_STUCK_MS` = 2 min) ou por um backoff de envio, somado ao espacamento de 20 s entre polls | agora sai `TG POLL: adiado (fase=... notificando=... retry=...)` no maximo a cada 15 s | rastro novo (so' diagnostico) |
| O comando foi lido e a RESPOSTA falhou (handshake TLS/`NO_DATA_TIMEOUT`); o comando ja' tinha sido consumido e a resposta **nao era retentada** (risco aceito ate' aqui) | `TG: resposta nao entregue agora; sera reenviada (transporte=...)` e depois `TG: resposta pendente entregue` | `/s` e `/help` passam a ter **um slot de reenvio** (RAM, `sendCommandReply()`/`servicePendingReply()`): fora da sequencia, com o mesmo backoff dos avisos e descarte apenas em erro fatal |

| Item | Valor |
|---|---|
| Codigo | `sendCommandReply()` (usado por `/s` e `/help`) + `servicePendingReply()` no loop, antes da faixa; `TG POLL: adiado` como diagnostico |
| RAM | `+640 B` estaticos (um slot de resposta) + um contador de log; layout persistido inalterado |

Na proxima ocorrencia, capturar a serial (`tools\captura_serial.cmd -Seconds 120`, que detecta a porta
automaticamente) e procurar
`TG UPD ITEM ... class=STATUS`, `Comando /s recebido`, `TG POLL: adiado` e `TG: status /s resultado=...`.

## 24. Mensagens do boot e do /s enxutas (12/12/2026)

Pedido de produto depois do ensaio de 12/12 (captura `cap_diag`). Duas linhas saíram do **aviso de boot
(modo teste)** e do **`/s`**:

| Linha removida | Por que era inútil |
|---|---|
| `Rodou antes: 0h 00m, heap 229k (min 229k), RSSI 0` | o checkpoint de boot zera uptime/RSSI em **todo** boot (`boot_record::begin()`), então depois de qualquer reinício a linha sempre mostrava `0h 00m ... RSSI 0`. O detalhe real da execução anterior continua no Serial (`BOOT: registro #N \| execucao anterior: ...`) |
| `Hora: sem NTP (sincroniza depois)` | o aviso de boot sai ~2 s depois de ligar, ou seja, **sempre** antes do primeiro NTP; e no `/s` o que o operador precisa é a duração do estado (seção 22) |

| Item | Valor |
|---|---|
| `/s` agora | `MoniDG ... \| boot #`, `Firmware`, `Motivo`, `Uptime`, `Rede`, `Heap`, `Energia` e `Estado inalterado por ...` |
| Aviso de boot (teste) | `MoniDG reiniciado (dev ..., boot #)`, `Firmware`, `Motivo`, `Rede`, `Heap` + faixa no fim. Produção continua com as três linhas |
| Código | `StatusInfo::previousRun`/`clockText` e `formatPreviousRun()` removidos; `buildBootText()` e `buildStatusMessage()` sem as linhas |
| Diagnóstico | `ssl_code` deixou de imprimir o descritor do socket (48/49) como se fosse erro de TLS: só valor **negativo** (erro mTLS de verdade) sai como número; sucesso sai `ssl_code=ok` |
| Harness | `testStatusMessage` confere a AUSÊNCIA das duas linhas |

## 25. Partição de core dump e ensaio de 2 h (12/12/2026)

**Core dump.** Todo boot imprimia `E esp_core_dump_flash: No core dump partition found!`: sem a partição,
um panic (`Guru Meditation`) não deixava evidência nenhuma no aparelho. A antiga "reserva final"
(64 KiB @0x3F0000) virou a partição `coredump` (`data` / subtype `0x03`).

| Item | Valor |
|---|---|
| Tabela | `nvs`, `otadata`, `app0`, `app1`, `spiffs` **inalterados**; entrou `coredump 0x3F0000 0x10000` |
| LittleFS | mesmo offset/tamanho (0x310000, 896 KiB): `state.bin`/`pending.bin` sobrevivem à gravação da tabela. Confirmado no boot: `state.bin carregado`, `FS total=917504 used=24576` |
| Boot após a gravação | `build=Dec 12 2026 08:47:26`, `MD5 25e42ef1507ed8b37fc1ab3cb663a1ad`, `SLOT app0` e **sem** a linha de erro do core dump |
| Leitura/limpeza | `esptool.py read_flash 0x3F0000 0x10000 coredump.bin` / `erase_region 0x3F0000 0x10000` (comandos no cabeçalho do `partitions.csv`) |
| Artefato | `dist/MoniDG.bin` **1.078.304 B**, MD5 `25E42EF1507ED8B37FC1AB3CB663A1AD` — **igual ao MD5 do banner da placa**, ou seja, e' exatamente a imagem gravada (candidata da release 2.0.0) |
| Ferramenta | `tools/analisa_ensaio.ps1`: o contador de boots procurava `MoniDG_ESP32 - ` (sufixo do `FIRMWARE_STAGE`, removido); agora casa `^\s*MoniDG_ESP32\s*$` |
| Captura | `tools/captura_serial.ps1` grava em lote (4 KiB/200 ms), lê por `ReadExisting()` com `ReadBufferSize` de 16 KiB e decodifica UTF-8 (antes: `AutoFlush` por linha perdia 1–5 % das linhas nas rajadas e o ASCII trocava os acentos por `?`). O firmware de bancada usa `Serial.setTxBufferSize(4096)` atrás de `BENCH_FEATURES` |

**Ensaio de 2 h (08:55:15 → 10:55:16) - PROVADO.** Log `%TEMP%\soak_e13.txt` (6.137 linhas);
saída de `tools\analisa_ensaio.cmd`:

| Métrica | Resultado |
|---|---|
| Janela | 2h00m01s |
| Reinícios | **0** (`banners de boot = 0`) |
| Watchdog/panic | **0** |
| Fila ThingsBoard | `gaps=0`; `pending.bin` sempre drenado (4 B, 0 registros) |
| Erros de VFS/FS | 0 |
| Wi-Fi / NTP | `CONNECTED` / `ntp=1` em todos os diagnósticos (RSSI −20…−25 dBm) |
| Polls do Telegram | 317: 314 OK e **3 falhas transitórias** (`start_ssl_client: -1`, ~2 s), recuperadas no poll seguinte |
| Heap mínimo | 120.904 B; caiu 6,6 KB na 1ª meia hora e **estabilizou** (8 B de variação na última hora) → fragmentação do TLS, não vazamento |
| Pior intervalo de amostragem | 8.497 ms, durante a consulta do `/ota`; 330 avisos ≈ 1 por poll (bloqueio de TLS, já documentado) |

O ensaio exercitou o caminho completo, não só repouso:

- **queda real às 09:01**: `LEDs aguardando o aviso da queda` (carência) → sticker 1304 → texto 1305
  com a faixa → `FALTA concluida total=10112ms`;
- **manutenção dos 36 h** exercitada ao vivo pela primeira vez: `sticker: texto simplificado id=1240`;
- **duas transições do ATS às 09:45** (0,7 s entre elas): dois registros no ThingsBoard e **uma** faixa
  (1317) - a coalescência de 2 s funcionou;
- **comandos**: `/s` OK; `/ota` → "já atualizado"; `/ota force ok` sem pedido armado → recusado;
  2× `/ota force` armados e expirados **sem instalar**; `/help` OK (prova a janela de 30 s e a mensagem
  com as duas versões).

**Achado antes de encerrar**: o asset `MoniDG.bin` da release **v2.0.0 tem 1.076.448 B**, mas o
binário final (e o que roda) tem **1.078.304 B** (MD5 `25E42EF1507ED8B37FC1AB3CB663A1AD`). Como a tag é
a mesma, `/ota` responde "já atualizado" e um `/ota force` instalaria a build ANTIGA - o asset precisa
ser republicado com o `dist/MoniDG.bin` atual.

**Observação (por desenho)**: na queda das 09:01 o registro da FALTA entra **retro-datado** (instante da
queda) depois do sub-evento do ATS, então a ordem de inserção no `pending.bin` não é cronológica
(848,5 → 850,3 → 849,6 s). O ThingsBoard ordena por `ts`, portanto o gráfico fica correto; é o
comportamento da carência (F18/F33), registrado para não surpreender um `printHistory` futuro.

**Instrumentação**: a captura perdia ~1–5 % das linhas nos blocos de ~12 linhas de cada requisição
(`sendMessage inicio=8` × `chat_id=4`, `UPD REQUEST=317` × `RESULT=314`). Corrigido nos dois lados:
`tools/captura_serial.ps1` grava em lote (4 KiB/200 ms), lê por `ReadExisting()` com buffer de 16 KiB e
decodifica UTF-8; o firmware de bancada usa `Serial.setTxBufferSize(4096)` **atrás de
`BENCH_FEATURES`** (em campo não há custo de RAM).

## 26. Fecho invisivel na faixa de estado (14/12/2026)

Pedido de produto: a faixa com os quatro LEDs apagados ("⚪ ⚪ ⚪ ⚪") produzia uma bolha **menor** que as
demais mensagens do chat. O Telegram dimensiona a bolha pelo texto, e a faixa e' curta demais para a largura
minima que as outras mensagens tem.

| Item | Como ficou |
|---|---|
| Caractere | `LED_BAND_TAIL` (novo, `include/visual_line.h`) = `"\xE2\x81\xA3"` = **U+2063 INVISIBLE SEPARATOR**, anexado no **fim** da faixa por `visualLine()` |
| Por que U+2063 | e' invisivel e de coluna zero: nao aparece, nao quebra a linha e **nao e' espaco** (o Telegram apara espaco no fim; U+2063 e' preservado, e e' ele que sustenta a largura) |
| Onde vale | **toda** faixa, porque a composicao e' uma so': mensagem avulsa da transicao (`serviceVisualNotice()`), aviso FALTA/RETORNO (`TelegramNotifier::withVisualBand()`) e aviso de boot (`withBootBand()`) |
| Tamanho | pior caso 4 LEDs acesos (4 B cada) + 3 espacos + 3 B do fecho = **22 B**; `VISUAL_BAND_MAX` continua **24** (23 com o NUL), sem crescer buffer nenhum |
| Persistencia | `sizeof(PersistedState)` **inalterado (1644 B)** - a faixa nao e' persistida (so' a composta na hora do envio) |
| Harness | `testVisualBand()` confere o fecho nas duas faixas medidas, a ausencia de espaco no fim, o tamanho exato (19/20/22 B) e o pior caso dentro de `VISUAL_BAND_MAX` |

**Roteiro de bancada (o que observar)**

1. Estado com os quatro LEDs apagados: a bolha da faixa tem a **mesma largura** das outras mensagens do chat.
2. Copiar o texto da faixa (Ctrl+C no Telegram Desktop): ele termina nos quatro glifos, sem caractere visivel
   extra - o U+2063 existe, mas nao aparece.
3. A faixa dentro do aviso FALTA/RETORNO e a do aviso de boot tambem tem a largura normal (mesmo fecho).

---

## 27. Rotulo `Duração:` -> `Queda:` no aviso de RETORNO (14/12/2026)

Pedido de produto: a linha do aviso de retorno passa a se chamar `Queda:` - a palavra diz **o que** foi medido
(quanto tempo a energia ficou fora) em vez de repetir o nome do formato.

| Item | Como ficou |
|---|---|
| Linha publicada | `⏳ Queda: 3d 20h 36m 59s` (antes `⏳ Duração: ...`). Emoji, posicao (ultima linha antes da faixa) e formato do valor **inalterados** |
| Codigo | `TelegramNotifier::buildMessage()` (`src/telegram_notifier.cpp`): o literal do `snprintf` mudou; nenhum outro texto, buffer ou campo persistido mudou |
| Onde vale | so' no aviso de RETORNO. O `/s` continua com `Estado inalterado por ...` e o texto simplificado dos 36 h continua `💡Energia voltou em ..., após ...` (sem rotulo) |
| Persistencia | `sizeof(PersistedState)` **inalterado (1644 B)** |
| Harness | nenhuma verificacao dependia do literal; a suite continua com **1133 verificacoes e as mesmas 2 falhas pre-existentes** (`\nHora: 13:30` na linha 1744 e o overflow do `parseUpdates` na 2149) |
| Build | `SUCCESS`, 0 warnings |
| Referencias antigas | as secoes 1-26 e o `TRACEABILITY.md` citam `Duração:` como **historico** da 1.7.5; o exemplo do formato (secao 9) foi atualizado e aponta para esta secao |

**Roteiro de bancada (o que observar)**

1. Queda de ~40 s e soltar o jumper: a mensagem de retorno termina em `⏳ Queda: 0m 40s` (ou a duracao real)
   seguida da faixa dos LEDs.
2. Queda com instantes nao comparaveis (`TG: TEXT_RET duracao da queda=desconhecida`): a linha e' **omitida**,
   como antes - nada de valor inventado.

---

## 28. Loop de replay do `/ota` apos a atualizacao para a 2.1.2 (22/12/2026) - achado F38

Episodio real em campo (sem Serial disponivel, ele esta' no local definitivo): `/ota` instalou a 2.1.2 uma
unica vez (boot #787), mas o chat passou a receber a cada ~22 s o par `MoniDG ja' esta' atualizado` +
banner do `/s` - **mesmo boot**, uptime so' crescendo. Nao era loop de reboot nem de instalacao: era o mesmo
lote do `getUpdates` (`/s` + `/ota`) reentregue e reexecutado a cada poll, porque o cursor nunca avancava de
forma duravel. Dois defeitos combinados:

| # | Defeito | Evidencia no codigo (antes da correcao) |
|---|---|---|
| F38a | **Offset int32 com teto**: a leitura funcional de `update_id` era `int32_t` com guarda `id < INT32_MAX`; acima de 2.147.483.647 o avanco era **ignorado** e a contingencia `maxUpdateOffset()` tambem descartava o id. O diagnostico `fits_int32=0` ja' existia, mas so' logava | `src/telegram.cpp` (leitura `functionalId`), `include/tg_offset_skip.h` (`id > INT32_MAX - 1 -> continue`) |
| F38b | **Offset so' persistido nos caminhos que reiniciam**: `/s`, `/help` e `/ota` ja'-atualizado avancavam o cursor so' em RAM; qualquer reboot (o da instalacao da OTA, na troca TEST->PROD do boot #787) ressuscitava os comandos ja' executados. O first-poll `offset=-1` ainda **executava** o update mais recente, contra o comentario que dizia o contrario | `handleTelegramCommands()` gravava o offset so' em `/ota`-instala e `/reboot`; `processUpdates()` ligava flags tambem no lote do first-poll |

| Item | Como ficou (2.1.3) |
|---|---|
| Regras puras | `include/tg_offset_skip.h`: `updateOffsetAdvance()` (avanco monotono em `int64_t`, sem teto de 32 bits; `INT64_MAX` nunca avanca) e `updateIsNew()` (anti-replay: so' executa comando quem tinha `id >= offset` no inicio do lote). `maxUpdateOffset()` devolve `int64_t` pela mesma regra |
| Offset em RAM | `Telegram::updateOffset_`/`begin()`/`updateOffset()` em `int64_t`; leitura unica de 64 bits em `processUpdates()` (o `fits_int32` segue so' como diagnostico, com `new=`/`exec=` no log do item) |
| Persistencia | `PersistedState::tgUpdateOffset64` (apendice no fim); `StateMigration::adopt()` faz a ponte a partir do legado int32 e `effectiveUpdateOffset()` e' a fonte do `telegram.begin()`. O campo int32 antigo fica como legado (remover mudaria todos os offsets seguintes) |
| Gravacao duravel | `handleTelegramCommands()` persiste o offset **logo apos cada poll que o avancou** (so' quando mudou; poll vazio nao toca o flash), com log `TG: offset persistido A -> B`; falha de escrita faz rollback do campo e loga - o anti-replay em RAM cobre a sessao. Os commits transacionais de `/ota`-instala e `/reboot` (F24) continuam, agora em 64 bits |
| First-poll | O lote `offset=-1` so' **alinha** o cursor (`alignOnlyPoll_`): avanca o offset sem ligar flag nenhuma - um `/reboot` antigo nao executa mais apos troca de ambiente/dispositivo novo |
| Fence | `resetCrossEnvironmentStore()` zera os dois campos do offset |
| Persistencia (layout) | `sizeof(PersistedState)` **1644 -> 1656 B** (4 B de pad de alinhamento do `int64_t` + 8 B); 1644 entra em `kLegacySizes[]` e os prefixos antigos migram sem perda (harness cobre os 12 tamanhos, incl. a ponte e a imagem atual) |
| Harness | `testUpdateOffsetRules()` (novo: avanco normal/monotono/invalido/acima de INT32_MAX, fronteiras do anti-replay e a sequencia do episodio) + expectativas F26 invertidas (id 3.000.000.000 agora avanca para 3000000001) + migracao 1656/1644 - **1220 verificacoes, as mesmas 2 falhas pre-existentes** da secao 27 (nenhuma nova) |
| Build | `SUCCESS`, 0 warnings, Flash 1.075.241 B (68,4%), RAM 52.352 B (16,0%); versao **2.1.3** |

**Roteiro de bancada (o que observar)** - ver tambem a Fase 6 em `ETAPA13_ROTEIRO_BANCADA.md`:

1. `/s` duas vezes: duas respostas, **nenhuma repeticao** nos 3 polls seguintes (~66 s); Serial mostra `TG: offset persistido` apos cada comando.
2. **Power-cycle logo apos um `/s`**: no boot seguinte o `/s` **nao** e' reexecutado (este e' o teste que reproduz o F38b).
3. `/reboot`: reinicia **uma vez** e nao repete; `/ota` ja'-atualizado: idem, sem rajada.
4. Troca `TEST_MODE`: sem rajada de replay (o first-poll so' alinha); Serial `TG UPD ITEM comando ignorado (replay/alinhamento)` se algum lote antigo aparecer.
5. Em campo (bot de producao): na primeira subida da 2.1.3 o lote travado pode executar **mais uma vez** (ainda nao confirmado) - esperado; a partir dai o cursor avancou e persistiu, e o loop acaba. Upload por USB (`dist\MoniDG.bin`): `/ota` e `/reboot` estao atras do lote travado e nao destravam o aparelho.
6. **CORRECAO (bancada, ver secao 29)**: a hipotese do teto INT32 abaixo **nao** era a causa em campo - o Serial mostrou `fits_int32=1` e offset restaurado a frente do stream. A 2.1.3 parou o loop mas deixou o canal mudo; a correcao e' a F39 (2.1.4).











---

## 29. Canal mudo apos a 2.1.3 - offset restaurado a frente do stream (22/12/2026) - achado F39

Serial de bancada (placa trazida do campo):

``text
[20005] TG UPD REQUEST offset=406423264 first=0
[22068] TG UPD ITEM n=0 id64=254443135 fits_int32=1 ... new=0 exec=0
[22078] TG UPD ITEM comando ignorado (replay/alinhamento) class=STATUS id64=254443135
[22089] TG UPD RESULT received=1 ... offset_before=406423264 offset_after=406423264
``

**Correcao da hipotese da F38**: o lote loopava com its_int32=1 (254M < 2,147G) - o teto de 32 bits **nao** era a causa em campo, embora o endurecimento para 64 bits seja inofensivo. A causa foi o offset persistido pertencer a **outro bot/token** (406423264, stream independente - troca de ambiente 2.1.1 TEST->PROD com fence, e/ou token de producao corrigido em b0db097, sem o zero do offset subir junto): o cursor monotonico nunca descia ate' a fila do bot atual e, na 2.1.2, o mesmo lote (/s+/ota) era reexecutado a cada poll porque o offset nunca avancava *neste* stream; na 2.1.3 o anti-replay trocou o loop por descarte permanente (canal mudo).

| Item | Como ficou (2.1.4) |
|---|---|
| Regra pura | offsetRealignCandidate(restored, batchMaxId) em include/tg_offset_skip.h: devolve max+1 quando o lote inteiro termina **antes** do offset restaurado; 0 nos demais casos (replay normal do mesmo bot termina em max+1 == restaurado e nao dispara) |
| Realinhamento | Telegram::begin() arma a trava com o offset restaurado; o primeiro lote com ids apos o boot realinha o cursor (log TG UPD REALIGN) e volta a executar normalmente. A contingencia F26 realinha do mesmo jeito (TG UPD SKIP REALIGN, comandos do lote perdidos) |
| Persistencia descendente | handleTelegramCommands() grava tambem quando o cursor **desce** no realinhamento (!= em vez de >), senao o boot seguinte restauraria o offset errado de novo |
| Intocado | Anti-replay da F38, first-poll so'-alinhamento, layout persistido (1656 B) e o endurecimento de 64 bits |
| Harness | offsetRealignCandidate no caso medido (406423264 x 254443135 -> 254443136), replay normal (gap 0 nao dispara) e sequencia realinha->executa-uma-vez; suite completa no build abaixo |
| Build | SUCCESS, 0 warnings; versao **2.1.4** |

**Roteiro de bancada (o que observar)**

1. Subir com o state.bin atual (offset 406423264 herdado): primeiro poll mostra TG UPD REALIGN e o /s pendente responde **uma vez**; polls seguintes offset=254443136..., sem repeticao.
2. /s duas vezes apos o realinhamento: duas respostas, nenhuma repeticao.
3. Replay normal (sem troca de bot): comando ignorado (replay/alinhamento) continua segurando lote reentregue - nao confundir com a F39.


---

## 30. Resposta do /ota simples com as duas versoes (22/12/2026)

Pedido de produto: o /ota simples deve informar a versao instalada E a publicada, como o /ota force, quando a publicada e' igual ou inferior. Antes respondia so' a instalada ('MoniDG ja' esta' atualizado. Versao: X'), o que nao dizia se a publicada era igual ou mais antiga.

| Caso (tag valida) | Resposta (2.1.4) |
|---|---|
| Publicada igual a instalada | `MoniDG ja' esta' atualizado.` + `Versao instalada: X` + `Versao publicada no GitHub: Y` |
| Publicada inferior a instalada | `MoniDG ja' esta' atualizado. A versao publicada e' anterior a instalada.` + as duas versoes |
| Publicada invalida/rascunho/pre-lancamento | `A versao publicada (Y) nao e' instalavel ...` + `Versao instalada: X` (mesma frase do /ota force) |

A distincao usa as funcoes puras ja' existentes (ota_version::parse/compare, cobertas no harness); include/ota_version.h passou a ser incluido direto por src/main.cpp. Build SUCCESS, 0 warnings, Flash 1.076.721 B (68,5%).

**Roteiro de bancada:** com a placa na mesma versao da release publicada, /ota deve responder com as duas versoes iguais; force continua reinstalando (ver Fase 6).

---

## 31. A faixa do aviso mostrava o estado do ENVIO, nao o do evento (25/12/2026) - achado F40

Medido no chat de producao em 25/12/2026 12:28, evento `25/12/2026 12:28`, texto entregue as 12:29:

```text
FALTOU LUZ!
25/12/2026 12:28
[verde][azul][branco][branco]        <- rede=1 alim_rede=1: a faixa do ESTADO RESTAURADO
```

| # | Achado | Como ficou |
|---|---|---|
| F40 | **A faixa DENTRO do aviso era composta de `state_->power` no instante do envio** (`withVisualBand(base, state_->power)` em `stepTextFall`/`stepTextRet`, regra F35/secao 20). A rede voltou entre a confirmacao da queda (fim da carencia) e o envio do texto (sticker, retries, Wi-Fi), o RETORNO entrou como segundo evento da fila (F11) e `persisted.power` ja' estava restaurado quando a faixa foi montada: o "FALTOU LUZ!" saiu narrando a queda com os LEDs da rede de volta. A direcao e o instante vinham do evento (corretos desde o F11); so' a faixa vinha do presente. Pior: `adoptVisualBand()` gravava esse estado como "publicado" e limpava a fila visual, apagando o sinal da transicao seguinte | **A faixa do aviso e' o SNAPSHOT DO EVENTO, congelado na confirmacao** e persistido junto da fila FALTA/RETORNO (duas posicoes, direcao+instante+snapshot): FALTA = `persisted.power` no fim da carencia (ATS ja' assentado); RETORNO = estado da transicao; reconstruido/reconciliado = estado observado ao armar. `startSequence()` captura o snapshot e `eventBandState()` o alimenta aos `stepText*`; o log ganhou `TG: snapshot evento valido=... rede=...`. A faixa AVULSA continua com `persisted.power` (estado atual) e agora ESPERA tambem com aviso enfileirado (nao so' em voo/fase), para nao inverter a ordem nem limpar a fila antes do aviso; `adoptVisualBand()` so' dispensa a fila visual quando a faixa publicada ja' e' o estado atual |

| Item | Valor |
|---|---|
| Persistencia | `sizeof(PersistedState)` **1656 -> 1672 B** (no alvo e no host, medido): 4 pares `(bool validade, PowerState)` apendados no FIM; **1656 entra em `kLegacySizes[]`** - imagem pre-2.1.6 nasce com snapshots INVALIDOS e um evento pendente herdado cai para o estado atual (comportamento antigo, so' nessa transicao) |
| Harness | `testTgEventQueue()` com snapshots em push/pop/coalescencia/F31/reconciliacao + regressao do episodio (FALTA com `rede=0` preservada apos o RETORNO entrar na fila) e migracao 13 tamanhos + imagem atual 1672 - **1341 verificacoes, 2 falhas** (as pre-existentes da secao 27; compilado aqui com o MSVC do BuildTools 2026, porque o clang desta maquina falha no STL e o MinGW do PlatformIO nao compila programa de host) |
| Build | `SUCCESS`, 0 warnings, Flash 1.077.741 B (68,5%), RAM 52.384 B (16,0%); `dist\MoniDG.bin` 1.084.320 B (MD5 `694C7AD861A779FFC65FDB1E9EF58F31`) |
| Versao | 2.1.6 |

**A confirmar em placa:** (a) queda que volta DURANTE o envio do aviso: `FALTOU LUZ!` com `rede=0` na faixa, `A LUZ VOLTOU!` com `rede=1` em seguida, e nenhuma faixa avulsa entre os dois; (b) reboot entre o sticker e o texto: a faixa continua a do evento (Serial `snapshot evento valido=1`); (c) queda normal com ATS: a faixa da FALTA ja' traz offgrid/gerador (estado do fim da carencia), como antes.

---

## 32. Chat ADMIN separado do principal - um bot, dois destinos (25/12/2026) - achado F41

Pedido de produto: um chat so' para comandos (ADMIN) que nao perturbe o grupo principal, que passa a receber apenas os avisos de FALTA/RETORNO e a faixa de transicao. Decisoes: **um so' bot** nos dois chats (um so' `getUpdates`/offset - F38/F39 intactos); no grupo principal, **qualquer** comando reconhecido de qualquer membro recebe a recusa "Este grupo nao aceita comandos administrativos" nesse grupo, sem executar nada; **se o ADMIN nao estiver configurado ou falhar por destino, o principal volta a aceitar comandos e a receber boot/respostas** (decisao do responsavel). Configuracao inicial pedida: `TELEGRAM_ADMIN_CHAT_ID_TEST` = actual `TELEGRAM_CHAT_ID_TEST` (mesmo bot de teste) - modo legado, comportamento identico ao de antes; `TELEGRAM_ADMIN_CHAT_ID_PROD` fica placeholder ate' existir um chat ADMIN acessivel pelo **bot de producao** (preencher esse ID activa o split em producao).

| # | Achado | Como ficou |
|---|---|---|
| F41 | **Um unico destino embutido**: `ACTIVE_TELEGRAM_CHAT_ID` estava fixo em `sendMessageInternal`/`sendSticker`/`editMessageText`/`deleteMessage` e a autorizacao era `chatId == ACTIVE_TELEGRAM_CHAT_ID` - qualquer membro do grupo podia `/reboot` e `/ota`, e boot/respostas/faixa/avisos iam todos para o mesmo chat | Destino explicito `Telegram::TgDest {Main, Admin, AdminEffective}` resolvido num so' ponto (`resolveChatId`): avisos FALTA/RETORNO, faixa avulsa e manutencao 36 h = `Main`; boot e todas as respostas a comandos (incl. directas de `/ota`/`/reboot` via `sendAdminText()` e o slot de reenvio) = `AdminEffective`. Modo dividido so' com ADMIN valido e distinto (`tgAdminSplitConfigured`, parse estrito `tgChatIdFromText`); ADMIN igual/invalido/placeholder = **legado** (comportamento pre-F41). Latch `adminBroken_` (RAM, desarma no reboot) so' arma em erro fatal DE DESTINO (`tgErrorIsAdminDestinationFatal`: 403; 400 chat not found/id empty) num envio para o ADMIN - a partir dai o principal aceita comandos ate' reiniciar; falha transitoria/config (401/409/429/5xx) nunca arma o latch. Recepcao: `tgChatOriginOf` + `tgCommandRoute` puros; anti-replay/alinhamento (F38) antes de executar OU recusar; execucao continua com o parser estrito - a leitura tolerante a `@bot` (`classifyTgCommandForRefusal`, o Telegram entrega "/s@Bot" em grupo) serve SO' para reconhecer a recusa. Recusa: uma por lote, best-effort sem retry (`serviceMainRefusal`, latch RAM, so' com chat livre - nunca atrasa a FALTA) |

| Item | Valor |
|---|---|
| Persistencia | `tgLastBootInAdmin` (novo) ocupa o **byte de padding** apos `tgPending2Power`: `sizeof(PersistedState)` **continua 1672 B** (medido no host e no alvo), logo 1672 **nao** entra em `kLegacySizes`; uma imagem 2.1.6 tem o byte a zero e le-se "boot no principal" (verdade historica). Apagar o aviso de boot anterior usa sempre o chat dono registado (`bootNoticeDest()`); ao trocar de chat o antigo fica como historico no chat anterior (log explicito) e a retencao Model B recomeca no chat novo. `resetCrossEnvironmentStore()` limpa o campo |
| Acoplamentos | `adoptBootVisualBand()` so' toca o espelho/fila do principal quando o boot foi para o principal; `serviceVisualNotice()` nao espera `bootTextSent` no modo dividido (a faixa do grupo nao fica refem de um boot no ADMIN em retry) |
| Harness | `testTgAdminRouting()` (novo): parse estrito, split, origem, roteamento (split/legado/latch x Main/Admin/Other), erro fatal de destino, tolerancia a `@bot` e invalidos; migracao 13 tamanhos + preservacao de `tgLastBootInAdmin` na imagem actual - **1420 verificacoes, 2 falhas** (as pre-existentes da secao 27) |
| Build | `SUCCESS`, 0 warnings, Flash 1.079.913 B (68,7%), RAM 52.408 B (16,0%); `dist\MoniDG.bin` 1.086.496 B (MD5 `F7150F5D06CB18C33DACBF8DE32CA92D`) |
| Versao | 2.2.0 |

**A confirmar em placa:** (a) **fase 1 (ADMIN_TEST = principal, estado actual):** indistinguivel do comportamento anterior - comandos e boot no chat de teste, avisos no mesmo chat; (b) **fase 2 (ADMIN distinto, mesmo bot, /start feito):** `/s`, `/reboot` e `/ota force ok` no grupo principal so' geram a recusa (1 por lote) e nao executam nem consomem um `/ota force` armado no ADMIN; no ADMIN executam e respondem so' la'; boot so' no ADMIN (apagando o anterior do ADMIN); FALTA/RETORNO/faixa e a reducao 36 h so' no principal; (c) **fallback:** ADMIN nao iniciado/bloqueado -> Serial `ADMIN INACESSIVEL`, boot e comandos passam para o principal nesse boot; o boot seguinte volta a tentar o ADMIN.
