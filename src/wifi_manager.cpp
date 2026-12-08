#include "wifi_manager.h"

#include <WiFi.h>

#include "config.h"
#include "credentials.h"

namespace {
uint32_t lastAttempt = 0;

// WL_* codes as text. Kept local so the header does not need <WiFi.h>.
const char *statusToText(wl_status_t status) {
   switch (status) {
   case WL_IDLE_STATUS:
      return "IDLE";
   case WL_NO_SSID_AVAIL:
      return "NO_SSID_AVAIL";
   case WL_SCAN_COMPLETED:
      return "SCAN_COMPLETED";
   case WL_CONNECTED:
      return "CONNECTED";
   case WL_CONNECT_FAILED:
      return "CONNECT_FAILED";
   case WL_CONNECTION_LOST:
      return "CONNECTION_LOST";
   case WL_DISCONNECTED:
      return "DISCONNECTED";
   case WL_NO_SHIELD:
      return "NO_SHIELD";
   default:
      return "UNKNOWN";
   }
}
} // namespace

void WiFiManager::begin() {
   // Station only, and never persist the credentials in NVS: on the ESP32 that is already the
   // default (WiFi.persistent() is opt-in and does not exist as an ESP8266-style call), so the
   // reference behaviour is preserved without the ESP8266 line.
   WiFi.mode(WIFI_STA);
   WiFi.setAutoReconnect(true);

   lastAttempt = millis();

   if (credentialsPending()) {
      // A placeholder can only fail, and trying would hide the real cause. The acquisition keeps
      // running; the operator sees the pending credential on every boot.
      Serial.printf("REDE: credencial de Wi-Fi pendente em %s (ambiente %s) - sem tentativa de conexao\n", activeSecretsFileName(),
                    TEST_MODE ? "TESTE" : "PRODUCAO");
      return;
   }

   Serial.printf("REDE: conectando a \"%s\" (ambiente %s)\n", ACTIVE_WIFI_SSID, TEST_MODE ? "TESTE" : "PRODUCAO");
   WiFi.begin(ACTIVE_WIFI_SSID, ACTIVE_WIFI_PASSWORD);
}

void WiFiManager::update(uint32_t now) {
   // Connected (or no usable credential): nothing to do. Never blocks the caller.
   if (WiFi.status() == WL_CONNECTED || credentialsPending()) {
      return;
   }

   if (static_cast<uint32_t>(now - lastAttempt) < WIFI_RETRY_MS) {
      return;
   }

   lastAttempt = now;
   WiFi.disconnect(false);
   WiFi.begin(ACTIVE_WIFI_SSID, ACTIVE_WIFI_PASSWORD);
}

bool WiFiManager::connected() const {
   return WiFi.status() == WL_CONNECTED;
}

bool WiFiManager::credentialsPending() const {
   return wifiCredentialsPending();
}

const char *WiFiManager::statusText() const {
   return statusToText(WiFi.status());
}

String WiFiManager::localIp() const {
   return WiFi.localIP().toString();
}

int32_t WiFiManager::rssi() const {
   if (WiFi.status() != WL_CONNECTED) {
      return 0;
   }

   return WiFi.RSSI();
}
