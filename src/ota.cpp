#include "ota.h"

#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <Update.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <esp_ota_ops.h>

#include "config.h"
#include "credentials.h"
#include "github_ota_ca.h"
#include "ota_version.h"
#include "telegram_ca.h"

namespace {

// Receives the bytes of the running download. 1 KiB keeps the stack small while giving the TLS layer
// enough per call to avoid a syscall per byte.
uint8_t otaBuffer[1024];

// The bench path is the ONLY place plain HTTP is accepted (BENCH_OTA_URL, empty in the field).
bool isPlainHttp(const char *url) {
   return url != nullptr && strncmp(url, "http://", 7) == 0;
}

// The token is the GITHUB personal access token (GITHUB_OTA_TOKEN), NOT a Telegram credential: the
// symbol lives in secrets.h next to the Telegram values only by historical accident. It is optional
// for a public repository: without it the API call is anonymous (60 requests/hour).
bool tokenUsable() {
   return GITHUB_OTA_TOKEN[0] != '\0' && !hasPlaceholderPrefix(GITHUB_OTA_TOKEN);
}

// Reads a bounded body from an open HTTPClient connection (never unbounded: an unexpected huge reply
// must not allocate the heap away).
String readBoundedBody(HTTPClient &http, size_t maxBytes, uint32_t deadlineMillis) {
   String body;
   body.reserve(maxBytes < 4096 ? maxBytes : 4096);

   WiFiClient *stream = http.getStreamPtr();

   if (stream == nullptr) {
      return body;
   }

   while (static_cast<int32_t>(millis() - deadlineMillis) < 0) {
      const int available = stream->available();

      if (available <= 0) {
         if (!http.connected()) {
            break;
         }

         delay(1);
         continue;
      }

      const int c = stream->read();

      if (c < 0) {
         break;
      }

      body += static_cast<char>(c);

      if (body.length() >= maxBytes) {
         break;
      }
   }

   return body;
}

} // namespace

bool Ota::begin() {
   // Nothing to initialise: the TLF client is created per request and the partition table already has
   // two application slots (partitions.csv). Kept for interface parity with the ESP8266 original.
   return true;
}

