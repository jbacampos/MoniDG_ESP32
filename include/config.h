#pragma once

#include <Arduino.h>

// ESP32 DevKit V1 / ESP32-WROOM-32. These are explicit ESP32 GPIO numbers, not
// ESP8266 NodeMCU Dx aliases.
constexpr uint8_t PIN_REDE_DISP = 25;
constexpr uint8_t PIN_ALIM_REDE = 26;
constexpr uint8_t PIN_ALIM_OFFGRID = 32;
constexpr uint8_t PIN_ALIM_GERADOR = 33;

// All signals are normalized logically as ACTIVE-HIGH: `true` always means "this state is present",
// whatever its electrical level is. Set a channel to true only if its external interface presents the
// opposite electrical polarity.
//
// INTERFACE DE CAMPO (desde a troca do rele mecanico pelos modulos PC817C): o rele fechava o contato
// entregando 3,3 V ao GPIO quando o estado estava presente. Os modulos optoacopladores atuais entregam
// 3,3 V quando NAO ha tensao na entrada, ou seja, a interface e' eletricamente ACTIVE-LOW:
//   - 220 V presente na entrada  -> GPIO em LOW  -> estado logico `true`
//   - 220 V ausente na entrada   -> GPIO em HIGH -> estado logico `false`
// Por isso as quatro inversoes estao em `true`.
//
// A inversao e' aplicada num unico ponto - inputLogicalLevel() (include/input_group.h), chamada por
// InputMonitor::readLevels() - de modo que PowerState, o debounce, o snapshot composto, a carencia de
// 15 s e tudo o que Telegram/ThingsBoard publicam continuam trabalhando no nivel NORMALIZADO
// (active-high). O layout de state.bin/pending.bin nao muda e nao precisa de migracao: eles guardam o
// estado logico, nunca o nivel eletrico.
constexpr bool INPUT_REDE_DISPONIVEL_INVERTED = true;
constexpr bool INPUT_ALIMENTACAO_REDE_INVERTED = true;
constexpr bool INPUT_ALIMENTACAO_OFFGRID_INVERTED = true;
constexpr bool INPUT_ALIMENTACAO_GERADOR_INVERTED = true;

// -----------------------------------------------------------------------------
// LEDs indicadores fisicos (gabinete)
//
// Quatro LEDs que espelham o MESMO PowerState CONFIRMADO que alimenta a faixa do Telegram e o
// ThingsBoard - nunca a leitura crua do GPIO. Assim o LED nao pisca durante o debounce e nao mostra um
// estado que o firmware nao considerou real (a mesma regra do snapshot composto de InputGroup).
//
// GPIO16..19 no ESP32-WROOM-32 nao sao pinos de strapping, nao tem funcao de boot e nao sao usados por
// flash. Eles sao os antigos UART2 (U2RXD/U2TXD) por padrao, mas nada neste firmware usa a UART2.
// Atencao: em modulo WROVER (com PSRAM) GPIO16/17 pertencem a PSRAM - esta placa e' WROOM, sem PSRAM.
//
// Cada LED precisa do seu resistor serie dimensionado no hardware (um GPIO do ESP32 nao deve fornecer
// mais que ~12 mA); ver docs/HARDWARE_OTA_DECISIONS.md.
// -----------------------------------------------------------------------------
constexpr uint8_t PIN_LED_REDE_DISP = 16;
constexpr uint8_t PIN_LED_ALIM_REDE = 17;
constexpr uint8_t PIN_LED_ALIM_OFFGRID = 18;
constexpr uint8_t PIN_LED_ALIM_GERADOR = 19;

// Nivel eletrico que ACENDE cada LED:
//   true  = anodo no GPIO e catodo no GND  (acende em HIGH)
//   false = catodo no GPIO e anodo no 3V3  (acende em LOW)
constexpr bool LED_INDICATORS_ACTIVE_HIGH = true;

// Preserve the acquisition timing from the ESP8266 source.
constexpr uint32_t INPUT_SAMPLE_MS = 100;
constexpr uint32_t INPUT_DEBOUNCE_MS = 150;
constexpr uint32_t INPUT_STABILIZE_MS = 400;
constexpr uint32_t INPUT_STABILIZE_MAX_MS = INPUT_STABILIZE_MS + (4UL * INPUT_DEBOUNCE_MS);

