#pragma once

#include <Arduino.h>

// ESP32 DevKit V1 / ESP32-WROOM-32. These are explicit ESP32 GPIO numbers, not
// ESP8266 NodeMCU Dx aliases.
constexpr uint8_t PIN_REDE_DISP = 25;
constexpr uint8_t PIN_ALIM_REDE = 26;
constexpr uint8_t PIN_ALIM_OFFGRID = 32;
constexpr uint8_t PIN_ALIM_GERADOR = 33;

// All signals are normalized logically as ACTIVE-HIGH. Set a channel to true
// only if its external interface presents the opposite electrical polarity.
constexpr bool INPUT_REDE_DISPONIVEL_INVERTED = false;
constexpr bool INPUT_ALIMENTACAO_REDE_INVERTED = false;
constexpr bool INPUT_ALIMENTACAO_OFFGRID_INVERTED = false;
constexpr bool INPUT_ALIMENTACAO_GERADOR_INVERTED = false;

// Preserve the acquisition timing from the ESP8266 source.
constexpr uint32_t INPUT_SAMPLE_MS = 100;
constexpr uint32_t INPUT_DEBOUNCE_MS = 150;
constexpr uint32_t INPUT_STABILIZE_MS = 400;
constexpr uint32_t INPUT_STABILIZE_MAX_MS = INPUT_STABILIZE_MS + (4UL * INPUT_DEBOUNCE_MS);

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

constexpr char FIRMWARE_VERSION[] = "1.6.1";
constexpr char DEVICE_ID[] = "DG-01";
constexpr char FIRMWARE_STAGE[] = "Etapa 8 - Wi-Fi nao bloqueante";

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
// em outro lugar. O token do GitHub usado pelo /ota (TELEGRAM_REPO_TOKEN) e INDEPENDENTE desta
// chave. Herdado do Monitora_DG sem mudanca de significado.
// -----------------------------------------------------------------------------

constexpr bool TEST_MODE = true; // true = teste, false = producao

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

// Approximate budget for the ThingsBoard append-only log (~512 KB). Exceeding it
// refuses the append (gap counter) instead of dropping history silently.
constexpr uint32_t TB_LOG_BUDGET_BYTES = 512UL * 1024UL;