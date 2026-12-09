#pragma once

#include <stdint.h>

// Espacamento entre polls de comandos (getUpdates). Fica AQUI (e nao em config.h) pela mesma razao do
// include/tb_backoff.h: a politica pura abaixo e' coberta pelo harness host, que nao tem <Arduino.h>.
// config.h inclui este header, entao os nomes continuam disponiveis em todo o firmware.
constexpr uint32_t TELEGRAM_GETUPDATES_INTERVAL_MS = 20000UL;

// Teto do espacamento quando o poll esta falhando. Um poll que falha nao entrega comando nenhum: o unico
// efeito de encurtar o intervalo e' manter a aquisicao cega por ~14 s a cada tentativa.
constexpr uint32_t TG_POLL_MAX_MS = 60000UL;

// Um poll que demora segundos NAO falhou rapido: o nome nao resolveu (o lwIP espera o proprio timeout -
// 14,0 s medidos em 09/12/2026) ou a rota sumiu. Mesmo criterio do MQTT_SLOW_FAIL_MS.
constexpr uint32_t TG_POLL_SLOW_FAIL_MS = 5000UL;

// Politica de espacamento do poll do Telegram, PURA (sem WiFi/TLS, sem Arduino), no mesmo formato da do
// MQTT (include/tb_backoff.h):
//
// - sucesso                               -> TELEGRAM_GETUPDATES_INTERVAL_MS (20 s)
// - falha LENTA (>= TG_POLL_SLOW_FAIL_MS) -> teto (60 s). Com o Wi-Fi de pe e o DNS morto cada
//   getUpdates custou ~14,0 s; sem este salto o loop ficou cego em ~56 % de uma janela de 273 s, com
//   pior intervalo de 28.118 ms (achado F6, medido em 09/12/2026)
// - falha rapida (CONNECT_FAIL de ~2 s)   -> dobra 20 -> 40 -> 60 s, limitado ao teto
//
// O valor devolvido e' o intervalo ate o PROXIMO poll, contado do FIM da chamada (mesma semantica do
// gate em Telegram::update()).
inline uint32_t nextTelegramPollDelay(bool ok, uint32_t attemptDurationMs, uint32_t currentDelayMs) {
   if (ok) {
      return TELEGRAM_GETUPDATES_INTERVAL_MS;
   }

   if (attemptDurationMs >= TG_POLL_SLOW_FAIL_MS) {
      return TG_POLL_MAX_MS;
   }

   const uint32_t base = (currentDelayMs < TELEGRAM_GETUPDATES_INTERVAL_MS) ? TELEGRAM_GETUPDATES_INTERVAL_MS : currentDelayMs;
   const uint32_t doubled = base * 2;

   return (doubled > TG_POLL_MAX_MS) ? TG_POLL_MAX_MS : doubled;
}