// -----------------------------------------------------------------------------
// Aquisicao em task propria (variante A do plano de processamento paralelo)
//
// O ESP32 tem dois nucleos: o loop do Arduino e o TLS rodam no nucleo 1, e a aquisicao dos GPIOs passa a
// rodar numa task propria no nucleo 0. Assim um handshake de 2,8-7,9 s (ThingsBoard), um DNS morto de
// ~15 s (F1/F6) ou uma consulta do /ota (~8,5 s medidos) deixam de cegar a amostragem de 100 ms.
//
// A task e' a UNICA dona do InputMonitor: ela amostra, confirma o composto (quatro canais assentados) e
// entrega ao `loop()` a transicao + o instante REAL da confirmacao por uma fila do FreeRTOS. O loop
// continua dono unico de `persisted`, do LittleFS, do Telegram e do ThingsBoard - por isso NAO ha' mutex.
// Ver docs/PLANO_PROCESSAMENTO_PARALELO.md.
//
// Prioridade 2 > 1 (loop do Arduino), stack de 2,5 KiB e fila de 16 eventos (transicoes sao raras: dois
// eventos de ATS chegaram com 0,7 s de diferenca no ensaio de 2 h da Etapa 13).
// -----------------------------------------------------------------------------
constexpr uint8_t INPUT_TASK_CORE = 0;
constexpr uint8_t INPUT_TASK_PRIORITY = 2;
constexpr uint16_t INPUT_TASK_STACK = 2560; // bytes (no ESP-IDF `usStackDepth` e' em bytes)
constexpr uint8_t INPUT_QUEUE_DEPTH = 16;

// -----------------------------------------------------------------------------
// Rede (Etapa 8)
//
// Espacamento minimo entre tentativas de reconexao Wi-Fi. Tem de ser folgado o bastante para a
// aquisicao dos GPIOs (100 ms) e o debounce (150 ms) nunca serem prejudicados: a tentativa em si e
// nao bloqueante, mas uma rajada de reconexoes gera log e trafego de radio desnecessarios.
// -----------------------------------------------------------------------------

constexpr uint32_t WIFI_RETRY_MS = 10000;

// -----------------------------------------------------------------------------
// Identidade do firmware (banner de boot / diagnostico)
//
// A decisao definitiva de identidade e do /ota (nome do asset, repositorio) continua pendente em
// docs/MIGRATION_DECISIONS.md (item 6). Estes valores alimentam o banner de boot e reproduzem a
// identidade da origem, para que o log de bancada seja comparavel ao do ESP8266.
// -----------------------------------------------------------------------------

constexpr char FIRMWARE_VERSION[] = "2.1.5"; 
constexpr char DEVICE_ID[] = "DG-01";

// -----------------------------------------------------------------------------
// Instrumentacao de BANCADA (compilada fora da imagem de producao)
//
// As constantes de bancada (BENCH_EPOCH_SEED_S/BENCH_EPOCH_SEED_DELAY_MS e BENCH_OTA_URL) so' valem
// quando este flag e' true. Com false (valor do repositorio) as condicoes que os consultam sao
// dobradas em tempo de compilacao: a imagem de campo nao carrega o caminho que aceita `http://` no
// OTA, nem a substituicao de CA para o host de bancada, nem a semeacao do relogio.
// -----------------------------------------------------------------------------
constexpr bool BENCH_FEATURES = false;

// -----------------------------------------------------------------------------
// Modo de teste - a UNICA chave de roteamento teste/producao
//
// Mudar SOMENTE este valor seleciona, num unico lugar, quais credenciais e destinos TODA
// comunicacao de Telegram e ThingsBoard usa:
//   false -> producao (grupo de Telegram e dispositivo ThingsBoard de producao)
//   true  -> teste    (grupo de teste e dispositivo "Teste MQTT")
//
// Os modulos de comunicacao nunca escolhem ambiente por conta propria: eles consomem as constantes
// ACTIVE_* de include/credentials.h, derivadas desta flag. Nada precisa ser comentado/descomentado
// em outro lugar. O token do GitHub usado pelo /ota (GITHUB_OTA_TOKEN, em include/secrets.h) e
// INDEPENDENTE desta chave: ele nao e' credencial de Telegram nem de ThingsBoard.
// -----------------------------------------------------------------------------