Ota::VersionStatus Ota::checkVersion(String &remoteVersion, String &assetUrl, bool force) {
   remoteVersion = "";
   assetUrl = "";

   // Bench mode: no GitHub round-trip. The URL given in config.h is used as-is and always counts as
   // "newer" so the install path can be exercised end to end without publishing a release.
   if (strlen(BENCH_OTA_URL) > 0) {
      remoteVersion = "(bancada)";
      assetUrl = BENCH_OTA_URL;
      Serial.printf("[%lu] OTA: modo bancada - URL %s (sem consulta ao GitHub)\n", static_cast<unsigned long>(millis()), BENCH_OTA_URL);
      return VersionStatus::Newer;
   }

   WiFiClientSecure client;
   client.setCACert(GITHUB_OTA_CA);
   client.setHandshakeTimeout(OTA_HTTP_TIMEOUT_MS / 1000UL); // ESP32: segundos (o core multiplica por 1000)
   client.setTimeout(OTA_HTTP_TIMEOUT_MS / 1000UL);         // ESP32: segundos

   HTTPClient http;
   http.setTimeout(OTA_HTTP_TIMEOUT_MS);
   http.setConnectTimeout(OTA_HTTP_TIMEOUT_MS);
   http.setUserAgent(OTA_USER_AGENT);
   http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);

   if (!http.begin(client, OTA_VERSION_URL)) {
      Serial.println("OTA VER: nao foi possivel abrir a requisicao");
      return VersionStatus::Unknown;
   }

   http.addHeader("Accept", "application/vnd.github+json");

   if (tokenUsable()) {
      http.addHeader("Authorization", String("Bearer ") + GITHUB_OTA_TOKEN);
   }

   const uint32_t start = millis();
   const int status = http.GET();

   Serial.printf("[%lu] OTA VER: http=%d duracao=%lums\n", static_cast<unsigned long>(millis()), status, static_cast<unsigned long>(millis() - start));

   if (status != HTTP_CODE_OK) {
      // 404 = nenhuma release publicada; 403/429 = recusa/limite. Nenhum dos dois instala nada.
      http.end();
      return VersionStatus::Unknown;
   }

   const String body = readBoundedBody(http, OTA_VERSION_BODY_MAX, millis() + OTA_HTTP_TIMEOUT_MS);
   http.end();

   StaticJsonDocument<512> filter;
   filter["tag_name"] = true;
   filter["draft"] = true;
   filter["prerelease"] = true;
   filter["assets"][0]["name"] = true;
   filter["assets"][0]["size"] = true;
   filter["assets"][0]["url"] = true;

   DynamicJsonDocument doc(4096);

   if (deserializeJson(doc, body, DeserializationOption::Filter(filter)) != DeserializationError::Ok) {
      Serial.println("OTA VER: JSON invalido");
      return VersionStatus::Unknown;
   }

   const char *tag = doc["tag_name"] | "";

   remoteVersion = tag;
   Serial.printf("OTA VER: publicada=%s instalada=%s draft=%d pre=%d force=%d\n", tag, FIRMWARE_VERSION, (doc["draft"] | false) ? 1 : 0,
                 (doc["prerelease"] | false) ? 1 : 0, force ? 1 : 0);

   if ((doc["draft"] | false) || (doc["prerelease"] | false)) {
      return VersionStatus::UpToDate; // nunca instala rascunho/pre-lancamento
   }

   // /ota force: a comparacao de versao e' dispensada, mas a tag continua tendo de ser valida (o
   // shouldInstall() puro recusa "lixo"/"1.7"/"v1.7.0-rc1" mesmo com force).
   if (!ota_version::shouldInstall(tag, FIRMWARE_VERSION, force)) {
      return VersionStatus::UpToDate;
   }

   for (JsonObject asset : doc["assets"].as<JsonArray>()) {
      const char *name = asset["name"] | "";

      if (strcmp(name, OTA_ASSET_NAME) != 0) {
         continue;
      }

      assetUrl = asset["url"].as<String>();
      Serial.printf("OTA VER: asset %s (%u B) localizado\n", OTA_ASSET_NAME, static_cast<unsigned>(asset["size"] | 0U));
      break;
   }

   if (assetUrl.length() == 0) {
      Serial.printf("OTA VER: release %s nao traz o asset %s\n", tag, OTA_ASSET_NAME);
      return VersionStatus::Unknown;
   }

   return VersionStatus::Newer;
}

