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
#include "ota_body.h"
#include "ota_version.h"
#include "telegram_ca.h"
#include "types.h"

namespace {

// Receives the bytes of the running download. 1 KiB keeps the stack small while giving the TLS layer
// enough per call to avoid a syscall per byte.
uint8_t otaBuffer[1024];

// The bench path is the ONLY place plain HTTP is accepted (BENCH_OTA_URL, empty in the field). It is
// compiled out with BENCH_FEATURES = false (include/config.h), so a field image has no code path that
// accepts `http://` for the OTA.
bool isPlainHttp(const char *url) {
   if (!BENCH_FEATURES) {
      return false;
   }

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
//
// O fim da leitura e' DETERMINISTICO (achado F37): o tamanho DECLARADO (`Content-Length`) e' respeitado,
// o teto do projeto passa por OtaBody::effectiveCap() e a conexao e' fechada pelo servidor
// (`useHTTP10(true)` no chamador, que dispensa keep-alive e `chunked`). Antes, quando o corpo era menor
// que o teto e a conexao continuava aberta, o laco esperava o deadline inteiro (15 s) - bloqueando a
// aquisicao dos GPIOs em toda consulta de versao - e um corpo cortado ainda podia formar JSON valido.
//
// `limitHit` = o teto do PROJETO foi atingido (corpo grande demais para ser aceito);
// `complete`  = o corpo terminou (tamanho declarado lido por inteiro ou fim de conexao).
String readBoundedBody(HTTPClient &http, size_t limit, long declaredBytes, uint32_t deadlineMillis, bool &limitHit, bool &complete) {
   limitHit = false;
   complete = false;

   const size_t cap = OtaBody::effectiveCap(limit, declaredBytes);

   String body;
   body.reserve(cap < 4096 ? cap : 4096);

   WiFiClient *stream = http.getStreamPtr();

   if (stream == nullptr) {
      return body;
   }

   while (static_cast<int32_t>(millis() - deadlineMillis) < 0) {
      // Corpo declarado lido por inteiro: nada a esperar (com keep-alive a conexao seguiria aberta).
      if (declaredBytes > 0 && body.length() >= static_cast<size_t>(declaredBytes)) {
         complete = true;
         break;
      }

      // effectiveCap() garante cap <= declaredBytes, portanto chegar aqui significa que o teto do
      // projeto foi atingido com um corpo declarado maior que ele.
      if (body.length() >= cap) {
         limitHit = true;
         break;
      }

      const int available = stream->available();

      if (available <= 0) {
         if (!http.connected()) {
            complete = true; // fim de conexao: o corpo terminou (HTTP/1.0)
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
   // "newer" so the install path can be exercised end to end without publishing a release. Ignored
   // unless BENCH_FEATURES is enabled.
   if (BENCH_FEATURES && strlen(BENCH_OTA_URL) > 0) {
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
   // HTTP/1.0 (achado F37): forca `Connection: close` e elimina `chunked`, dando um FIM DETERMINISTICO
   // ao corpo. Sem isso, um corpo menor que OTA_VERSION_BODY_MAX mantinha o laco esperando o deadline
   // inteiro e os tamanhos hexadecimais de um `chunked` entrariam no JSON.
   //
   // O redirect aqui e' o de /releases/latest (renomeacao de repositorio) e permanece no mesmo host, por
   // isso o redirect interno do HTTPClient e' aceitavel nesta chamada; o download do ASSET, que sai para
   // outro host, e' tratado em run() sem reenviar o token.
   http.useHTTP10(true);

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

   // O tamanho declarado e' lido ANTES de end(): depois dele o HTTPClient limpa a resposta.
   const long declared = http.getSize();
   bool bodyLimitHit = false;
   bool bodyComplete = false;

   const String body = readBoundedBody(http, OTA_VERSION_BODY_MAX, declared, millis() + OTA_HTTP_TIMEOUT_MS, bodyLimitHit, bodyComplete);
   http.end();

   StaticJsonDocument<512> filter;
   filter["tag_name"] = true;
   filter["draft"] = true;
   filter["prerelease"] = true;
   filter["assets"][0]["name"] = true;
   filter["assets"][0]["size"] = true;
   filter["assets"][0]["url"] = true;

   DynamicJsonDocument doc(4096);

   const DeserializationError jsonErr = deserializeJson(doc, body, DeserializationOption::Filter(filter));

   // Veredito UNICO de leitura + parse (achado F37), pela camada pura coberta no harness: distingue
   // corpo vazio, corpo grande demais, JSON invalido, corpo INCOMPLETO e falta de memoria. Antes,
   // qualquer erro caia no mesmo "JSON invalido" e um corpo cortado que ainda formasse JSON passava.
   const OtaBody::Outcome outcome = OtaBody::classify(body.length(), bodyLimitHit, jsonErr == DeserializationError::Ok,
                                                      jsonErr == DeserializationError::NoMemory, jsonErr == DeserializationError::IncompleteInput, bodyComplete);

   Serial.printf("[%lu] OTA VER: corpo=%u B declarado=%ld completo=%d teto=%d resultado=%s\n", static_cast<unsigned long>(millis()),
                 static_cast<unsigned>(body.length()), declared, bodyComplete ? 1 : 0, bodyLimitHit ? 1 : 0, OtaBody::name(outcome));

   if (outcome != OtaBody::Outcome::Ok) {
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

   // Selecao do asset com a MESMA politica de selectAssetUrl() (include/ota_asset.h, pura e coberta no
   // harness): o nome tem de casar EXATAMENTE e aparecer UMA unica vez. Antes o primeiro asset com o nome
   // era aceito (`break`), entao uma release com dois assets homonimos escolhia um deles em silencio.
   const char *pickedUrl = nullptr;
   uint32_t assetMatches = 0;
   uint32_t pickedSize = 0;

   for (JsonObject asset : doc["assets"].as<JsonArray>()) {
      const char *name = asset["name"] | "";

      if (strcmp(name, OTA_ASSET_NAME) != 0) {
         continue;
      }

      ++assetMatches;
      pickedUrl = asset["url"] | "";
      pickedSize = asset["size"] | 0U;
   }

   if (assetMatches == 0) {
      Serial.printf("OTA VER: release %s nao traz o asset %s\n", tag, OTA_ASSET_NAME);
      return VersionStatus::Unknown;
   }

   if (assetMatches > 1) {
      Serial.printf("OTA VER: release %s traz %u assets chamados %s; ambiguo, nada sera baixado\n", tag, static_cast<unsigned>(assetMatches),
                    OTA_ASSET_NAME);
      return VersionStatus::Unknown;
   }

   if (pickedUrl == nullptr || pickedUrl[0] == '\0') {
      Serial.printf("OTA VER: asset %s sem URL na release %s\n", OTA_ASSET_NAME, tag);
      return VersionStatus::Unknown;
   }

   // A URL precisa caber em PersistedState::otaAssetUrl. Antes ela era truncada no snprintf de main.cpp e
   // o boot do OTA baixava um endereco invalido depois de o /ota ter prometido a atualizacao.
   if (strlen(pickedUrl) + 1 > OTA_ASSET_URL_MAX) {
      Serial.printf("OTA VER: URL do asset excede OTA_ASSET_URL_MAX (%u B); nada sera baixado\n", static_cast<unsigned>(OTA_ASSET_URL_MAX));
      return VersionStatus::Unknown;
   }

   assetUrl = pickedUrl;
   Serial.printf("OTA VER: asset %s (%u B) localizado\n", OTA_ASSET_NAME, static_cast<unsigned>(pickedSize));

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

   // O redirecionamento e' tratado AQUI (achado F37). O HTTPClient do core, ao seguir um redirect,
   // chama setURL() e NAO limpa os cabecalhos customizados (`_headers` sobrevive), portanto o
   // `Authorization` configurado para api.github.com era reenviado ao host do asset (CDN), que nao
   // precisa dele: um PAT vazava para outro servico. Cada salto passa a ser uma requisicao NOVA, com os
   // cabecalhos declarados explicitamente por este projeto.
   http.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);

   // Sem reaproveitar a conexao: o corpo e' lido ate' o tamanho declarado e a conexao e' fechada depois
   // (o proximo salto abre outra), o que tambem evita esperar o fim de um keep-alive.
   http.setReuse(false);

   String requestUrl = String(url);
   bool onRedirectTarget = false; // depois do primeiro salto o token NAO viaja mais
   bool begun = false;
   int status = 0;

   for (uint8_t hop = 0;; ++hop) {
      const bool plainHop = isPlainHttp(requestUrl.c_str());

      if (plainHop) {
         begun = http.begin(plainClient, requestUrl);
      } else {
         // A imagem de bancada pode estar no endpoint de arquivos do Telegram (alcancavel quando o
         // roteador bloqueia trafego entre clientes da LAN); essa cadeia termina na raiz GoDaddy, e nao no
         // bundle do GitHub. Em campo a URL e' sempre um asset do GitHub e GITHUB_OTA_CA se aplica.
         // (Somente bancada: compilado fora com BENCH_FEATURES = false.)
         const bool telegramHost = BENCH_FEATURES && requestUrl.indexOf("api.telegram.org") >= 0;

         secureClient.setCACert(telegramHost ? TELEGRAM_CA : GITHUB_OTA_CA);
         secureClient.setHandshakeTimeout(OTA_HTTP_TIMEOUT_MS / 1000UL); // ESP32: segundos
         secureClient.setTimeout(OTA_HTTP_TIMEOUT_MS / 1000UL);
         begun = http.begin(secureClient, requestUrl);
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
      if (!plainHop && requestUrl.indexOf("api.github.com") >= 0) {
         http.addHeader("Accept", "application/octet-stream");
      }

      // O token autentica a consulta a API do GitHub (limite de 60 req/h sem ele). O destino do
      // redirecionamento (CDN) e' publico e NAO recebe o cabecalho (achado F37).
      if (!plainHop && !onRedirectTarget && tokenUsable()) {
         http.addHeader("Authorization", String("Bearer ") + GITHUB_OTA_TOKEN);
      }

      status = http.GET();

      Serial.printf("[%lu] OTA: http=%d hop=%u origem=%s\n", static_cast<unsigned long>(millis()), status, static_cast<unsigned>(hop),
                    plainHop ? "http-bancada" : (onRedirectTarget ? "cdn" : "api"));

      if (status == HTTP_CODE_OK) {
         break;
      }

      const bool redirected = (status == HTTP_CODE_MOVED_PERMANENTLY || status == HTTP_CODE_FOUND || status == HTTP_CODE_SEE_OTHER ||
                               status == HTTP_CODE_TEMPORARY_REDIRECT || status == 308);

      // getLocation() precisa ser lido ANTES de end(): end() limpa o estado da requisicao.
      String location = redirected ? http.getLocation() : String();

      http.end();

      if (!redirected || location.length() == 0) {
         return false;
      }

      // Destino relativo nao e' resolvido por adivinhacao: um host errado receberia a requisicao. O GitHub
      // sempre devolve Location absoluto.
      if (!location.startsWith("http://") && !location.startsWith("https://")) {
         Serial.println("OTA: redirecionamento sem URL absoluta; recusado");
         return false;
      }

      if (hop >= OTA_MAX_REDIRECTS) {
         Serial.println("OTA: numero de redirecionamentos acima do limite; recusado");
         return false;
      }

      requestUrl = location;
      onRedirectTarget = true;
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

      // Leitura limitada ao que FALTA do corpo declarado (achado F37): `readBytes(..., 1024)` sempre
      // pedia 1024 B, entao o ultimo bloco (menor que isso) esperava o timeout do socket (~15 s) com o
      // loop cego, logo antes do Update.end(). `read()` devolve o que estiver disponivel ate' `toRead`.
      const size_t remaining = static_cast<size_t>(contentLength) - written;
      const size_t toRead = (remaining < sizeof(otaBuffer)) ? remaining : sizeof(otaBuffer);

      const size_t chunk = stream->read(otaBuffer, toRead);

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