constexpr bool TEST_MODE = false; // true = teste, false = producao

// -----------------------------------------------------------------------------
// Semeacao de bancada do relogio (Etapa 7)
//
// O caminho real de sincronizacao e o SNTP iniciado por configTzTime() em TimeSource::begin(), e
// ele so pode completar quando existir Wi-Fi (Etapa 8). Para a Etapa 7 poder ser aceita NA BANCADA
// sem rede, este valor semeia o relogio do sistema com um epoch conhecido, uma unica vez no boot.
// A partir dai time() devolve um instante valido e TimeSource::update() percorre o MESMO caminho de
// codigo de um sync real (synced_ -> epochAtSync_/millisAtSync_), o que permite observar em placa a
// conversao SessionMillis -> Epoch do historico e a ordem dos ts publicados.
//
// 0 = desligado (unico valor aceitavel em campo). Qualquer valor > 0 e EVIDENCIA DE BANCADA e o
// banner imprime uma linha "BENCH" para que o log nunca seja confundido com um sync NTP real.
constexpr uint32_t BENCH_EPOCH_SEED_S = 0;

// Atraso (ms) entre o boot e a semeacao. Com 0 o relogio e semeado no primeiro loop, antes de
// qualquer evento - o que prova apenas o caminho "sync -> resolve o estado desta sessao". Com um
// atraso maior (por exemplo 20000) o aparelho passa aquele intervalo SEM referencia, exatamente
// como ficara em campo antes do Wi-Fi subir: os eventos confirmados nesse intervalo entram em
// pending.bin como SessionMillis e, na sincronizacao, sao convertidos para Epoch preservando a
// ordem - que e o aceite da Etapa 7.
constexpr uint32_t BENCH_EPOCH_SEED_DELAY_MS = 0;

// -----------------------------------------------------------------------------
// Time source / NTP
//
// configTzTime() exists in the ESP32 core as well, so the ESP8266 call keeps its
// meaning (SNTP reference clock). TsKind semantics are unchanged: before the
// first sync a timestamp is SessionMillis, never a fabricated epoch.
// -----------------------------------------------------------------------------

constexpr char NTP_SERVER[] = "pool.ntp.org";
constexpr char TZ_BRASILIA[] = "<-03>3"; // America/Sao_Paulo (UTC-3, no DST)

// -----------------------------------------------------------------------------
// LittleFS files
//
// Same names and formats as the ESP8266 source. The ESP32 filesystem starts
// empty (a LittleFS image from the ESP8266 is never transplanted or read).
// -----------------------------------------------------------------------------

constexpr char STATE_FILE[] = "/state.bin";
constexpr char STATE_TMP[] = "/state.tmp";
constexpr char PENDING_FILE[] = "/pending.bin";
constexpr char PENDING_TMP[] = "/pending.tmp";

// Orcamento do log append-only do ThingsBoard (384 KiB, ~24,5 mil registros de 16 B).
//
// Nao e' 512 KiB como antes porque a REESCRITA de pending.bin (migracao do formato de 12 B, saneamento
// do subsecond e conversao SessionMillis -> Epoch) grava um temporario AO LADO do original antes de
// promove-lo: a particao de 896 KiB precisa comportar as DUAS copias. Com 512 KiB, um arquivo acima de
// ~430 KiB nao cabia junto do temporario. Exceder o orcamento continua recusando o append com contador
// de gap (nunca descarte silencioso).
constexpr uint32_t TB_LOG_BUDGET_BYTES = 384UL * 1024UL;

