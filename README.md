# MoniDG_ESP32

Projeto independente para a conversao do `Monitora_DG` (ESP8266) para ESP32.
O projeto original permanece como referencia e nao deve ser editado por esta migracao.

## Estado

- Etapa 1: estrutura independente, configuracao PlatformIO inicial e rastreabilidade.
- Etapa 2: placa (ESP32 DevKit V1/WROOM-32) e pinagem aprovadas; tabela OTA aplicada ao build
  apenas na Etapa 6, ainda sem ensaio de OTA/rollback em placa.
- Etapa 4: headers de logica pura e harness host copiados; **440 verificacoes, 0 falhas**
  (inclui as seis migracoes de `state.bin`). A selecao aleatoria do Telegram continua pendente
  de extracao/teste (`docs/TRACEABILITY.md`).
- Etapa 5: aquisicao GPIO ESP32 (GPIO25/26/32/33) com debounce e snapshot composto. Testes de
  bancada ainda pendentes.
- Etapa 6: persistencia `state.bin` (temporario + rename) e `pending.bin` (append-only, cabecalho
  `RDG2`, reparo de cauda parcial, migracao de formato legado) sobre o LittleFS do ESP32, com a
  tabela de particoes aprovada. **Build passou; FS de 896 KiB gravado e montado na placa real em
  2026-12-08** (`pio run -t upload` + `pio run -t uploadfs`; `state.bin` sobreviveu ao reset - ver
  `docs/TRACEABILITY.md`). Pendente de bancada: queda de energia, falta de espaco, montagem falha.
- Etapa 7: relogio e regras de timestamp. `TsKind` (`Epoch`/`SessionMillis`/`LostSession`) preservado:
  carimbos de uma sessao anterior sao rebaixados no boot (`include/session_lifecycle.h`) e a primeira
  referencia de relogio resolve a fila (a partir de `tbLogHead`) e os carimbos desta sessao, uma unica
  vez. `millis()` nunca vira epoch e um epoch nunca e inventado. **Validado em placa em 2026-12-08**
  (rebaixamento, sincronizacao e ordem, inclusive a conversao dos registros pre-sync exata ao
  milissegundo - ver `docs/TRACEABILITY.md`); NTP real depende do Wi-Fi da Etapa 8.
- Etapa 8: Wi-Fi nao bloqueante (`WiFiManager` + `credentials.h`), com `TEST_MODE` como unica chave de
  ambiente. **Validado em placa em 2026-12-08**: conexao real, NTP real, rede indisponivel e reconexao,
  com transicoes persistidas mesmo com a rede fora (ver `docs/TRACEABILITY.md`). Wi-Fi levou o firmware a
  51,6% do slot de 1,5 MiB.
- Etapa 9: ThingsBoard (MQTT sobre TLS, **CA propria do broker, sem `setInsecure()`**) e a fila de
  telemetria: boot snapshot com `reboot_reason`, transicoes, replay offline **em ordem**, heartbeat,
  fence de ambiente (`/env.tag`) e at-least-once do `tbLogHead`. **Validado em placa em 2026-12-08**:
  13 registros publicados em ordem com o broker ativo e nenhuma perda de fila com o broker fora.
  Firmware em 61,6% do slot de 1,5 MiB.
- Etapa 10: Telegram (HTTPS com a CA da GoDaddy, **sem `setInsecure()`**) e comandos `/reboot`, `/s` e
  `/ota` (este responde que o canal entra na Etapa 12). Autorizacao por chat e gate de fase travada
  preservados. **Validado em placa em 2026-12-08**: dois `/s` reais no chat de teste, com o offset
  avancando e sem repeticao (`offset_before == offset_after`, `received=0`).
- Etapa 11a: **aviso de boot no Telegram** — uma mensagem por boot, com o modelo de retenção da origem
  (a anterior é apagada) e informações básicas inspiradas no MoniRes: aparelho, firmware, motivo, rede
  (IP/RSSI), heap, hora e os 4 estados. **Validado em placa em 2026-12-08** (`id=811` e depois `id=812`,
  com a anterior apagada). Retentativa com backoff 3→60 s e abandono em erro fatal.
- Etapa 11: **completa**. Notificações FALTA/RETORNO com fases persistidas (DEL_OLD → SEND_FALL →
  TEXT_FALL / SEND_RET → TEXT_RET), stickers Oliver/Huno, textos nunca apagados, fila visual (linha de
  LEDs silenciosa com retenção "Model B"), manutenção de stickers em 36 h / 48 h e registro de boot em NVS
  ("Rodou …"). As listas e o Fisher–Yates foram extraídos para `include/tg_random.h` e agora têm teste host
  (**nenhuma repetição dentro do ciclo**), fechando a pendência da Etapa 4. **Validado em placa em
  2026-12-08**: RETORNO reconstruído no boot + FALTA com a janela de 15 s preservando o instante original,
  com `fallSticker=822` e `retSticker=825` no estado final.
