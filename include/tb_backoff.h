#pragma once

#include <stdint.h>

// Espacamento entre tentativas de conexao MQTT. Fica AQUI (e nao em config.h) para que a politica
// abaixo possa ser testada pelo harness host, que nao tem <Arduino.h>. config.h inclui este header,
// entao os nomes continuam disponiveis em todo o firmware.
constexpr uint32_t MQTT_RECONNECT_MS = 5000;
constexpr uint32_t MQTT_RECONNECT_MAX_MS = 60000;

// Uma falha de conexao que demora segundos NAO falhou rapido: o nome nao resolveu (o lwIP espera o
// proprio timeout - ~13 s medidos em 09/12/2026, com o loop cego por 15,4 s) ou a rota sumiu.
constexpr uint32_t MQTT_SLOW_FAIL_MS = 5000UL;

// Politica de espacamento entre tentativas de conexao MQTT, PURA (sem WiFi/MQTT), para poder ser
// coberta pelo harness host.
//
// - sucesso                                    -> MQTT_RECONNECT_MS (5 s)
// - falha LENTA (>= MQTT_SLOW_FAIL_MS)         -> teto (60 s): dobrar 5 -> 10 -> 20 s colocaria a
//   proxima janela cega poucos segundos depois, e cada tentativa ja cegou o loop por ~13-15 s
// - falha rapida (broker recusou, sem listener)-> dobra o espacamento, limitado ao teto
inline uint32_t nextMqttReconnectDelay(bool connected, uint32_t attemptDurationMs, uint32_t currentDelayMs) {
   if (connected) {
      return MQTT_RECONNECT_MS;
   }

   if (attemptDurationMs >= MQTT_SLOW_FAIL_MS) {
      return MQTT_RECONNECT_MAX_MS;
   }

   const uint32_t doubled = (currentDelayMs == 0) ? MQTT_RECONNECT_MS : currentDelayMs * 2;

   return (doubled > MQTT_RECONNECT_MAX_MS) ? MQTT_RECONNECT_MAX_MS : doubled;
}

