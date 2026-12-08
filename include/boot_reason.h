#pragma once

// Etapa 9 - motivo do boot, PURAMENTE testavel no host.
//
// Decisao herdada (docs/MIGRATION_DECISIONS.md, item 4): substituir o classificador por STRING do
// Monitora_DG (`ESP.getResetReason()`, que nao existe no ESP32) por um classificador por CODIGO, no
// padrao do MoniRes. Os valores abaixo sao exatamente os de `esp_reset_reason_t`, para que o firmware
// passe `esp_reset_reason()` direto e o host teste sem nenhum header do ESP-IDF (o firmware tem
// static_assert conferindo a igualdade).
//
// O numero publicado em `reboot_reason` continua sendo o de `RebootReason` (types.h): o contrato de
// telemetria do ESP8266 nao muda.

#include <stdint.h>

#include "types.h"

// Valores de esp_reset_reason_t (ESP-IDF 4.4), replicados de proposito.
enum ResetCause : uint8_t {
   RESET_CAUSE_UNKNOWN = 0,
   RESET_CAUSE_POWERON = 1,
   RESET_CAUSE_EXT = 2,
   RESET_CAUSE_SW = 3,
   RESET_CAUSE_PANIC = 4,
   RESET_CAUSE_INT_WDT = 5,
   RESET_CAUSE_TASK_WDT = 6,
   RESET_CAUSE_WDT = 7,
   RESET_CAUSE_DEEPSLEEP = 8,
   RESET_CAUSE_BROWNOUT = 9,
   RESET_CAUSE_SDIO = 10,
};

// Mapeia o motivo do reset para o codigo ESTAVEL publicado no ThingsBoard:
//
//   POWERON            -> POWER_ON
//   EXT (botao EN)     -> EXTERNAL_SYSTEM
//   SW (/reboot)       -> SOFTWARE_RESTART
//   PANIC (excecao)    -> EXCEPTION
//   INT_WDT/TASK_WDT   -> SOFTWARE_WATCHDOG
//   WDT                -> HARDWARE_WATCHDOG
//   DEEPSLEEP          -> DEEP_SLEEP
//   BROWNOUT/SDIO/UNKNOWN -> UNKNOWN (ver nota)
//
// O marcador de OTA persistido SEMPRE vence: no ESP32 uma atualizacao concluida reinicia como
// SW/POWERON, exatamente como um /reboot, entao o marcador e a unica forma de distinguir os dois.
//
// NOTA (decisao pendente, registrada em docs/MIGRATION_DECISIONS.md): o conjunto publicado em
// types.h nao tem codigo proprio para brownout nem para watchdog de tarefa/interrupcao. Criar codigos
// novos exigiria editar types.h, que hoje e byte a byte identico ao Monitora_DG. A granularidade fica
// pendente e o codigo publicado continua o mesmo contrato.
inline uint8_t classifyResetCause(uint8_t cause, bool otaMarker) {
   if (otaMarker) {
      return REBOOT_REASON_OTA;
   }

   switch (cause) {
   case RESET_CAUSE_POWERON:
      return REBOOT_REASON_POWER_ON;
   case RESET_CAUSE_EXT:
      return REBOOT_REASON_EXTERNAL_SYSTEM;
   case RESET_CAUSE_SW:
      return REBOOT_REASON_SOFTWARE_RESTART;
   case RESET_CAUSE_PANIC:
      return REBOOT_REASON_EXCEPTION;
   case RESET_CAUSE_INT_WDT:
   case RESET_CAUSE_TASK_WDT:
      return REBOOT_REASON_SOFTWARE_WATCHDOG;
   case RESET_CAUSE_WDT:
      return REBOOT_REASON_HARDWARE_WATCHDOG;
   case RESET_CAUSE_DEEPSLEEP:
      return REBOOT_REASON_DEEP_SLEEP;
   case RESET_CAUSE_BROWNOUT:
   case RESET_CAUSE_SDIO:
   case RESET_CAUSE_UNKNOWN:
   default:
      return REBOOT_REASON_UNKNOWN;
   }
}