- Etapa 12: **OTA real** pelo protocolo `github_ota` sobre `Update`/`HTTPClient` do core ESP32, com a CA do
  GitHub (`include/github_ota_ca.h`) e a política de versão pura (`include/ota_version.h`). `/ota` consulta
  a última release e **não grava flash nem reinicia** quando não há versão nova; havendo, persiste o pedido
  e a instalação roda no boot seguinte com o heap limpo. Falha **nunca** troca o slot de boot. **Validado
  em placa em 2026-12-08**: atualização real **1.6.1 → 1.7.0** (`app0` → `app1`, `boot_reason=9`), mais dois
  caminhos de falha preservando a imagem. Segunda prova em 08/12/2026: **1.7.0 → 1.7.1** direto da release
  publicada no GitHub (asset `MoniDG.bin`, 1.064.112 B, 45 s de download).
- Estado: **todas as 12 etapas funcionais do plano estão implementadas**. Falta a Etapa 13
  (integração/regressão e ensaio prolongado) e a 14 (encerramento/documentação final).
  `src/main.cpp` continua sendo um alvo de bancada, mas ja com a cadeia completa de dados.
- Nenhuma credencial real deve ser copiada para este projeto ou versionada - ver "Credenciais".

## Credenciais (obrigatorio antes de compilar)

O repositorio **nao compila** sem `include/secrets.h`, que e ignorado pelo Git:

```powershell
Copy-Item include\secrets.h.example include\secrets.h   # depois preencha os valores reais
```

- Os valores usam placeholders `COLOQUE_...` no modelo. Enquanto algum valor do ambiente ativo for um
  placeholder, o firmware **nao tenta conectar** e o Serial avisa (`credencial=PENDENTE` no banner).
- A escolha teste/producao e uma unica chave em `include/config.h`: `TEST_MODE` (true = teste).
  `include/credentials.h` deriva todos os `ACTIVE_*` a partir dela; nenhum modulo escolhe ambiente.
- `GITHUB_OTA_TOKEN` é o **token do GitHub** (Personal Access Token da conta que publica as releases) para
  o `/ota`; **não** é token do Telegram, apesar do nome antigo `TELEGRAM_REPO_TOKEN` herdado do
  `Monitora_DG`. É independente de `TEST_MODE` e **opcional** em repositório público: vazio/placeholder
  deixa a consulta anônima (60 req/h) e o `/ota` continua funcionando.
- Nunca versione `include/secrets.h` (ja esta no `.gitignore`).

## Build e gravacao

```text
pio run -d "D:\João\OneDrive\Documentos\Arduino\MoniDG_ESP32"
```

Na primeira gravacao de uma placa nova (ou depois de trocar a tabela de particoes) o sistema de
arquivos precisa ser enviado uma vez:

```text
pio run -t upload
pio run -t uploadfs
```

O firmware **nunca** formata o LittleFS automaticamente: se a montagem falhar, a persistencia fica
desativada, o Serial avisa e o monitoramento dos GPIOs continua. `.pio/` e local a cada computador e
fica fora do Git (neste ambiente o diretorio de build e `D:\PlatformIO\workspace\build`).

### `uploadfs` e o LittleFS (verificado na bancada)

Gravar so o firmware (`pio run -t upload`) **nao cria** o LittleFS: a particao `spiffs`
(`0x310000`) fica sem filesystem valido, `LittleFS.begin(false)` falha e o aparelho roda sem
persistencia (o Serial imprime `ERRO: falha ao montar LittleFS`). O firmware nunca formata sozinho,
entao o sistema de arquivos tem de ser enviado uma vez:

```text
pio run -t upload --upload-port COM8
pio run -t uploadfs --upload-port COM8
```

- Se aparecer `Could not open COM8 ... PermissionError(13, 'Acesso negado')`, ha um monitor serial
  aberto segurando a porta (monitor do VS Code/PlatformIO); feche-o e repita.
- Boot correto depois do `uploadfs` (ESP32-D0WDQ6, 2026-12-08):
  `boot: FS total=917504 used=16384 livre=901120 | pending.bin=4 B (0 reg) | head=0 | gaps=0`
  (o arquivo tem 4 B = header `RDG2`; `used` fica em 16384 por ser alocado em blocos de 4 KiB).
- Linhas `[E][vfs_api.cpp]` no boot: restam apenas duas, `remove(): /state.tmp does not exists` e
  `remove(): /pending.tmp does not exists` - a limpeza de arquivo orfao quando nao ha nenhum, ou seja,
  o caso normal. Nao ha como silencia-las pelo firmware: o `log_e` do core Arduino 2.0.17 usa
  `log_printf` e nao passa por `esp_log_level_set`. As mensagens sobre `pending.bin` que apareciam no
  primeiro ensaio foram eliminadas (o arquivo passa a ser criado no boot).