// 1-byte file holding the environment tag (see env_tag.h / credentials.h) of the records currently
// on flash. Rewritten at every boot; a mismatch with the active environment fences the stored
// ThingsBoard queue and the Telegram ids/offsets from the new destination, so data written under one
// environment can never reach the other. It is a separate file on purpose: neither state.bin nor
// pending.bin changes layout, so this is migration-compatible.
constexpr char ENV_TAG_FILE[] = "/env.tag";

// Persist tbLogHead to flash at most every N published events (at-least-once).
constexpr uint32_t TB_HEAD_SAVE_EVERY = 16;

// -----------------------------------------------------------------------------
// Rede / ThingsBoard (Etapa 9)
// -----------------------------------------------------------------------------

// Cap of the reconnect backoff while the broker is unreachable. The MQTT connect is a SYNCHRONOUS TLS
// handshake (~3 s measured on this board), so retrying it every 5 s would keep the loop blind most of
// the time. The interval doubles per failure up to this cap and resets on success.
// As tres constantes de politica (base, teto e o limite de "falha lenta") e a funcao pura que as aplica
// vivem em include/tb_backoff.h, para serem cobertas pelo harness host.
#include "tb_backoff.h"
constexpr uint32_t TB_HEARTBEAT_MS = 60000;    // supervision heartbeat, ~60 s
constexpr uint32_t ALIVE_INTERVAL_MS = 300000; // local alive, ~5 min

// Grace window for a redeDisponivel 1 -> 0 transition. A mains blink shorter than this is treated as
// transient: no FALTA is generated (no ThingsBoard event and no Telegram notification). The window
// delays the CONFIRMATION only: the FALTA timestamp remains the original instant of the fall.
constexpr uint32_t REDE_FAIL_GRACE_MS = 15000UL;

// -----------------------------------------------------------------------------
// ThingsBoard - topico e chaves do payload (identicos aos da origem)
// -----------------------------------------------------------------------------

constexpr char TB_TELEMETRY_TOPIC[] = "v1/devices/me/telemetry";
constexpr char TB_ATTRIBUTES_TOPIC[] = "v1/devices/me/attributes";

constexpr char KEY_REDE_DISP[] = "rede_disponivel";
constexpr char KEY_ALIM_REDE[] = "alimentacao_rede";
constexpr char KEY_ALIM_OFFGRID[] = "alimentacao_offgrid";
constexpr char KEY_ALIM_GERADOR[] = "alimentacao_gerador";
constexpr char KEY_TS[] = "ts";
constexpr char KEY_TS_UNKNOWN[] = "ts_unknown";
constexpr char KEY_LAST_ALIVE[] = "last_alive";
constexpr char KEY_UPTIME[] = "uptime_s";
constexpr char KEY_WIFI_RSSI[] = "wifi_rssi";

// Historical marker of a boot/reboot: the NUMERIC code of the reason (see RebootReason in types.h;
// the human Portuguese text is only for Telegram/Serial). Published only with the mandatory boot
// snapshot; ordinary transitions never carry it.
constexpr char KEY_REBOOT_REASON[] = "reboot_reason";

// -----------------------------------------------------------------------------
// Telegram (Etapa 10) - valores identicos aos da origem
//
// O bot e consultado diretamente pelo ESP32 (HTTPS com a CA em include/telegram_ca.h). Somente o(s)
// chat(s) de credentials.h executam comandos e recebem respostas; qualquer outro chat e ignorado.
// -----------------------------------------------------------------------------

constexpr uint32_t TELEGRAM_POLL_MS = 2000;

// Comandos administrativos (/reboot, /ota, /s) nao precisam de resposta rapida: getUpdates() e
// consultado no maximo uma vez a cada TELEGRAM_GETUPDATES_INTERVAL_MS, contado do FIM da chamada
// anterior. A constante, o teto e a politica de espacamento (falha rapida x falha lenta) vivem em
// include/tg_poll_backoff.h, para serem cobertas pelo harness host.
#include "tg_poll_backoff.h"

constexpr uint32_t TELEGRAM_CONNECT_TIMEOUT_MS = 1500;

