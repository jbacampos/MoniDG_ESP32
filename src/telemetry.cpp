#include "telemetry.h"

#include <Arduino.h>
#include <PubSubClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>

#include "config.h"
#include "credentials.h"
#include "tb_backoff.h"
#include "tb_ca_cert.h"

namespace {
WiFiClientSecure tlsClient;
PubSubClient mqtt(tlsClient);
char payloadBuffer[256];
} // namespace

bool Telemetry::begin() {
   // TLS with the broker's OWN root CA (include/tb_ca_cert.h). NEVER setInsecure(): certificate,
   // hostname and SNI are always validated. This is the deliberate hardening of the ESP8266
   // original, which used setInsecure() for ThingsBoard (docs/MIGRATION_DECISIONS.md, item 1).
   tlsClient.setCACert(DATALOG_MQTT_CA);

   // Platform difference: the ESP32 core's setTimeout() takes SECONDS, while the ESP8266 one took
   // milliseconds. The reference waited 1500 ms for the TCP/TLS connect, so 2 s here.
   tlsClient.setTimeout(2);

   // Bound for the TLS handshake, in SECONDS: the core multiplies the argument by 1000
   // (WiFiClientSecure.cpp). The previous 10000 therefore meant 10.000 s (~2 h 46 min), not 10 s, so a
   // hanging handshake could block the loop for hours instead of the intended bound. Measured on this
   // board: 3.0 s and 7.8 s for the two first connects, which TLS_HANDSHAKE_TIMEOUT_S covers.
   tlsClient.setHandshakeTimeout(TLS_HANDSHAKE_TIMEOUT_S);

   mqtt.setServer(TB_HOST, TB_PORT);
   mqtt.setBufferSize(384);

   connected_ = false;
   lastMqttAttempt_ = 0;
   lastHeartbeat_ = 0;

   return true;
}

bool Telemetry::connectMqtt() {
   if (WiFi.status() != WL_CONNECTED) {
      return false;
   }

   // A blank or placeholder token (secrets.h still a template) must never open a session: an empty
   // access token can only fail, and refusing explicitly makes the missing credential obvious
   // instead of looking like a transient network problem.
   if (ACTIVE_TB_ACCESS_TOKEN[0] == '\0' || hasPlaceholderPrefix(ACTIVE_TB_ACCESS_TOKEN)) {
      return false;
   }

   // Unique MQTT client id: DEVICE_ID + the device-specific half of the MAC, printed in efuse order
   // (B471F0 for 24:62:AB:F0:71:B4). ESP.getChipId() does not exist on the ESP32.
   char clientId[24];
   snprintf(clientId, sizeof(clientId), "%s-%06X", DEVICE_ID, static_cast<unsigned>((ESP.getEfuseMac() >> 24) & 0xFFFFFFULL));

   if (mqtt.connect(clientId, ACTIVE_TB_ACCESS_TOKEN, nullptr)) {
      connected_ = true;
      Serial.printf("[%lu] TB: mqtt conectado (client=%s, heap=%u)\n", static_cast<unsigned long>(millis()), clientId,
                    static_cast<unsigned>(ESP.getFreeHeap()));
      return true;
   }

   connected_ = false;
   Serial.printf("[%lu] TB: mqtt falhou (state=%d, heap=%u)\n", static_cast<unsigned long>(millis()), static_cast<int>(mqtt.state()),
                 static_cast<unsigned>(ESP.getFreeHeap()));
   return false;
}

bool Telemetry::publish(const char *topic, const char *payload) {
   if (!connected_ || !mqtt.connected()) {
      connected_ = false;
      return false;
   }

   const bool ok = mqtt.publish(topic, payload, false);

   if (!ok) {
      connected_ = false;
   }

   return ok;
}