- `PLATFORMIO_WORKSPACE_DIR=D:\PlatformIO\workspace` manda o build para
  `D:\PlatformIO\workspace\build\<env>`, e `MoniRes_ESP32` usa o mesmo `[env:esp32dev]`. O PlatformIO
  limpa o diretorio quando o `project.checksum` muda, mas nao alterne `-t upload` entre os dois
  projetos sem conferir qual `firmware.bin`/`littlefs.bin` sera gravado.

## Banner de boot

Toda inicializacao imprime a identidade da imagem em execucao antes de qualquer outra coisa, para que
um log de bancada possa ser ligado ao binario exato que o produziu (o MD5 muda com qualquer byte):

```text
==================================================================
 MoniDG_ESP32 - Etapa 9 - ThingsBoard (MQTT/TLS) e fila
 fw=1.6.1 dev=DG-01 plataforma=ESP32 build=Dec  8 2026 14:11:17
==================================================================
CHIP  : ESP32-D0WDQ6 rev 1 | 2 nucleos @ 240 MHz
FLASH : 8192 KiB | sketch 976224 B
SLOT  : app0 @0x010000 (1536 KiB, subtipo 0x10) | livre no slot 1119112 B
MD5   : 8a08a31576c3a8c7069982197537a2df
CORE  : Arduino 2.0.17 | ESP-IDF v4.4.7-dirty
MAC   : 24:62:AB:F0:71:B4
BOOT  : POWERON (1)
HEAP  : livre 295492 B | min 285800 B | total 323588 B
GPIO  : redeDisp=25 alimRede=26 offgrid=32 gerador=33 | active-high | inv=1111
LEDS  : redeDisp=16 alimRede=17 offgrid=18 gerador=19 | active-high | espelho do estado confirmado
TEMPO : amostra 100 ms | debounce 150 ms | estabilizacao 400..1000 ms
REDE  : STA | ambiente=TESTE | ssid="DispIoT" | credencial=ok
==================================================================
STATE: state.bin carregado.
REDE: conectando a "DispIoT" (ambiente TESTE)
[  1965] evento ts=SessionMillis value=1965 reboot=1
STATE: head=0 gaps=0 | boot_reason=1 (Energizacao)
[  2214] boot: RELOGIO sem referencia - timestamps em millis desta sessao (TsKind=SessionMillis)
[  2410] RELOGIO: sincronizado via NTP - 08/12/2026 14:09 (epoch=1796749794.000)
[  5000] TB: connect inicio
[ 10902] TB: mqtt conectado (client=DG-01-B471F0, heap=203360)
[ 10903] TB: connect fim ok=1 duracao=5903ms
[ 10925] TB: publishPending fim head=0 ok=1 duracao=4ms
[ 10954] TB: publishPending fim head=1 ok=1 duracao=3ms
[ 10983] TB: publishPending fim head=2 ok=1 duracao=3ms
[ 11013] TB: publishPending fim head=3 ok=1 duracao=4ms
[ 62288] LOOP: maior intervalo entre amostras = 7920ms (nominal 100ms)
```

- O bloco acima e' um log real de bancada da Etapa 9. Depois da variante A o diagnostico de amostragem
  saiu em DUAS linhas (`AQUISICAO: ...` e `LOOP: maior intervalo do loop = ...`), entao a linha
  `LOOP: maior intervalo entre amostras` daquele log nao aparece mais.
- `RELOGIO sem referencia` = nenhuma referencia de relogio ainda: todo carimbo novo sai como
  `SessionMillis`. Depois do primeiro sync a linha passa a `RELOGIO sincronizado - dd/mm/aaaa hh:mm`.
- `build=` e `MD5` mudam a cada compilacao (o banner embute `__DATE__`/`__TIME__`), portanto o exemplo
  acima identifica **um** binario: e assim que um log de bancada fica ligado a imagem exata que o
  produziu. O MD5 do build gravado no fim da Etapa 7 foi `64981dedb8560d7db5e51dc67db01562`.
- `hist[i]` mostra o `kind` e o `ts` que sera publicado (`Epoch` -> `value*1000+subsecond`; qualquer
  outro -> `sem-epoch`, nunca um epoch inventado), mais a checagem de ordem (`fora-de-ordem=N`). A
  varredura e' limitada a 16 registros (`HISTORY_DIAG_MAX`) e o log avisa quando foi limitada; o resumo
  (`total`/`head`/`gaps`) e' sempre completo. `HISTORY_DIAG_FULL_SCAN` reativa a varredura do arquivo
  inteiro para uma investigacao pontual.