bool Ota::run(const char *url) {
   if (url == nullptr || strlen(url) == 0) {
      Serial.println("OTA: URL vazia; nada a instalar");
      return false;
   }

   // O download vai para a particao INATIVA. Sem segundo slot nao ha OTA possivel.
   const esp_partition_t *target = esp_ota_get_next_update_partition(nullptr);

   if (target == nullptr) {
      Serial.println("OTA: tabela de particoes sem slot de aplicacao livre");
      return false;
   }

   const bool plain = isPlainHttp(url);

   Serial.printf("[%lu] OTA: inicio alvo=%s @0x%06X (%u B) %s\n", static_cast<unsigned long>(millis()), target->label, static_cast<unsigned>(target->address),
                 static_cast<unsigned>(target->size), plain ? "(HTTP de bancada)" : "(TLS)");

   WiFiClientSecure secureClient;
   WiFiClient plainClient;

   HTTPClient http;
   http.setTimeout(OTA_HTTP_TIMEOUT_MS);
   http.setConnectTimeout(OTA_HTTP_TIMEOUT_MS);
   http.setUserAgent(OTA_USER_AGENT);
   http.setFollowRedirects(HTTPC_FORCE_FOLLOW_REDIRECTS);

   bool begun = false;

   if (plain) {
      begun = http.begin(plainClient, url);
   } else {
      // A imagem de bancada pode estar no endpoint de arquivos do Telegram (alcancavel quando o
      // roteador bloqueia trafego entre clientes da LAN); essa cadeia termina na raiz GoDaddy, e nao no
      // bundle do GitHub. Em campo a URL e' sempre um asset do GitHub e GITHUB_OTA_CA se aplica.
      const bool telegramHost = strstr(url, "api.telegram.org") != nullptr;

      secureClient.setCACert(telegramHost ? TELEGRAM_CA : GITHUB_OTA_CA);
      secureClient.setHandshakeTimeout(OTA_HTTP_TIMEOUT_MS / 1000UL); // ESP32: segundos
      secureClient.setTimeout(OTA_HTTP_TIMEOUT_MS / 1000UL);
      begun = http.begin(secureClient, url);
   }

   if (!begun) {
      Serial.println("OTA: nao foi possivel abrir a requisicao de download");
      return false;
   }

   // A URL de asset da API (api.github.com/repos/<dono>/<repo>/releases/assets/<id>) SO devolve o
   // binario quando o cliente pede octet-stream. Sem este cabecalho a API responde 200 com o JSON de
   // metadados (1.477 B na release v1.7.1) e o Update recusaria por tamanho - foi exatamente o que
   // aconteceu na bancada em 08/12/2026. O endpoint estavel
   // (github.com/<dono>/<repo>/releases/download/<tag>/<asset>) nao precisa deste cabecalho.
   if (!plain && strstr(url, "api.github.com") != nullptr) {
      http.addHeader("Accept", "application/octet-stream");
   }

   // O endpoint estavel do asset exige o token; o CDN (apos o redirecionamento) nao deve recebe-lo.
   if (!plain && tokenUsable()) {
      http.addHeader("Authorization", String("Bearer ") + GITHUB_OTA_TOKEN);
   }

   const int status = http.GET();

   Serial.printf("[%lu] OTA: http=%d\n", static_cast<unsigned long>(millis()), status);

   if (status != HTTP_CODE_OK) {
      http.end();
      return false;
   }

   const int contentLength = http.getSize();

   if (contentLength <= 0) {
      Serial.println("OTA: tamanho da imagem desconhecido; recusada");
      http.end();
      return false;
   }

   if (static_cast<uint32_t>(contentLength) < OTA_MIN_IMAGE_BYTES) {
      Serial.printf("OTA: imagem pequena demais (%d B); recusada\n", contentLength);
      http.end();
      return false;
   }

   if (static_cast<uint32_t>(contentLength) > target->size) {
      Serial.printf("OTA: imagem (%d B) maior que a particao de destino (%u B); recusada\n", contentLength, static_cast<unsigned>(target->size));
      http.end();
      return false;
   }

   if (!Update.begin(static_cast<size_t>(contentLength), U_FLASH)) {
      Serial.printf("OTA: Update.begin recusou (%s)\n", Update.errorString());
      http.end();
      return false;
   }

   WiFiClient *stream = http.getStreamPtr();
   size_t written = 0;
   uint32_t lastData = millis();

   while (written < static_cast<size_t>(contentLength)) {
      const int available = (stream != nullptr) ? stream->available() : 0;

      if (available <= 0) {
         if (!http.connected()) {
            break; // conexao caiu antes do fim
         }

         if (static_cast<uint32_t>(millis() - lastData) >= OTA_IDLE_TIMEOUT_MS) {
            Serial.println("OTA: download parado; abortando");
            Update.abort();
            http.end();
            return false;
         }

         delay(1);
         continue;
      }

      const size_t chunk = stream->readBytes(otaBuffer, sizeof(otaBuffer));

      if (chunk == 0) {
         break;
      }

      if (Update.write(otaBuffer, chunk) != chunk) {
         Serial.printf("OTA: Update.write falhou (%s)\n", Update.errorString());
         Update.abort();
         http.end();
         return false;
      }

      written += chunk;
      lastData = millis();
   }

   http.end();

   if (written != static_cast<size_t>(contentLength)) {
      Serial.printf("OTA: recebidos %u de %d B; imagem recusada (a atual continua valendo)\n", static_cast<unsigned>(written), contentLength);
      Update.abort();
      return false;
   }

   // So aqui o slot de boot muda. Qualquer falha acima deixa a imagem em execucao intacta.
   if (!Update.end(true)) {
      Serial.printf("OTA: Update.end falhou (%s)\n", Update.errorString());
      return false;
   }

   Serial.printf("[%lu] OTA: imagem gravada (%u B) e slot de boot atualizado\n", static_cast<unsigned long>(millis()), static_cast<unsigned>(written));

   return true;
}