// Teto do handshake TLS, em SEGUNDOS.
//
// WiFiClientSecure::setHandshakeTimeout() recebe SEGUNDOS e multiplica por 1000 internamente
// (`handshake_timeout = valor * 1000`, em WiFiClientSecure.cpp), enquanto setTimeout() tambem conta em
// segundos. Passar milissegundos aqui (10000, OTA_HTTP_TIMEOUT_MS) configurava 2 h 46 min / 4 h 10 min
// de espera em vez de ~10 s: um handshake pendurado (TCP conectado com perda silenciosa de pacotes)
// congelava o loop por minutos, sem o Task WDT intervir (o core usa vTaskDelay no laco do handshake).
// Medido nesta placa: 2,0 a 3,0 s por handshake. 10 s cobre a cauda com folga e continua limitando o
// caso patologico. Usado por Telemetry (MQTT) e Telegram; o OTA deriva o seu de OTA_HTTP_TIMEOUT_MS.
constexpr unsigned long TLS_HANDSHAKE_TIMEOUT_S = 10;

// Deadline para ler uma resposta HTTP inteira. Em campo, respostas do Telegram chegaram ate ~6 s
// depois do pedido. NAO voltar para 1500 ms.
//
// Achado F34 (09/12/2026 19:31): 6000 ms cortou respostas que estavam chegando - o `sendSticker` da FALTA
// foi confirmado com `body=5094ms` e o texto com `body=4802ms`, ou seja, a cauda legitima encosta no
// limite. Quando ele vence com a requisicao ja' escrita, o resultado fica AMBIGUO (o Telegram pode ter
// executado) e a retentativa duplica a mensagem. 8000 ms da' folga para a cauda sem alongar o bloqueio do
// loop quando o link esta' realmente morto (a escrita parcial continua abortando na hora).
constexpr uint32_t TELEGRAM_RESPONSE_TIMEOUT_MS = 8000UL;

// Teto do corpo de uma resposta HTTP (bytes). Sem teto, um corpo gigante ou malformado consumia heap
// fragmentado ate' o limite de memoria, numa placa que precisa de ~130 KiB livres para o handshake TLS.
// As respostas do Telegram ficam na casa de centenas de bytes; o getUpdates com backlog e' o maior caso e
// cabe com folga neste teto.
constexpr uint32_t TELEGRAM_RESPONSE_BODY_MAX = 16384UL;

// Espacamento minimo entre o FIM de uma requisicao e o INICIO da proxima quando a conexao TLS
// persistente vai ser REUSADA. Aplicado apenas no reuso: conexao nova nunca e atrasada. 0 desliga.
constexpr uint32_t TELEGRAM_REUSE_MIN_GAP_MS = 700;

// Espelho de estado (faixa dos LEDs): cada transicao confirmada publica uma MENSAGEM NOVA.
//
// Uma EDICAO de mensagem nao gera notificacao no Telegram, e o operador precisa ser avisado de cada
// mudanca de estado; por isso a faixa deixou de ser editada no lugar (era o modelo dos achados F34/F35) e
// voltou a ser uma mensagem por transicao. As faixas anteriores ficam no chat como historico.
//
// A janela abaixo e' a coalescencia permitida: transicoes que chegam dentro dela produzem UMA mensagem com
// o estado final, em vez de duas mensagens quase iguais (ex.: o offgrid desliga e, 2 s depois, o gerador
// entra - uma faixa com o gerador ligado e' melhor do que duas). 0 desliga a espera.
constexpr uint32_t VISUAL_BAND_COALESCE_MS = 2000UL;

// false = a faixa notifica o grupo (padrao: a notificacao e' a razao de a faixa ser uma mensagem propria).
// true  = publica com disable_notification, para quem quiser o espelho silencioso.
constexpr bool VISUAL_BAND_SILENT = false;

// Politica de retentativa (3 s -> 6 s -> 12 s -> 24 s -> 48 s -> 60 s, teto) e salto ao teto em
// "falha lenta": as constantes e a funcao pura vivem em include/tg_poll_backoff.h (harness host).

// Intervalo entre tentativas da EXCLUSAO ADIADA do sticker de RETORNO anterior (achado F34). Ela roda
// fora do caminho critico do aviso e nao usa o gate dos envios: uma falha dela nao pode atrasar o poll
// de comandos (/s, /reboot, /ota).
constexpr uint32_t RET_DELETE_RETRY_MS = 30000UL;