- `tempo`/`hist` nao participam de decisao de estado: sao diagnostico, sem rede e sem escrita extra.
- `GPIO ... inv=1111`: os quatro canais são eletricamente **ACTIVE-LOW** (módulos PC817C entregam 3,3 V quando **não** há tensão na entrada) e normalizados para active-high na leitura (`inputLogicalLevel()`, em `include/input_group.h`). `inv=0000` seria a interface antiga, de relé mecânico - ver `docs/HARDWARE_OTA_DECISIONS.md`.

- `FIRMWARE_VERSION` e `DEVICE_ID` ficam em `include/config.h`. A identidade do `/ota` esta' decidida:
  asset `MoniDG.bin` no repositorio `jbacampos/MoniDG_ESP32`.
- O MAC sai na ordem do esptool/`WiFi.macAddress()`: o efuse guarda o valor little-endian, entao os
  bytes sao emitidos do menos significativo para o mais significativo.
- `FLASH` e o tamanho DETECTADO pelo chip (a unidade de bancada tem 8 MiB, embora a tabela aprovada
  ocupe 4 MiB - ver `docs/HARDWARE_OTA_DECISIONS.md`).
- `BOOT` traduz `esp_reset_reason()`; a classificacao completa (`ResetCause`/`BOOT_REASON_*`) chega
  com as etapas 9/12.

### Bancada do relogio sem Wi-Fi (Etapa 7)

Enquanto nao existe Wi-Fi (Etapa 8), o SNTP iniciado por `TimeSource::begin()` nao completa e todo
carimbo novo sai como `SessionMillis` - que e o comportamento correto. Para exercitar o caminho
pos-sincronizacao na bancada, `include/config.h` tem dois valores que **devem ficar em 0** em campo:

```cpp
constexpr uint32_t BENCH_EPOCH_SEED_S = 1765200000;   // epoch conhecido (2025-12-08 10:20 BRT)
constexpr uint32_t BENCH_EPOCH_SEED_DELAY_MS = 20000; // espera 20 s antes de semear
```

O seed nao altera o `TimeSource`: ele apenas torna `time()` valido, entao `update()` percorre o mesmo
caminho de um sync real (e o banner imprime uma linha `BENCH`). Roteiro para fechar o ultimo item do
aceite - a conversao dos registros **desta** sessao:

1. grave com os dois valores acima (`pio run -t upload --upload-port COMx`); o atraso pode ser maior
   (120 s dao folga para a acao manual) - a janela conta a partir do boot;
2. antes do seed, provoque uma mudanca real em GPIO25/26/32/33 (jumper do GPIO25 ao GND e depois
   solte; com a interface PC817C, GND no pino corresponde a estado logico `true` e 3V3 a `false` - ver
   `docs/HARDWARE_OTA_DECISIONS.md`): cada transicao entra em `pending.bin` como
   `kind=SessionMillis ts=sem-epoch(millis=...)`;
3. no instante do seed a serial mostra `RELOGIO: sincronizado via semeacao de bancada` e
   `HISTORICO: timestamps de sessao convertidos para Epoch`;
4. o dump seguinte mostra os mesmos registros como `kind=Epoch ts=<epoch em ms>` com `ordem=ok`; a
   conversao tem de bater ao milissegundo com `epoch - (millisNoSync - millisDoEvento) / 1000`;
5. volte os dois valores para **0**, grave de novo e confirme que o banner nao tem linha `BENCH`.

## Aquisicao paralela (variante A)

- O ESP32 tem dois nucleos: o `loop()` do Arduino e o TLS rodam no **nucleo 1**; a aquisicao dos quatro
  GPIOs roda numa task propria no **nucleo 0** (`INPUT_TASK_CORE` em `include/config.h`), com
  `vTaskDelayUntil` de 100 ms, prioridade 2 e stack de 2,5 KiB.
