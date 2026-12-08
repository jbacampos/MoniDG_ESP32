#pragma once

#include <Arduino.h>

// Etapa 8 - conectividade Wi-Fi sem bloquear a aquisicao.
//
// Mesma interface da origem (begin/update/connected): update() e chamado a cada loop(), nunca
// espera conexao e nunca atrasa a amostragem dos GPIOs. Uma tentativa a cada WIFI_RETRY_MS.
//
// Diferenca de plataforma: `WiFi.persistent(false)` (ESP8266) NAO existe no core ESP32 2.0.17. No
// ESP32 nada e gravado em NVS a menos que WiFi.persistent() seja habilitado explicitamente, ou seja,
// o comportamento da origem (nunca persistir credenciais no chip) ja e o padrao.
//
// Diagnostico no proprio header: statusText()/localIp()/rssi() existem para o log de bancada, sem
// obrigar quem inclui este header a incluir <WiFi.h>.
class WiFiManager {
public:
   void begin();
   void update(uint32_t now);

   bool connected() const;

   // True quando a credencial do ambiente ativo ainda e um placeholder "COLOQUE_...".
   bool credentialsPending() const;

   // Estado WL_* corrente como texto ("CONNECTED", "NO_SSID_AVAIL", ...).
   const char *statusText() const;

   // IPv4 atual ("0.0.0.0" quando desconectado) e RSSI em dBm (0 quando desconectado).
   String localIp() const;
   int32_t rssi() const;
};
