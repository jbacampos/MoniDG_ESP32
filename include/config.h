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
// Identidade do firmware (banner de boot / diagnostico)
//
// A decisao definitiva de identidade e do /ota (nome do asset, repositorio) continua pendente em
// docs/MIGRATION_DECISIONS.md (item 6). Estes valores alimentam o banner de boot e reproduzem a
// identidade da origem, para que o log de bancada seja comparavel ao do ESP8266.
// -----------------------------------------------------------------------------

constexpr char FIRMWARE_VERSION[] = "1.6.1";
constexpr char DEVICE_ID[] = "DG-01";
constexpr char FIRMWARE_STAGE[] = "Etapa 6 - persistencia (state.bin + pending.bin)";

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