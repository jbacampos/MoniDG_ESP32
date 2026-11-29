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