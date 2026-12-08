#pragma once

#include "types.h"

// ThingsBoard transport (MQTT over TLS).
class Telemetry {
public:
   bool begin();
   void update(uint32_t now);

   // Releases the ThingsBoard socket and its TLS context, so the heap has a contiguous block free
   // for the OTA client (Etapa 12). The next update() reconnects normally.
   void closeConnection();

   bool connected() const { return connected_; }

   // Publishes one historical event (telemetry, with its ORIGINAL timestamp).
   bool publishEvent(const PendingRecord &record);

   // Publishes supervision attributes. Self-throttled. lastAliveEpoch may be 0.
   void publishHeartbeat(uint32_t now, uint32_t lastAliveEpoch);

private:
   bool connectMqtt();
   bool publish(const char *topic, const char *payload);

   uint32_t lastMqttAttempt_ = 0;
   uint32_t lastHeartbeat_ = 0;
   // Current spacing between connect attempts while disconnected (0 = use MQTT_RECONNECT_MS).
   uint32_t reconnectDelay_ = 0;
   bool connected_ = false;
};