// O `parameters.retry_after` (429) do Telegram e respeitado, mas limitado para um valor absurdo nao
// estacionar o notificador por horas.
constexpr uint32_t TELEGRAM_RETRY_AFTER_MAX_S = 900UL;

// Tentativas consecutivas da MESMA etapa antes de abandonar a sequencia.
constexpr uint16_t TELEGRAM_MAX_STEP_ATTEMPTS = 20;

// Janela de CONFIRMACAO do /ota force (dois passos, no molde do /reset do MoniRes_ESP32).
//
// "/ota force" consulta a versao publicada, ARMA o pedido (RAM; um reboot desarma) e responde com as duas
// versoes pedindo a confirmacao; "/ota force ok" executa, desde que dentro desta janela. Assim uma
// reinstalacao/downgrade nunca acontece com um unico comando digitado por engano.
constexpr uint32_t TELEGRAM_OTA_FORCE_CONFIRM_MS = 30000UL; // 30 s

// Rede de seguranca do poll de comandos: uma fase parada por muito tempo deixa de bloquear
// getUpdates().
constexpr uint32_t TELEGRAM_PHASE_STUCK_MS = 120000UL;

// -----------------------------------------------------------------------------
// Registro de reinicios em NVS (Etapa 11, padrao do MoniRes)
//
// O checkpoint (uptime, heap livre/minimo e RSSI) e' regravado de tempos em tempos na NVS (~20 B por
// commit). No boot seguinte ele alimenta a linha "Rodou ..." do aviso de boot. NVS e nao LittleFS
// porque o LittleFS apagaria um bloco de 4 KiB por gravacao; este intervalo custa 288 commits/dia.
// -----------------------------------------------------------------------------

constexpr uint32_t BOOT_RECORD_CHECKPOINT_MS = 300000UL; // 5 min

// -----------------------------------------------------------------------------
// OTA (Etapa 12) - protocolo github_ota do MoniRes sobre o core ESP32
// -----------------------------------------------------------------------------

// Nome EXATO do asset publicado na release que carrega o binario. Definido pelo responsavel no
// secrets.h (`OTA_FIRMWARE_URL` aponta para este nome); aqui fica a copia usada pela checagem.
constexpr char OTA_ASSET_NAME[] = "MoniDG.bin";
constexpr char OTA_USER_AGENT[] = "MoniDG-ESP32-OTA/1.0";

constexpr uint32_t OTA_HTTP_TIMEOUT_MS = 15000UL;  // uma requisicao (consulta ou download)
constexpr uint32_t OTA_IDLE_TIMEOUT_MS = 20000UL;  // download sem bytes novos

// Saltos de redirecionamento aceitos no download do asset (achado F37). O endpoint da API responde 302
// para o CDN em um salto; o segundo cobre uma troca de host intermediaria. Cada salto e' uma requisicao
// nova SEM o token do GitHub (o destino e' publico).
constexpr uint8_t OTA_MAX_REDIRECTS = 2;

// Espera LIMITADA pela rede no boot que executa um /ota pendente (valor da origem). Sem isso a
// tentativa roda antes de a interface subir e falha na hora com http=-1 - foi exatamente o que a
// bancada mostrou.
constexpr uint32_t OTA_BOOT_WIFI_WAIT_MS = 30000UL;

constexpr size_t OTA_VERSION_BODY_MAX = 16384;     // teto do JSON da release (~3,3 kB no real)
constexpr uint32_t OTA_MIN_IMAGE_BYTES = 262144UL; // 256 KiB: imagem menor que isso e' suspeita

// MODO DE BANCADA (deve ficar VAZIO em campo): quando preenchido, o /ota nao consulta o GitHub e usa
// esta URL como imagem. Existe para provar a troca real de imagem sem publicar uma release, e e' o
// UNICO caminho que aceita http:// (sem TLS). O banner nao muda; o log imprime "OTA: modo bancada".
constexpr char BENCH_OTA_URL[] = "";