- A task e' a **unica dona** do `InputMonitor`: ela aplica o mesmo gate de sempre (`changed() &&
  settled()`, composto com os quatro canais assentados) e entrega ao `loop()`, por uma fila do FreeRTOS
  (`INPUT_QUEUE_DEPTH` = 16), a transicao + o **instante real da confirmacao** (`Timestamp` capturado na
  hora, com `TsKind`/`subsecond`, nunca um epoch inventado). O `loop()` drena a fila no inicio de cada
  passo, antes de qualquer chamada de rede, e chama `handleTransition()` na ordem dos eventos.
- O `loop()` continua dono unico de `persisted`, do LittleFS, do Telegram e do ThingsBoard: **nao existe
  mutex** e o layout de `state.bin`/`pending.bin` nao mudou. `/s` e a faixa do chat leem o estado
  confirmado (`persisted.power`), a mesma fonte do espelho dos LEDs.
- Um handshake de 2,8-7,9 s, um DNS morto (~15 s) ou uma consulta do `/ota` (~8,5 s) **nao param mais a
  amostragem**: a janela cega de 2.300-15.400 ms medida na Etapa 13 cai para ~100-120 ms.
- Diagnostico a cada `STORAGE_DIAG_MS`:
  `AQUISICAO: maior intervalo entre amostras = 102ms (nominal 100ms, atrasos=0, filaPerdida=0, modo=task nucleo 0)`,
  `AQUISICAO: stack livre (minimo) = ... B de 2560 B` e `LOOP: maior intervalo do loop = 7920ms (bloqueio de
  rede)`. A primeira linha e' a evidencia de aceite da aquisicao; a segunda mostra a folga da task; a
  terceira mede o bloqueio de rede (o numero que antes saia no diagnostico de amostragem).
- Contingencia: se a fila ou a task nao puderem ser criadas, o `loop()` volta a amostrar no bloco de
  100 ms (`modo=loop (contingencia)`) - o firmware nunca fica sem aquisicao.
- Plano completo, alternativas (inclusive a variante estrutural com a rede no segundo nucleo) e criterio
  de aceite: `docs/PLANO_PROCESSAMENTO_PARALELO.md`.

## LEDs indicadores (gabinete)

Quatro LEDs no painel espelham o estado de energia. Eles usam o **mesmo `PowerState` confirmado** que
alimenta a faixa do Telegram e o ThingsBoard (`persisted.power`, atualizado só quando as quatro entradas
terminam o debounce), nunca a leitura instantânea do GPIO — assim não piscam durante o debounce nem
mostram um estado que o firmware não considerou real.

| LED | GPIO | Acende quando |
|---|---:|---|
| `PIN_LED_REDE_DISP` | 16 | `redeDisponivel` (rede presente) |
| `PIN_LED_ALIM_REDE` | 17 | `alimentacaoRede` (carga alimentada pela rede) |
| `PIN_LED_ALIM_OFFGRID` | 18 | `alimentacaoOffgrid` |
| `PIN_LED_ALIM_GERADOR` | 19 | `alimentacaoGerador` |

- A ordem dos canais é a mesma da faixa do chat e do `PowerState` (`include/led_indicators.h`). Trocar a
  posição de um bit acenderia o LED errado sem quebrar o chat, por isso `testLedIndicators()` no harness
  host fixa os quatro bits.
- `LED_INDICATORS_ACTIVE_HIGH` (`include/config.h`) diz como o LED está montado: `true` = ânodo no GPIO
  (acende em HIGH); `false` = cátodo no GPIO com ânodo em 3V3 (acende em LOW).
- Cada LED precisa do seu **resistor série** dimensionado: um GPIO do ESP32 não deve fornecer mais que
  ~12 mA. GPIO16..19 não são pinos de strapping nesta placa (WROOM, sem PSRAM).
- O LED acompanha o estado **medido**: ele apaga no instante da queda, enquanto o aviso de FALTA do
  Telegram só sai depois da carência de 15 s — o mesmo critério do `/s` e do histórico do ThingsBoard.
- `indicators.update()` só escreve nos pinos quando a máscara muda (uma comparação por amostra) e cada
  mudança imprime `LEDS: rede=.. alim_rede=.. offgrid=.. gerador=..` no Serial; no boot a primeira
  escrita é o espelho do estado já reconciliado.
- Limitação conhecida (inalterada pela variante A): o espelho dos LEDs é escrito pelo `loop()`, então uma
  chamada HTTPS bloqueante (handshake de 2–10 s) ainda pode atrasar a atualização dos LEDs do painel. O que
  **não** para mais é a amostragem: desde a variante A ela roda numa task no núcleo 0 e a transição chega
  ao loop com o instante real (`AQUISICAO: maior intervalo entre amostras`).

## ThingsBoard (Etapa 9)

- Topicos: `v1/devices/me/telemetry` (historico) e `v1/devices/me/attributes` (heartbeat `last_alive`,
  `uptime_s`, `wifi_rssi`).
- Payload: `{"ts": <epoch em ms>, "values": {...}}` para `Epoch`; `{"ts_unknown": true, ...}` para
  `LostSession` — **nunca** um epoch inventado. O snapshot de boot acrescenta `reboot_reason` (numerico).
- TLS com a CA do proprio broker (`include/tb_ca_cert.h`), **sem `setInsecure()`**.
- `tbLogHead` e persistido a cada `TB_HEAD_SAVE_EVERY` (16) publicacoes: at-least-once. A fila so e
  truncada quando drena e e recriada com o header imediatamente.
- Broker fora: `mqtt falhou`, backoff de 5 s ate 60 s e a fila cresce em `pending.bin` — nada e
  descartado, e a aquisicao dos GPIOs continua.
- O connect TLS e **sincrono** (2,8 a 7,9 s medidos nesta placa). O diagnostico
  `LOOP: maior intervalo do loop` imprime esse bloqueio em todo log; a aquisicao **nao depende dele** desde
  a variante A (`AQUISICAO: maior intervalo entre amostras`, medido na task do nucleo 0).

## Telegram (Etapa 10)

- Bot consultado direto em `api.telegram.org` por HTTPS, com a **CA da GoDaddy Root G2**
  (`include/telegram_ca.h`) e validacao de hostname — **sem `setInsecure()`**.
- Somente os chats de `credentials.h` executam comandos e recebem respostas; qualquer outro chat e
  ignorado. A autorizacao fica em um unico ponto (`Telegram::processUpdates`).
- `getUpdates` e consultado no maximo a cada `TELEGRAM_GETUPDATES_INTERVAL_MS` (20 s) e o `update_id`
  processado e restaurado do `state.bin`, para um comando nao repetir depois de um reboot.
- Comandos (lista unica em `include/tg_commands.h`, publicada pelo **`/help`**):
  - **`/help` | `/h`** — lista os comandos (mensagem silenciosa, no molde do MoniRes_ESP32);
  - **`/s`** — status silencioso: identificação, motivo do boot, execução anterior, uptime, rede, heap,
    hora e os quatro estados;
  - **`/reboot`** — persiste o offset, responde e reinicia;
  - **`/ota`** — instala a release publicada **se** ela for posterior à instalada;
  - **`/ota force`** — **arma** a reinstalação da release publicada (mesmo igual ou anterior, para
    reinstalar uma gravação suspeita ou voltar de versão) e responde pedindo confirmação;
  - **`/ota force ok`** — **confirma** o `/ota force` armado, dentro de 30 s
    (`TELEGRAM_OTA_FORCE_CONFIRM_MS`). Sem a confirmação nada é instalado: um downgrade nunca acontece
    com um único comando. Um reboot desarma. Qualquer outro argumento invalida o comando.
- Uma sequencia de notificacao em andamento nao bloqueia o poll: se uma fase nao avanca por
  `TELEGRAM_PHASE_STUCK_MS`, os comandos sao liberados.
- Custo: cada `getUpdates` fecha a conexao TLS (como na origem), ~2,3 s por poll.

### Avisos de FALTA/RETORNO e linha de estado (Etapa 11)

- O aviso sai como **sticker + mensagem** e a **linha de estado dos LEDs vem sempre depois**: a linha
  silenciosa espera a carencia de 15 s e a sequencia terminar, senao o espelho aparecia no chat antes do
  "FALTOU LUZ!" (corrigido na **1.7.6**, `visualHoldPending()` em `include/tg_maint.h`).
- A faixa de LEDs **dentro** do aviso mostra o **snapshot do evento** (2.1.6, achado F40): o estado
  congelado na confirmação — fim da carência para a FALTA, instante da volta para o RETORNO. Se a rede
  voltar enquanto o aviso está saindo, o "FALTOU LUZ!" mantém `rede=0` na faixa e o retorno vem no aviso
  seguinte (antes, a faixa vinha do instante do envio e um aviso atrasado saía com a faixa da rede já
  restaurada — medido em 25/12/2026 12:28).
- O **RETORNO** publica quanto tempo a energia ficou fora (`⏳ Queda: 3d 20h 36m 59s`) e o texto
  simplificado que substitui o sticker apagado preserva a informacao
  (`💡Energia voltou em 09/12/2026 10:08, após 3d 20h 36m 59s`). Duracao impossivel de medir e' omitida,
  nunca inventada.
- Espacamento das falhas: **falha lenta** (salto para 60 s) e' o tempo gasto no **DNS/handshake**, nao a
  duracao total da chamada - uma resposta lenta do servidor mantem a curva curta de 3 s (corrigido na
  **1.7.6**, `telegramSlowConnect()` em `include/tg_poll_backoff.h`).

### Aviso de boot (Etapa 11a)

Uma mensagem por boot, enviada assim que o Telegram responde (~2 s depois de ligar), **com conteúdo
diferente por ambiente** (1.7.7) e **terminando na faixa dos LEDs** (achado F36):

**Produção** (`TEST_MODE = false`) — o mínimo, três linhas:

```text
MoniDG reiniciado
Motivo: Energização
Firmware: 2.0.0
🟢 🔵 ⚪ ⚪
```

**Teste** (`TEST_MODE = true`) — o banner de bancada:

```text
MoniDG reiniciado (dev DG-01, boot #43)
Firmware: 2.0.0
Motivo: Energização
Rede: 192.168.68.61 (-64 dBm)
Heap: 229k livre, min 222k
🟢 🔵 ⚪ ⚪
```

- O que saiu do aviso de produção **não se perdeu**: está no **`/s`**, sob demanda (motivo, uptime,
  rede, heap, estado atual), em vez de em toda reinicialização.
- A última linha é a faixa de estado (os quatro LEDs), composta no instante do envio: o aviso é a
  primeira faixa da sessão. Cada transição seguinte publica **outra** mensagem com a faixa e notifica o
  grupo (uma edição não notifica); as faixas antigas ficam no chat como histórico.
- A faixa termina num **caractere invisível** (U+2063 INVISIBLE SEPARATOR): ele não aparece no chat e não
  altera a leitura da linha, mas mantém a bolha com a largura normal de uma mensagem mesmo quando os quatro
  LEDs estão apagados (`LED_BAND_TAIL` em `include/visual_line.h`).
- Exatamente **um** aviso fica no chat: o anterior é apagado depois que o novo é confirmado.
- `Hora` mostra `sem NTP` porque o envio acontece antes da primeira sincronização.
- Falha de envio entra em backoff (3 → 60 s); erro fatal (401/403/400/409) abandona o aviso neste boot.
- A nota `OTA: tentativa falhou - imagem atual mantida` aparece nos **dois** modos: é um evento
  operacional (o `/ota` foi pedido e a imagem não entrou).

## OTA (Etapa 12)

- Fluxo: `/ota` → consulta `api.github.com` (`OTA_VERSION_URL`) com a CA do bundle do GitHub → se a tag for
  **posterior** (semver puro) e o asset existir, responde, persiste o pedido e reinicia → no boot seguinte o
  download vai para a partição **inativa** e `Update.end()` troca o slot. Sem versão nova, **nada** é gravado
  e o aparelho **não** reinicia.
- **`/ota force`** (1.7.7, em dois passos desde a 1.8.0): dispensa a comparação de versão e instala a
  release publicada **mesmo igual ou anterior** à instalada (reinstalar uma gravação suspeita ou voltar
  a uma versão). O primeiro comando consulta a release e responde com as **duas versões** (instalada e
  publicada), pedindo confirmação; `/ota force ok` (até 30 s) executa. A tag continua tendo de ser válida e
  trazer o asset — rascunho, pré-lançamento e tag malformada seguem recusados (e o pedido nem é armado);
  nesse caso a resposta é explícita (`A versão publicada (...) não é instalável`). A decisão é da
  função pura `ota_version::shouldInstall(tag, instalada, force)`, coberta pelo harness.
- **Download do asset em duas etapas** (1.8.0): o `/ota` guarda a URL da **API**
  (`.../releases/assets/<id>`) e o boot seguinte faz o download com o redirecionamento tratado pelo
  projeto — a requisição autenticada vai **somente** para `api.github.com` e o destino do redirect (CDN)
  é aberto **sem** o `Authorization`. O `HTTPClient` do core não limpa os cabeçalhos ao seguir um
  redirect; antes o PAT viajava para o CDN.
- **Leitura determinística**: a consulta à release usa HTTP/1.0 (`Connection: close`, sem `chunked`) e
  termina no `Content-Length`; o corpo é classificado por `OtaBody` (vazio / grande demais / incompleto /
  JSON inválido / sem memória). Um corpo cortado deixa de ser aceito e a consulta não espera 15 s por um
  keep-alive. No download, cada leitura é limitada ao que falta do `Content-Length`.
- A URL do asset precisa caber em `OTA_ASSET_URL_MAX` (128 B) e o nome `MoniDG.bin` deve aparecer **uma
  única vez** na release (`selectAssetUrl`); caso contrário nada é baixado e o `/ota` responde o motivo.
- Asset esperado na release: **`MoniDG.bin`** (`OTA_ASSET_NAME`), com a tag no formato `X.Y.Z` ou `vX.Y.Z`.
- Falha em qualquer ponto (rede, GitHub, download interrompido, imagem maior que a partição, `Update`
  recusando) **não** troca o slot: a imagem atual continua valendo e o pedido não é repetido
  automaticamente.
- `OTA_BOOT_WIFI_WAIT_MS` (30 s): o boot com pedido pendente espera a rede antes de tentar — sem isso a
  tentativa acontece em ~1,9 s e falha na hora (`http=-1`).
- **Modo de bancada** (`BENCH_OTA_URL`, vazio em campo): dispensa release publicada e dispara sozinho uma
  vez por boot; é o único caminho que aceita `http://`. Serve para ensaiar a troca de imagem; em campo
  fica vazio e só tem efeito com `BENCH_FEATURES = true` (`include/config.h`, `false` no repositório) —
  com o flag desligado o compilador elimina esse caminho da imagem.

### Como publicar uma atualização

1. Suba `FIRMWARE_VERSION` em `include/config.h` (ex.: `"1.8.1"`) e rode `pio run`.
2. Copie o binário para `dist\MoniDG.bin` (a pasta `dist/` não vai para o git: `*.bin` está no `.gitignore`).
   O binário fica em `%PLATFORMIO_WORKSPACE%\build\esp32dev\firmware.bin` — no ambiente atual,
   `D:\PlatformIO\workspace\build\esp32dev\firmware.bin`.
3. Grave essa imagem **por USB** ao menos uma vez e confirme o banner (versão, `SLOT`, `MD5`) antes de
   publicar: o OTA instala exatamente o que estiver no asset.
4. No GitHub: **Releases → Draft a new release**, tag no formato `X.Y.Z` (aceita `v` na frente), anexe o
   arquivo com o nome **exato `MoniDG.bin`** (`OTA_ASSET_NAME`) e publique. Rascunho ou *pré-lançamento*
   são ignorados pelo firmware.
5. No aparelho: `/ota` → consulta `api.github.com`, compara semver, baixa o asset e instala no boot
   seguinte. A tag e o `FIRMWARE_VERSION` devem coincidir; se a versão instalada for igual ou maior, a
   resposta é `MoniDG já está atualizado` e **nada** é gravado — use `/ota force` para reinstalar a
   versão publicada mesmo nesse caso.

> Atenção: o bug do cabeçalho `Accept` (corrigido na `1.7.2`) existia nas imagens até a `1.7.1`. Um
> aparelho rodando uma dessas imagens consegue *consultar* versão, mas **não consegue baixar** o asset —
> ele precisa de **uma gravação por USB** para cruzar para uma versão corrigida.

## Particoes

`partitions.csv` (4 MiB, aprovada em `docs/HARDWARE_OTA_DECISIONS.md`): NVS 20 KiB, otadata 8 KiB,
`app0`/`app1` de 1,5 MiB, `spiffs` (LittleFS) de 896 KiB e `coredump` de 64 KiB (a antiga reserva final;
nenhum offset anterior mudou, entao o `state.bin`/`pending.bin` sobrevive a atualizacao da tabela). O
nome/subtipo `spiffs` e obrigatorio no core Arduino 2.0.17 - e o label que `LittleFS.begin()` monta por
padrao. Com a particao `coredump`, um panic grava o core dump em `0x3F0000` (leitura/limpeza no cabecalho
do `partitions.csv`).

## Contrato funcional a preservar

Quatro entradas digitais formam um snapshot composto, confirmado apenas quando todas as entradas
terminaram o debounce. Mudancas confirmadas sao persistidas antes de qualquer operacao de rede.
ThingsBoard conserva a telemetria e a fila historica; Telegram atende somente os eventos de
`redeDisponivel`, comandos e mensagens visuais documentadas na linha de base.

A persistencia permanece sem CRC e sem slots A/B nesta versao: `state.bin` via temporario + rename,
`pending.bin` append-only. `TsKind` distingue `Epoch`, `SessionMillis` e `LostSession`; `millis()`
nunca e tratado como Unix epoch. GPIOs continuam monitorados mesmo com rede ou armazenamento
indisponivel.

## Testes

O harness host esta em `test/host/test_logic.cpp`; os fontes puros correspondentes estao em `include/`.

```powershell
.\tools\test_host.cmd
```

O script compila o harness em um `.exe` **em `%TEMP%`** (nada de binario no repositorio) e executa as
verificacoes, devolvendo o codigo de saida do harness (0 = tudo passou). Ele procura um compilador de
**host** de verdade (teste de compilacao real), na ordem: `-Cxx`, `g++`/`clang++` no `PATH` e o MinGW do
PlatformIO; sem nenhum deles a mensagem explica o que instalar. O include do ArduinoJson e' localizado
no `libdeps` do PlatformIO (`PLATFORMIO_WORKSPACE_DIR`, `.pio` do projeto ou `~/.platformio`); sem ele o
harness ainda compila, mas as suites de `getUpdates`/OTA que dependem de ArduinoJson ficam de fora (o
script avisa).

Um `clang++` sem Windows SDK/MSVC (ou sem MinGW) **nao** compila o harness (`stdio.h` inexistente), e os
toolchains de ESP32/ESP8266 instalados pelo PlatformIO nao geram executaveis do Windows. Por isso o
script testa o candidato antes de usar.

O total de verificacoes muda a cada suite nova: o harness imprime o numero no fim. O ultimo ensaio
registrado antes desta rodada foi **1022 verificacoes, 0 falhas**
(`docs/ETAPA13_CHECKLIST.md`, secao 20); esta rodada acrescenta `/ota force ok`, os textos invalidos e a
janela de confirmacao do `/ota force`. Consulte `docs/TRACEABILITY.md` para hashes, escopo e pendencias.