bool Telemetry::publishEvent(const PendingRecord &record) {
   const PowerState &s = record.power;

   // ThingsBoard historical telemetry uses the { "ts": ..., "values": {...} } form.
   // ts is the ORIGINAL event time (never the transmission time).
   //
   // A boot snapshot (rebootReason != NONE) additionally carries "reboot_reason": the NUMERIC code
   // of the reboot reason (see RebootReason in types.h). Ordinary transitions keep the exact
   // previous payload (no reboot_reason key). The Portuguese text is only for Telegram.
   char reasonField[32] = "";

   if (record.rebootReason != REBOOT_REASON_NONE) {
      snprintf(reasonField, sizeof(reasonField), ",\"%s\":%u", KEY_REBOOT_REASON, static_cast<unsigned>(record.rebootReason));
   }

   if (record.timestamp.kind == TsKind::Epoch) {
      // value * 1000 + subsecond: the millisecond fraction keeps events that happen inside the same
      // second in order (and with distinct ts values) in the ThingsBoard history.
      const unsigned long long ms = timestampEpochMilliseconds(record.timestamp);

      snprintf(payloadBuffer, sizeof(payloadBuffer), "{\"%s\":%llu,\"values\":{\"%s\":%d,\"%s\":%d,\"%s\":%d,\"%s\":%d%s}}", KEY_TS, ms, KEY_REDE_DISP,
               s.redeDisponivel ? 1 : 0, KEY_ALIM_REDE, s.alimentacaoRede ? 1 : 0, KEY_ALIM_OFFGRID, s.alimentacaoOffgrid ? 1 : 0, KEY_ALIM_GERADOR,
               s.alimentacaoGerador ? 1 : 0, reasonField);
   } else {
      // LostSession (or a session that never synced): the absolute time is unknown. Never fabricate
      // an epoch.
      snprintf(payloadBuffer, sizeof(payloadBuffer), "{\"%s\":true,\"values\":{\"%s\":%d,\"%s\":%d,\"%s\":%d,\"%s\":%d%s}}", KEY_TS_UNKNOWN, KEY_REDE_DISP,
               s.redeDisponivel ? 1 : 0, KEY_ALIM_REDE, s.alimentacaoRede ? 1 : 0, KEY_ALIM_OFFGRID, s.alimentacaoOffgrid ? 1 : 0, KEY_ALIM_GERADOR,
               s.alimentacaoGerador ? 1 : 0, reasonField);
   }

   return publish(TB_TELEMETRY_TOPIC, payloadBuffer);
}

void Telemetry::publishHeartbeat(uint32_t now, uint32_t lastAliveEpoch, uint32_t uptimeSeconds) {
   if ((now - lastHeartbeat_) < TB_HEARTBEAT_MS) {
      return;
   }

   lastHeartbeat_ = now;

   if (!connected_) {
      return;
   }

   snprintf(payloadBuffer, sizeof(payloadBuffer), "{\"%s\":%lu,\"%s\":%lu,\"%s\":%d}", KEY_LAST_ALIVE, static_cast<unsigned long>(lastAliveEpoch),
            KEY_UPTIME, static_cast<unsigned long>(uptimeSeconds), KEY_WIFI_RSSI, static_cast<int>(WiFi.RSSI()));

   publish(TB_ATTRIBUTES_TOPIC, payloadBuffer);
}

void Telemetry::update(uint32_t now) {
   if (WiFi.status() != WL_CONNECTED) {
      connected_ = false;
      return;
   }

   if (!mqtt.connected()) {
      connected_ = false;

      const uint32_t delay = (reconnectDelay_ == 0) ? MQTT_RECONNECT_MS : reconnectDelay_;

      if ((now - lastMqttAttempt_) >= delay) {
         lastMqttAttempt_ = now;

         const uint32_t tbStart = millis();

         Serial.printf("[%lu] TB: connect inicio\n", static_cast<unsigned long>(tbStart));

         const bool ok = connectMqtt();

         const uint32_t tbDuration = millis() - tbStart;

         Serial.printf("[%lu] TB: connect fim ok=%d duracao=%lums\n", static_cast<unsigned long>(millis()), ok ? 1 : 0,
                       static_cast<unsigned long>(tbDuration));

         const bool slowFailure = !ok && (tbDuration >= MQTT_SLOW_FAIL_MS);

         reconnectDelay_ = nextMqttReconnectDelay(ok, tbDuration, reconnectDelay_);

         if (ok) {
            // Reconnected: the next attempt (if any) starts again from the base spacing.
         } else if (slowFailure) {
            // Slow failure = the name did not resolve (DNS waits for the lwIP timeout) or the route is gone.
            // The spacing jumps to the cap so the acquisition spends less time blocked (measured
            // 09/12/2026: 13,3 s / 14,0 s per attempt, loop blind for 15,4 s).
            Serial.printf("[%lu] TB: falha lenta (%lums; DNS/rota); proxima tentativa em %lums\n", static_cast<unsigned long>(millis()),
                          static_cast<unsigned long>(tbDuration), static_cast<unsigned long>(reconnectDelay_));
         } else {
            // Fast failure (broker refused, no listener): the connect is a synchronous TLS handshake (~3 s to
            // ~8 s measured). Doubling the spacing keeps the acquisition blind for a SMALLER fraction of the
            // time while the broker is down.
            Serial.printf("[%lu] TB: proxima tentativa em %lums\n", static_cast<unsigned long>(millis()),
                          static_cast<unsigned long>(reconnectDelay_));
         }
      }

      return;
   }

   reconnectDelay_ = MQTT_RECONNECT_MS;
   connected_ = true;
   mqtt.loop();
}

void Telemetry::closeConnection() {
   // Releases BOTH the MQTT session and the TLS client (socket + context). update() reconnects on its
   // own, so this is a safe, temporary release - used before the OTA download (Etapa 12).
   mqtt.disconnect();
   tlsClient.stop();
   connected_ = false;
   lastMqttAttempt_ = 0; // let the next update() reconnect immediately

   Serial.printf("[%lu] TB: conexao TLS liberada (heap=%u)\n", static_cast<unsigned long>(millis()), static_cast<unsigned>(ESP.getFreeHeap()));
}
