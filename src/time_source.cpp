#include "time_source.h"

#include <sys/time.h>
#include <time.h>

#include "config.h"

void TimeSource::begin() {
   // configTzTime()/time()/localtime_r() are part of the ESP32 core as well (SNTP in
   // esp32-hal-time.c), so the reference clock keeps the ESP8266 meaning: until the first
   // valid sync, now() returns SessionMillis and millis() is never used as an epoch.
   configTzTime(TZ_BRASILIA, NTP_SERVER);
}

bool TimeSource::update() {
   if (synced_) {
      return false;
   }

   const time_t t = time(nullptr);

   // Before NTP, time() returns 0 (or an obviously invalid small value).
   if (t < 1600000000) {
      return false;
   }

   synced_ = true;
   epochAtSync_ = static_cast<uint32_t>(t);
   millisAtSync_ = millis();
   return true;
}

Timestamp TimeSource::now() const {
   Timestamp ts;

   if (!synced_) {
      ts.kind = TsKind::SessionMillis;
      ts.value = millis();
      return ts;
   }

   // Le o RELOGIO DO SISTEMA, que o SNTP do ESP-IDF mantem e corrige periodicamente. Duas razoes:
   //   1. a conta `epochAtSync_ + (millis() - millisAtSync_)` RETROCEDE ~49,7 dias quando millis()
   //      estoura (uint32), corrompendo o epoch publicado, a carencia de queda e as janelas de 36/48 h;
   //   2. ela ignora as ressincronizacoes do SNTP, entao a deriva do cristal (20-100 ppm) se acumula
   //      enquanto o aparelho fica ligado.
   // A fracao de milissegundo continua vindo do relogio (tv_usec), que e' o que mantem eventos do ATS
   // dentro do mesmo segundo com instantes distintos.
   timeval tv{};

   if (gettimeofday(&tv, nullptr) == 0) {
      ts.kind = TsKind::Epoch;
      ts.value = static_cast<uint32_t>(tv.tv_sec);
      ts.subsecond = static_cast<uint16_t>(tv.tv_usec / 1000);
      return ts;
   }

   // Fallback (gettimeofday recusou): a referencia do primeiro sync continua valendo.
   setEpochTimestampFromInstant(ts, epochAtSync_, millisAtSync_, millis());
   return ts;
}

bool TimeSource::resolve(Timestamp &ts) const {
   if (!synced_) {
      return false;
   }

   return resolveSessionTimestamp(ts, epochAtSync_, millisAtSync_);
}

void TimeSource::formatBrasilia(uint32_t epoch, char *buffer, size_t length) {
   const time_t raw = static_cast<time_t>(epoch);
   struct tm local {
   };

   if (localtime_r(&raw, &local) == nullptr) {
      snprintf(buffer, length, "desconhecido");
      return;
   }

   strftime(buffer, length, "%d/%m/%Y %H:%M", &local);
}