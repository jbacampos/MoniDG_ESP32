#include "telegram.h"

#include <ArduinoJson.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>

#include "config.h"
#include "credentials.h"
#include "telegram_ca.h"
#include "tg_commands.h"
#include "tg_offset_skip.h"
#include "tg_updates.h"

namespace {
   constexpr char TELEGRAM_HOST[] = "api.telegram.org";

   constexpr size_t TG_DIAG_BODY_MAX = 160;
   constexpr size_t TG_DIAG_DESC_MAX = 120;

   // Diagnostic-only: elapsed milliseconds since "start".
   uint32_t elapsedMs(uint32_t start) {
      return static_cast<uint32_t>(millis() - start);
   }

   // Diagnostic-only: bounded, single-line view of a raw HTTP body snippet.
   // CR/LF become spaces so the whole snippet stays on one Serial line.
   String diagBody(const String &body) {
      String out = body.substring(0, TG_DIAG_BODY_MAX);
      out.replace("\r", " ");
      out.replace("\n", " ");
      return out;
   }

   // Diagnostic-only: clock + duration wrapper for the per-request summary.
   void httpLog(const char *method, bool ok, int http, uint32_t start) {
      Serial.printf("[%lu] TG HTTP: %s fim ok=%d http=%d duracao=%lums\n", static_cast<unsigned long>(millis()), method, ok ? 1 : 0, http,
                    static_cast<unsigned long>(elapsedMs(start)));
   }

   // Diagnostic-only: the request failed before any HTTP reply was read, so the
   // transport state is made explicit.
   void httpTransportLog(const char *method, const char *state, uint32_t start) {
      Serial.printf("[%lu] TG HTTP: %s transporte=%s http=0 duracao=%lums\n", static_cast<unsigned long>(millis()), method, state,
                    static_cast<unsigned long>(elapsedMs(start)));
   }

   // Diagnostic-only: heap snapshot around the TLS client lifecycle.
   // Platform delta: the ESP8266 used getMaxFreeBlockSize()/getHeapFragmentation() (BearSSL
   // specifics). The ESP32 core exposes the free and the minimum-free heap only (decision 5), so the
   // line reports those two.
   void heapLog(const char *method, const char *tag) {
      Serial.printf("[%lu] TG HEAP: %s %s free=%u minfree=%u\n", static_cast<unsigned long>(millis()), method, tag,
                    static_cast<unsigned>(ESP.getFreeHeap()), static_cast<unsigned>(ESP.getMinFreeHeap()));
   }

   // ---------------------------------------------------------------------------
   // Persistent Telegram TLS connection.
   //
   // Created on demand, reused by every Telegram request (getUpdates /
   // deleteMessage / sendSticker / sendMessage) and closed explicitly by
   // Telegram::closeConnection(). Requests use HTTP/1.1 keep-alive, so the end of
   // each response is determined by its own framing (Content-Length or chunked)
   // and never by the socket closing.
   // ---------------------------------------------------------------------------
   WiFiClientSecure *tgClient = nullptr;

   // Instrumentation only: it measures
   // the effect of spacing reused requests and never changes the HTTP/TLS logic.
   uint32_t tgLastReqEndMs = 0; // millis() when the previous request really ended
   bool tgReqReused = false;    // the request in flight uses a reused connection
   bool tgReqAnyByte = false;   // at least one response byte was received
   bool tgReqWriteOk = false;   // the request write completed normally

   // O servidor declarou `Connection: close` na resposta em curso (achado F37). O cabecalho era apenas
   // registrado; manter o socket como "reutilizavel" custava um NO_DATA_TIMEOUT de 8 s no pedido
   // seguinte. A conexao e' descartada ao fim da resposta.
   bool tgRespClose = false;

   uint32_t tgReuseAttempts = 0;  // reuse branch taken in ensureConnection()
   uint32_t tgReuseSuccess = 0;   // reused request whose response was framed
   uint32_t tgReuseStalls = 0;    // reused + write ok + zero bytes + NO_DATA_TIMEOUT
   uint32_t tgNewConnections = 0; // TLS connections actually established

   // Phase timestamps of the response read in flight, all
   // compared against tgT0 (the instant the request write returned). 0 means the
   // phase was never reached.
   uint32_t tgT0 = 0; // right after the request write returned
   uint32_t tgT1 = 0; // first response byte
   uint32_t tgT2 = 0; // status line complete
   uint32_t tgT3 = 0; // headers complete
   uint32_t tgT4 = 0; // body complete (success only)

   // Prints a phase as "<n>ms" relative to t0, or "NONE".
   void tgPhaseText(char *out, size_t len, uint32_t stamp, uint32_t t0) {
      if (stamp == 0) {
         snprintf(out, len, "NONE");
      } else {
         snprintf(out, len, "%lums", static_cast<unsigned long>(stamp - t0));
      }
   }

   // Diagnostic-only: connection lifecycle of the persistent TLS client.
   void tlsLog(const char *state) {
      Serial.printf("[%lu] TG TLS: %s\n", static_cast<unsigned long>(millis()), state);
   }

   // Stops and releases the persistent client (safe when none exists).
   void dropTgConnection() {
      if (tgClient != nullptr) {
         tgClient->stop();
         delete tgClient;
         tgClient = nullptr;
         tlsLog("conexao fechada");
      }
   }

   // Overflow-safe absolute-deadline test.
   bool tgExpired(uint32_t deadline) {
      return static_cast<int32_t>(millis() - deadline) >= 0;
   }

   // Creates the persistent client when missing/dead, otherwise reuses it.
   bool ensureConnection() {
      if (tgClient != nullptr && tgClient->connected()) {
         tlsLog("conexao reutilizada");
         tgReuseAttempts++;
         tgReqReused = true;
         return true;
      }

      if (tgClient != nullptr) {
         // The server (or the network) closed the previous connection.
         tlsLog("reconectando");
         dropTgConnection();
      }

      WiFiClientSecure *client = new WiFiClientSecure();

      // TLS validation, NEVER setInsecure(): the certificate chain terminates at the GoDaddy Root CA
      // G2 embedded in include/telegram_ca.h, and hostname/SNI stay validated. This is the item 1 of
      // the inherited decisions (the ESP8266 original used setInsecure()).
      client->setCACert(TELEGRAM_CA);

      // Platform delta: the ESP32 core's setTimeout() takes SECONDS (the ESP8266 one took
      // milliseconds) and the reply deadline is enforced by the read loop itself
      // (TELEGRAM_RESPONSE_TIMEOUT_MS), so 2 s is only the socket-level bound.
      client->setTimeout(2);

      // Bounded handshake, also in SECONDS (the core multiplies by 1000). Without this call the client
      // kept the core default (120 s): a handshake stuck after the TCP connect blocked the whole loop
      // for two minutes, with no Task WDT intervention. Measured handshakes here cost 2-3 s.
      client->setHandshakeTimeout(TLS_HANDSHAKE_TIMEOUT_S);

      // setBufferSizes(4096, 512) is a BearSSL (ESP8266) call and does not exist here; the ESP32 TLS
      // client allocates its own buffers and closeConnection() releases them.

      // connect(host) does its own DNS lookup with a fixed platform timeout. Resolving here first
      // leaves the answer in the lwIP DNS cache, so the framework lookup answers "address already
      // known" (ERR_OK) without a second DNS. Platform delta: the ESP32 core's hostByName() takes no
      // timeout argument (the ESP8266 one accepted TELEGRAM_CONNECT_TIMEOUT_MS), so the bound is the
      // platform's own.
      IPAddress resolved;

      if (!WiFi.hostByName(TELEGRAM_HOST, resolved)) {
         // Diagnostic-only: with a marginal Wi-Fi link the lwIP DNS timeout (~14 s observed) is the
         // first thing to fail, and the generic `start_ssl_client: -1` printed by the core does NOT
         // say whether the name, the socket or the handshake broke. This line separates DNS from
         // TCP/TLS and shows the signal level at the instant of the failure.
         Serial.printf("[%lu] TG DIAG: DNS de %s falhou (rssi=%d dBm)\n", static_cast<unsigned long>(millis()), TELEGRAM_HOST,
                       static_cast<int>(WiFi.RSSI()));
         client->stop();
         delete client;
         return false;
      }

      if (!client->connect(TELEGRAM_HOST, 443)) {
         // TCP/handshake failure. The socket bound is setTimeout(2): a link with heavy loss or
         // latency (weak RSSI) cannot complete the SYN/TLS round trips inside it, and the failure
         // shows up here after ~2 s per attempt.
         Serial.printf("[%lu] TG DIAG: TCP/TLS de %s falhou ip=%s (rssi=%d dBm, socket=%lus, handshake=%lus)\n",
                       static_cast<unsigned long>(millis()), TELEGRAM_HOST, resolved.toString().c_str(), static_cast<int>(WiFi.RSSI()),
                       2UL, static_cast<unsigned long>(TLS_HANDSHAKE_TIMEOUT_S));
         client->stop();
         delete client;
         return false;
      }

      tgClient = client;
      tgNewConnections++;
      tgReqReused = false;
      tlsLog("novo cliente");
      return true;
   }

   // Reads one byte, waiting at most until `deadline`. -1 on timeout/disconnect.
   int readByte(uint32_t deadline) {
      while (!tgExpired(deadline)) {
         if (tgClient->available()) {
            const int c = tgClient->read();

            if (c >= 0) {
               if (!tgReqAnyByte) {
                  tgReqAnyByte = true;
                  tgT1 = millis(); // first response byte
               }

               return c;
            }
         } else if (!tgClient->connected()) {
            return -1;
         }

         yield();
      }

      return -1;
   }

   // Reads one CRLF terminated line (CRLF stripped). false on timeout/disconnect.
   bool readLine(uint32_t deadline, String &line) {
      line = "";

      for (;;) {
         const int c = readByte(deadline);

         if (c < 0) {
            return false;
         }

         if (c == '\n') {
            return true;
         }

         if (c != '\r') {
            if (line.length() >= 512) {
               return false; // overlong/malformed header line
            }

            line += static_cast<char>(c);
         }
      }
   }

   // Appends exactly `length` body bytes to `out`. Refuses to grow past TELEGRAM_RESPONSE_BODY_MAX
   // (achado F34): a malformed/oversized body used to be accumulated byte by byte with no ceiling,
   // eating the fragmented heap the TLS handshake needs.
   bool readBodyInto(uint32_t deadline, size_t length, String &out) {
      if (length > (TELEGRAM_RESPONSE_BODY_MAX - out.length())) {
         Serial.printf("[%lu] TG HTTP: corpo acima do teto (%u B); resposta descartada\n", static_cast<unsigned long>(millis()),
                       static_cast<unsigned>(out.length() + length));
         return false;
      }

      for (size_t i = 0; i < length; ++i) {
         const int c = readByte(deadline);

         if (c < 0) {
            return false;
         }

         out += static_cast<char>(c);
      }

      return true;
   }

   // Reads exactly one HTTP/1.1 response (status line + headers + body) from the
   // persistent client. Content-Length and Transfer-Encoding: chunked are
   // honoured and the reader never consumes bytes belonging to the next response,
   // so the connection stays reusable. false on any framing/transport error.
   bool readHttpResponse(uint32_t deadline, String &body, int &status) {
      String line;

      if (!readLine(deadline, line) || line.indexOf("HTTP/") != 0) {
         return false;
      }

      tgT2 = millis(); // status line complete

      status = line.substring(line.indexOf(' ') + 1).toInt();

      bool chunked = false;
      long contentLength = -1;

      // Diagnostic-only: keep-alive relevant headers exactly as the server sent
      // them, so the connection policy can be read from the device itself.
      String connectionHeader;
      String transferEncodingHeader;

      for (;;) {
         if (!readLine(deadline, line)) {
            return false;
         }

         if (line.isEmpty()) {
            break;
         }

         const int colon = line.indexOf(':');

         if (colon <= 0) {
            continue; // malformed header: ignore it
         }

         String name = line.substring(0, colon);
         name.toLowerCase();

         String value = line.substring(colon + 1);
         value.trim();

         if (name == "content-length") {
            contentLength = value.toInt();
         } else if (name == "connection") {
            connectionHeader = value;
         } else if (name == "transfer-encoding") {
            transferEncodingHeader = value;
            value.toLowerCase();

            if (value.indexOf("chunked") >= 0) {
               chunked = true;
            }
         }
      }

      tgT3 = millis(); // headers complete

      // Achado F37: a politica de conexao do servidor passa a ser APLICADA, nao so' registrada.
      String connectionLower = connectionHeader;
      connectionLower.toLowerCase();
      tgRespClose = connectionLower.indexOf("close") >= 0;

      // Diagnostic-only: what the server declared about reusing the connection and
      // about the body framing ("-" means the header was absent).
      Serial.printf("[%lu] TG HDR: connection=\"%s\" content_length=%ld transfer_encoding=\"%s\"\n", static_cast<unsigned long>(millis()),
                    connectionHeader.isEmpty() ? "-" : connectionHeader.c_str(), contentLength,
                    transferEncodingHeader.isEmpty() ? "-" : transferEncodingHeader.c_str());

      body = "";
      body.reserve(1024);

      if (chunked) {
         for (;;) {
            if (!readLine(deadline, line)) {
               return false;
            }

            const int semi = line.indexOf(';');

            if (semi >= 0) {
               line = line.substring(0, semi); // drop the chunk extension
            }

            line.trim();

            const long size = strtol(line.c_str(), nullptr, 16);

            if (size < 0) {
               return false;
            }

            if (size == 0) {
               // Consume the trailers up to the closing empty line.
               for (;;) {
                  if (!readLine(deadline, line)) {
                     return false;
                  }

                  if (line.isEmpty()) {
                     break;
                  }
               }

               break;
            }

            if (!readBodyInto(deadline, static_cast<size_t>(size), body)) {
               return false;
            }

            // Each chunk's data is followed by its own CRLF.
            if (!readLine(deadline, line) || !line.isEmpty()) {
               return false;
            }
         }

         return true;
      }

      if (contentLength < 0) {
         return false; // no length and no chunking: cannot frame a keep-alive reply
      }

      return readBodyInto(deadline, static_cast<size_t>(contentLength), body);
   }

   // Diagnostic-only: what Telegram actually answered. Prints the parsed
   // api ok / error_code / description, a bounded body snippet, or a compact
   // line for large replies (getUpdates). Never prints the token or the URL.
   void httpResponseLog(const char *method, const String &response, int http, uint32_t start) {
      const uint32_t dur = elapsedMs(start);

      // getUpdates replies can be large; keep them to a compact line only.
      if (String(method) == "getUpdates") {
         Serial.printf("[%lu] TG HTTP: %s transporte=OK http=%d duracao=%lums\n", static_cast<unsigned long>(millis()), method, http,
                       static_cast<unsigned long>(dur));
         return;
      }

      if (response.isEmpty()) {
         Serial.printf("[%lu] TG HTTP: %s transporte=OK http=%d body=<vazio> duracao=%lums\n", static_cast<unsigned long>(millis()), method, http,
                       static_cast<unsigned long>(dur));
         return;
      }

      const int jsonStart = response.indexOf("{\"ok\"");

      if (jsonStart < 0) {
         Serial.printf("[%lu] TG HTTP: %s transporte=OK http=%d api_ok=? body=\"%s\" duracao=%lums\n", static_cast<unsigned long>(millis()), method, http,
                       diagBody(response).c_str(), static_cast<unsigned long>(dur));
         return;
      }

      DynamicJsonDocument doc(2048);

      const DeserializationError err = deserializeJson(doc, response.substring(jsonStart));

      if (err) {
         Serial.printf("[%lu] TG HTTP: %s http=%d api_ok=? json_erro=%s body=\"%s\" duracao=%lums\n", static_cast<unsigned long>(millis()), method, http, err.c_str(),
                       diagBody(response).c_str(), static_cast<unsigned long>(dur));
         return;
      }

      const bool apiOk = doc["ok"] | false;

      if (apiOk) {
         Serial.printf("[%lu] TG HTTP: %s transporte=OK http=%d api_ok=1 duracao=%lums\n", static_cast<unsigned long>(millis()), method, http,
                       static_cast<unsigned long>(dur));
         return;
      }

      const int errCode = doc["error_code"] | 0;
      String desc = doc["description"] | "";

      desc.replace("\r", " ");
      desc.replace("\n", " ");

      Serial.printf("[%lu] TG HTTP: %s transporte=OK http=%d api_ok=0 error_code=%d description=\"%s\" duracao=%lums\n", static_cast<unsigned long>(millis()), method,
                    http, errCode, desc.substring(0, TG_DIAG_DESC_MAX).c_str(), static_cast<unsigned long>(dur));
   }

   // A deletion Telegram will never accept, no matter how many times it is retried.
   //
   // The Bot API refuses to delete a message older than 48 hours and, for a bot that is not
   // an administrator with can_delete_messages, any message it did not send itself. Both
   // answers (400 "message can't be deleted", 403 "not enough rights") are permanent for
   // that message id, so the id has to be dropped instead of blocking the sequence.
   bool deleteRefusedForever(int errorCode, const String &description) {
      if (errorCode == 403) {
         return true; // not enough rights / bot is not a member of the chat
      }

      if (errorCode != 400) {
         return false; // 429, 5xx and transport problems are transient
      }

      return description.indexOf("message can't be deleted") >= 0 ||
             description.indexOf("message cannot be deleted") >= 0 ||
             description.indexOf("not enough rights") >= 0 ||
             description.indexOf("message_id_invalid") >= 0;
   }

   // Errors that can never succeed by retrying: a wrong token, a chat the bot cannot write to,
   // an invalid/foreign sticker id, a webhook conflicting with getUpdates(). Transport
   // failures and 429/5xx are NOT here: those are transient by definition.
   bool apiErrorIsFatal(int errorCode, const String &description) {
      if (errorCode == 401 || errorCode == 409) { // bad token / webhook set on the bot
         return true;
      }

      if (errorCode == 403) { // kicked, blocked or not enough rights to send
         return true;
      }

      if (errorCode != 400) {
         return false;
      }

      return description.indexOf("chat not found") >= 0 ||
             description.indexOf("wrong file identifier") >= 0 ||
             description.indexOf("message text is empty") >= 0 ||
             description.indexOf("message is too long") >= 0 ||
             description.indexOf("chat_id is empty") >= 0;
   }
} // namespace

bool Telegram::begin(int64_t restoredUpdateOffset) {
   lastPoll_ = 0;
   pollDelayMs_ = TELEGRAM_GETUPDATES_INTERVAL_MS;
   updateOffset_ = restoredUpdateOffset;
   // With a restored offset there is no stale backlog to skip: the first poll must ask
   // for offset = updateOffset_. Otherwise Telegram returns the last update (the very
   // /reboot that restarted the device) and the command would loop forever.
   firstPoll_ = (updateOffset_ == 0);
   alignOnlyPoll_ = false;
   restoredOffset_ = (updateOffset_ > 0) ? updateOffset_ : 0;
   realignArmed_ = (restoredOffset_ > 0);
   rebootRequested_ = false;
   otaRequested_ = false;
   otaForceRequested_ = false;
   otaForceConfirmRequested_ = false;
   helpRequested_ = false;
   statusRequested_ = false;
   // Achado F41: um reboot desarma o latch de fallback e apaga a recusa pendente (RAM only).
   adminBroken_ = false;
   mainRefusalPending_ = false;
   return true;
}

void Telegram::closeConnection() {
   dropTgConnection();
}

// Diagnostic counters for the periodic DIAG line.
uint32_t Telegram::reuseAttempts() const {
   return tgReuseAttempts;
}

uint32_t Telegram::reuseSuccess() const {
   return tgReuseSuccess;
}

uint32_t Telegram::reuseStalls() const {
   return tgReuseStalls;
}

uint32_t Telegram::newConnections() const {
   return tgNewConnections;
}

int Telegram::lastErrorCode() const {
   return lastErrorCode_;
}

bool Telegram::lastErrorFatal() const {
   return lastErrorFatal_;
}

uint16_t Telegram::lastRetryAfterSeconds() const {
   return lastRetryAfterSeconds_;
}

void Telegram::noteApiResult(int errorCode, const String &description, uint16_t retryAfterSeconds) {
   lastErrorCode_ = errorCode;
   lastErrorFatal_ = (errorCode != 0) && apiErrorIsFatal(errorCode, description);
   lastRetryAfterSeconds_ = retryAfterSeconds;
   // Achado F41: a classificacao de "destino fatal" precisa da DESCRICAO (403 e' destino; 400 so'
   // com "chat not found"/"chat_id is empty"), que noteApiResult nao guarda. A descricao fica no
   // ultimo erro registrado para noteDestFailure() decidir - apenas o codigo e a descricao do
   // ULTIMO erro da API, nunca texto de mensagem do utilizador.
   lastErrorDescription_ = description;
}

// --- Achado F41: roteamento principal/ADMIN (um bot, dois chats) ------------------------------

long long Telegram::mainChatId() const {
   // Placeholder/vazio = invalido (credentials.h); o parse estrito devolve 0 para o resto do lixo.
   if (telegramCredentialsPending()) {
      return 0;
   }

   return tgChatIdFromText(ACTIVE_TELEGRAM_CHAT_ID);
}

long long Telegram::adminChatId() const {
   // Sem token valido nao ha' bot: um ADMIN "valido" nao significa nada. O placeholder/vazio do
   // ADMIN tambem invalida (modo legado), mesmo com o principal correcto.
   if (hasPlaceholderPrefix(ACTIVE_TELEGRAM_BOT_TOKEN) || ACTIVE_TELEGRAM_BOT_TOKEN[0] == '\0' ||
       hasPlaceholderPrefix(ACTIVE_TELEGRAM_ADMIN_CHAT_ID) || ACTIVE_TELEGRAM_ADMIN_CHAT_ID[0] == '\0') {
      return 0;
   }

   return tgChatIdFromText(ACTIVE_TELEGRAM_ADMIN_CHAT_ID);
}

bool Telegram::adminSplitActive() const {
   return tgAdminSplitConfigured(mainChatId(), adminChatId());
}

bool Telegram::effectiveDestIsAdmin() const {
   return adminSplitActive() && !adminBroken_;
}

const char *tgDestNameForLog(Telegram::TgDest dest) {
   switch (dest) {
      case Telegram::TgDest::Admin:
         return "admin";
      case Telegram::TgDest::AdminEffective:
         return "admin-efetivo";
      case Telegram::TgDest::Main:
      default:
         return "principal";
   }
}

const char *Telegram::resolveChatId(TgDest dest) {
   switch (dest) {
      case TgDest::Admin:
         return ACTIVE_TELEGRAM_ADMIN_CHAT_ID;

      case TgDest::AdminEffective:
         if (adminSplitActive() && !adminBroken_) {
            return ACTIVE_TELEGRAM_ADMIN_CHAT_ID;
         }

         if (adminSplitActive() && adminBroken_) {
            Serial.printf("[%lu] TG: destino admin-efetivo desviado para o chat PRINCIPAL (fallback F41: ADMIN falhou neste boot)\n",
                          static_cast<unsigned long>(millis()));
         }

         return ACTIVE_TELEGRAM_CHAT_ID;

      case TgDest::Main:
      default:
         return ACTIVE_TELEGRAM_CHAT_ID;
   }
}

void Telegram::noteDestFailure(TgDest requestedDest) {
   // So' um envio PARA O ADMIN (literal ou efectivo) pode armar o latch, e so' com erro fatal de
   // DESTINO. No modo legado (ADMIN == principal) nao ha' latch: o "ADMIN" e' o proprio principal.
   if (adminBroken_ || !adminSplitActive()) {
      return;
   }

   if (requestedDest != TgDest::Admin && requestedDest != TgDest::AdminEffective) {
      return;
   }

   if (!tgErrorIsAdminDestinationFatal(lastErrorCode_, lastErrorDescription_.c_str())) {
      return;
   }

   adminBroken_ = true;

   Serial.printf("[%lu] TG: ADMIN INACESSIVEL neste boot (error_code=%d); principal aceita comandos e recebe boot/respostas ate' reiniciar (achado F41)\n",
                 static_cast<unsigned long>(millis()), lastErrorCode_);
}

bool Telegram::consumeMainRefusal() {
   if (!mainRefusalPending_) {
      return false;
   }

   mainRefusalPending_ = false;
   return true;
}

String Telegram::urlEncode(const String &value) {
   String encoded;
   encoded.reserve(value.length() * 3);

   const char *hex = "0123456789ABCDEF";

   for (size_t i = 0; i < value.length(); ++i) {
      const uint8_t c = static_cast<uint8_t>(value[i]);

      if ((c >= 'a' && c <= 'z') ||
          (c >= 'A' && c <= 'Z') ||
          (c >= '0' && c <= '9') ||
          c == '-' || c == '_' || c == '.' || c == '~') {
         encoded += static_cast<char>(c);
      } else {
         encoded += '%';
         encoded += hex[(c >> 4) & 0x0F];
         encoded += hex[c & 0x0F];
      }
   }

   return encoded;
}

TgTransport Telegram::request(
   const String &method,
   const String &query,
   String &response,
   bool allowReuse) {

   const uint32_t httpStart = millis();

   // Per-request verdict: reset before anything is sent, so a call that never reaches the API
   // is never mistaken for a permanent failure (transport problems stay transient).
   lastErrorCode_ = 0;
   lastErrorFatal_ = false;
   lastRetryAfterSeconds_ = 0;
   // Conservador ate' o fim do pedido: enquanto nada foi escrito, nada foi executado.
   lastTransport_ = TgTransport::NotSent;

   Serial.printf("[%lu] TG HTTP: %s inicio\n", static_cast<unsigned long>(httpStart), method.c_str());

   heapLog(method.c_str(), "pre-new");

   // getUpdates() deliberately never reuses the persistent connection.
   // Any connection left over from a previous operation is closed here, so the
   // ensureConnection() below always opens a fresh TLS connection.
   if (!allowReuse) {
      Serial.printf("[%lu] TG TLS: %s sem reuse\n", static_cast<unsigned long>(millis()), method.c_str());

      dropTgConnection();
   }

   // Per-request instrumentation state.
   tgReqAnyByte = false;
   tgReqWriteOk = false;
   tgRespClose = false;

   if (WiFi.status() != WL_CONNECTED) {
      dropTgConnection();
      lastConnectMs_ = 0; // nenhuma conexao foi tentada (nao e' DNS/rota mortos: nao ha nem link)
      httpLog(method.c_str(), false, 0, httpStart);
      httpTransportLog(method.c_str(), "NO_WIFI", httpStart);
      tgLastReqEndMs = millis();
      lastRequestMs_ = elapsedMs(httpStart);
      return TgTransport::NotSent; // nada saiu: a retentativa e' livre
   }

   // Achado F17: a fase de conexao (DNS em hostByName() + handshake TLS) e' o unico sinal de DNS/rota
   // mortos. Medida em separado da duracao total porque as politicas de espacamento decidem por ela.
   const uint32_t connectStart = millis();

   if (!ensureConnection()) {
      lastConnectMs_ = elapsedMs(connectStart);
      heapLog(method.c_str(), "pos-connect-fail");
      httpLog(method.c_str(), false, 0, httpStart);
      httpTransportLog(method.c_str(), "CONNECT_FAIL", httpStart);
      tgLastReqEndMs = millis();
      lastRequestMs_ = elapsedMs(httpStart);
      return TgTransport::NotSent; // sem conexao a requisicao nem chegou a existir
   }

   lastConnectMs_ = elapsedMs(connectStart);

   heapLog(method.c_str(), "pre-connect");

   // A REUSED connection is never used sooner than
   // TELEGRAM_REUSE_MIN_GAP_MS after the previous request ended. Opening a new
   // connection is not delayed. The wait is logged only when it really happens.
   if (tgReqReused) {
      const uint32_t sinceEnd = static_cast<uint32_t>(millis() - tgLastReqEndMs);

      if (sinceEnd < TELEGRAM_REUSE_MIN_GAP_MS) {
         const uint32_t waitMs = TELEGRAM_REUSE_MIN_GAP_MS - sinceEnd;

         Serial.printf("[%lu] TG TLS: reuse aguardou %lums\n", static_cast<unsigned long>(millis()), static_cast<unsigned long>(waitMs));

         delay(waitMs);
      }
   }

   const String path =
      "/bot" + String(ACTIVE_TELEGRAM_BOT_TOKEN) +
      "/" + method +
      (query.isEmpty() ? "" : "?" + query);

   const String header =
      String("GET ") + path + " HTTP/1.1\r\n"
      "Host: " + TELEGRAM_HOST + "\r\n"
      "Connection: keep-alive\r\n\r\n";

   const size_t written = tgClient->print(header);

   // T0 = instant the request write returned. Every phase
   // timestamp of this read is compared against it.
   tgT0 = millis();
   tgT1 = 0;
   tgT2 = 0;
   tgT3 = 0;
   tgT4 = 0;

   // The write counts as normal only when the whole request was
   // accepted by the TLS layer (identical bytes, just measured).
   tgReqWriteOk = (written == header.length());

   // Diagnostic-only: what the TLS layer accepted and what the socket reports
   // immediately after the request was written. Observing only.
   Serial.printf("[%lu] TG DIAG: %s write_ret=%u avail=%d connected=%d\n", static_cast<unsigned long>(millis()), method.c_str(),
                 static_cast<unsigned>(written), tgClient->available(), tgClient->connected() ? 1 : 0);

   // Achado F34: escrita PARCIAL nao e' ambigua e nao tem resposta a esperar. Antes o fluxo entrava na
   // leitura e bloqueava o deadline inteiro por uma resposta que nunca viria, com a aquisicao cega nesse
   // intervalo (6 s por tentativa). O socket esta' quebrado por definicao e o HTTP/1.1 nao executa uma
   // requisicao incompleta: descarta a conexao e devolve NotSent (a retentativa e' livre).
   if (!tgReqWriteOk) {
      Serial.printf("[%lu] TG DIAG: %s escrita parcial (%u de %u B); pedido abortado sem esperar resposta\n",
                    static_cast<unsigned long>(millis()), method.c_str(), static_cast<unsigned>(written),
                    static_cast<unsigned>(header.length()));
      dropTgConnection();
      heapLog(method.c_str(), "pos-escrita-parcial");
      httpLog(method.c_str(), false, 0, httpStart);
      httpTransportLog(method.c_str(), "ESCRITA_PARCIAL", httpStart);
      tgLastReqEndMs = millis();
      lastRequestMs_ = elapsedMs(httpStart);
      return TgTransport::NotSent;
   }

   const uint32_t deadline = millis() + TELEGRAM_RESPONSE_TIMEOUT_MS;

   int status = 0;

   const bool framed = readHttpResponse(deadline, response, status);

   const uint32_t tReadDone = millis();

   if (framed) {
      tgT4 = tReadDone; // body complete
   }

   // Achado F34: veredito de TRANSPORTE explicito. Escrita integral sem resposta = Ambiguous (o Telegram
   // pode ter executado); sem escrita integral = NotSent.
   const TgTransport verdict = classifyTgRequest(written, header.length(), framed);
   lastTransport_ = verdict;

   // One line carrying every phase, relative to T0, printed
   // for both outcomes, so a reply that arrives late is separated from a reply that
   // never arrives. Nothing about the request flow changes.
   char phFirst[16];
   char phStatus[16];
   char phHeaders[16];
   char phBody[16];

   tgPhaseText(phFirst, sizeof(phFirst), tgT1, tgT0);
   tgPhaseText(phStatus, sizeof(phStatus), tgT2, tgT0);
   tgPhaseText(phHeaders, sizeof(phHeaders), tgT3, tgT0);
   tgPhaseText(phBody, sizeof(phBody), tgT4, tgT0);

   // Diagnostic-only: the TLS error is read here, before any dropTgConnection() below destroys the
   // client that holds it. Platform delta: the ESP8266 BearSSL accessor is getLastSSLError(); the ESP32
   // core exposes lastError() with the same meaning.
   //
   // ATENCAO (12/12/2026): o `lastError()` do core devolve o retorno de `start_ssl_client()`, que em
   // conexao BEM-SUCEDIDA e' o DESCRITOR do socket (48/49 nesta placa) e em falha e' um codigo mbedTLS
   // negativo. Imprimir o descritor como `ssl_code=48` fazia parecer erro de TLS em toda requisicao OK;
   // agora so' o valor negativo (erro de verdade) aparece como numero.
   char sslErr[160] = {0};
   const int sslCode = tgClient->lastError(sslErr, sizeof(sslErr));

   char sslField[24];

   if (sslCode < 0) {
      snprintf(sslField, sizeof(sslField), "ssl_code=%d", sslCode);
   } else {
      snprintf(sslField, sizeof(sslField), "ssl_code=ok");
   }

   Serial.printf("[%lu] TG HTTP: %s write_ret=%u first_byte=%s status_line=%s headers=%s body=%s since_t0=%lums timeout=%lums duracao=%lums "
                 "avail=%d connected=%d %s rssi=%d result=%s transporte=%s\n",
                 static_cast<unsigned long>(millis()), method.c_str(), static_cast<unsigned>(written), phFirst, phStatus, phHeaders, phBody,
                 static_cast<unsigned long>(tReadDone - tgT0), static_cast<unsigned long>(TELEGRAM_RESPONSE_TIMEOUT_MS),
                 static_cast<unsigned long>(elapsedMs(httpStart)), tgClient->available(), tgClient->connected() ? 1 : 0, sslField, WiFi.RSSI(),
                 framed ? "OK" : (tgReqAnyByte ? "PARTIAL_TIMEOUT" : "NO_DATA_TIMEOUT"), tgTransportName(verdict));

   if (!framed) {
      Serial.printf("[%lu] TG DIAG: %s read_fail %s ssl=%s\n", static_cast<unsigned long>(millis()), method.c_str(), sslField, sslErr);

      // stall = reused connection + normal write + zero response bytes
      // + NO_DATA_TIMEOUT. Failures on a new connection, or failures that received
      // at least one byte, are not counted.
      if (tgReqReused && tgReqWriteOk && !tgReqAnyByte) {
         tgReuseStalls++;
      }

      // Ambiguo e' um caso DIFERENTE de falha: a acao pode ter sido executada. O registro e' explicito
      // para que a duplicata (se acontecer) nunca apareca como surpresa no chat (achado F34).
      if (verdict == TgTransport::Ambiguous) {
         Serial.printf("[%lu] TG DIAG: %s resultado AMBIGUO - a requisicao saiu e a resposta se perdeu; a acao pode ter sido executada\n",
                       static_cast<unsigned long>(millis()), method.c_str());
      }

      // The reply could not be framed, so the connection state is unknown: drop
      // it and let the existing retry behaviour take over.
      dropTgConnection();
      heapLog(method.c_str(), "pos-close-nodata");
      httpLog(method.c_str(), false, 0, httpStart);
      httpTransportLog(method.c_str(), verdict == TgTransport::Ambiguous ? "AMBIGUO" : "NO_DATA_TIMEOUT", httpStart);
      tgLastReqEndMs = millis();
      lastRequestMs_ = elapsedMs(httpStart);
      return verdict;
   }

   // A reused request that produced a framed HTTP response counts as a
   // successful reuse, independently of the API level ok flag.
   if (tgReqReused) {
      tgReuseSuccess++;
   }

   // `response` now holds the body only, and the CALLEE parses the Telegram verdict from it.
   // A body that merely CONTAINS {"ok" (including {"ok":false,...} at HTTP 200) is NOT a
   // success: the value returned here is only "a well-formed HTTP reply arrived". The previous
   // form (indexOf("{\"ok\"") >= 0) marked every API error as ok=true, which masked real
   // failures behind an HTTP 200.
   const bool apiOk = response.indexOf("\"ok\":true") >= 0;

   httpLog(method.c_str(), apiOk, status, httpStart);
   httpResponseLog(method.c_str(), response, status, httpStart);

   heapLog(method.c_str(), "pos-resposta");

   tgLastReqEndMs = millis();
   lastRequestMs_ = elapsedMs(httpStart);

   // Uma conexao aberta para getUpdates() nao fica para o proximo pedido; os demais metodos mantem a
   // conexao persistente - EXCETO quando o servidor declarou `Connection: close` (achado F37). Reusar um
   // socket que o peer anunciou como fechado custava um NO_DATA_TIMEOUT de 8 s no pedido seguinte.
   if (!allowReuse || tgRespClose) {
      dropTgConnection();
   }

   return verdict;
}

TgTransport Telegram::lastTransport() const {
   return lastTransport_;
}

bool Telegram::sendText(const String &message, TgDest dest) {
   return sendMessageInternal(message, nullptr, false, dest);
}

bool Telegram::sendText(const String &message, int32_t &messageId, TgDest dest) {
   return sendMessageInternal(message, &messageId, false, dest);
}

bool Telegram::sendText(const String &message, int32_t &messageId, bool disableNotification, TgDest dest) {
   return sendMessageInternal(message, &messageId, disableNotification, dest);
}

bool Telegram::sendMessageInternal(const String &message, int32_t *outId, bool disableNotification, TgDest dest) {
   if (outId != nullptr) {
      *outId = 0;
   }

   String response;

   const char *chatId = resolveChatId(dest);

   String query =
      "chat_id=" + urlEncode(chatId) +
      "&text=" + urlEncode(message) +
      "&parse_mode=HTML";

   // The LED state line is posted silently so it never rings the group.
   if (disableNotification) {
      query += "&disable_notification=true";
   }

   // Achado F34: este pedido MUDA o chat (cria uma mensagem) e nao tem chave de idempotencia na Bot API.
   // Por isso ele usa uma conexao TLS NOVA (allowReuse=false): o handshake concluido prova que o peer
   // esta' vivo imediatamente antes do envio, e some a classe de falha medida em 09/12/2026 19:31 (socket
   // keep-alive morto + escrita aceita pelo TLS + zero bytes de resposta = Ambiguous, com a mensagem
   // criada e o message_id perdido). Custo: ~1 s de handshake por envio.
   if (request("sendMessage", query, response, false) != TgTransport::Confirmed) {
      return false;
   }

   DynamicJsonDocument doc(2048);

   if (deserializeJson(doc, response.substring(response.indexOf("{\"ok\"")))) {
      return false;
   }

   if (!(doc["ok"] | false)) {
      noteApiResult(doc["error_code"] | 0, doc["description"] | "", doc["parameters"]["retry_after"] | 0);
      noteDestFailure(dest);
      return false;
   }

   if (outId != nullptr) {
      *outId = doc["result"]["message_id"] | 0;

      // Diagnostic-only: the exact chat the message went to and the id that will later be
      // deleted (chat_id is not the token).
      Serial.printf("[%lu] TG: sendMessage destino=%s chat_id=%s result.message_id=%ld silent=%d\n", static_cast<unsigned long>(millis()),
                    tgDestNameForLog(dest), chatId, static_cast<long>(*outId), disableNotification ? 1 : 0);
   }

   return true;
}

bool Telegram::sendSticker(const String &stickerId, int32_t &messageId, TgDest dest) {
   uint32_t dateEpoch = 0;
   return sendSticker(stickerId, messageId, dateEpoch, dest);
}

bool Telegram::sendSticker(const String &stickerId, int32_t &messageId, uint32_t &dateEpoch, TgDest dest) {
   messageId = 0;
   dateEpoch = 0;

   String response;

   const char *chatId = resolveChatId(dest);

   const String query =
      "chat_id=" + urlEncode(chatId) +
      "&sticker=" + urlEncode(stickerId);

   // Mesma regra do sendMessage() (achado F34): envio de sticker em conexao nova, por ser uma acao que
   // nao pode ser repetida sem consequencia (duplicaria o sticker no chat).
   if (request("sendSticker", query, response, false) != TgTransport::Confirmed) {
      return false;
   }

   DynamicJsonDocument doc(2048);

   if (deserializeJson(doc, response.substring(response.indexOf("{\"ok\"")))) {
      return false;
   }

   if (!(doc["ok"] | false)) {
      noteApiResult(doc["error_code"] | 0, doc["description"] | "", doc["parameters"]["retry_after"] | 0);
      noteDestFailure(dest);
      return false;
   }

   messageId = doc["result"]["message_id"] | 0;
   // The API-confirmed send instant (Unix seconds); 0 when the reply carried no date.
   dateEpoch = doc["result"]["date"] | 0;

   // Diagnostic-only: the exact chat the sticker went to and the id that feeds
   // lastFallStickerId / lastReturnStickerId in TelegramNotifier (chat_id is not the token).
   Serial.printf("[%lu] TG: sendSticker destino=%s chat_id=%s result.message_id=%ld date=%lu\n", static_cast<unsigned long>(millis()),
                 tgDestNameForLog(dest), chatId, static_cast<long>(messageId), static_cast<unsigned long>(dateEpoch));

   return messageId > 0;
}

Telegram::EditResult Telegram::editMessageText(int32_t messageId, const String &text, TgDest dest) {
   if (messageId <= 0) {
      // Diagnostic-only: the id handed to the API was not usable, so nothing can be edited.
      Serial.printf("[%lu] TG: editMessageText id_invalido=%ld\n", static_cast<unsigned long>(millis()), static_cast<long>(messageId));
      return EditResult::Gone;
   }

   String response;

   const char *chatId = resolveChatId(dest);

   const String query =
      "chat_id=" + urlEncode(chatId) +
      "&message_id=" + String(messageId) +
      "&text=" + urlEncode(text) +
      "&parse_mode=HTML";

   // Diagnostic-only: the exact target of this edit (chat_id is not the token).
   Serial.printf("[%lu] TG: editMessageText envio message_id=%ld\n", static_cast<unsigned long>(millis()), static_cast<long>(messageId));

   // Conexao nova (achado F34): um pedido que MUDA o chat usa uma conexao TLS recem-aberta, para o
   // handshake concluido provar que o peer esta' vivo imediatamente antes do envio. O veredito de
   // transporte precisa ser honesto: Ambiguous aqui continua sendo falha transitoria (o retry da edicao
   // e' seguro), nunca "mensagem perdida". A edicao e' usada apenas pela reducao dos 36 h (o texto
   // simplificado); a faixa de LEDs publica uma mensagem NOVA por transicao desde 11/12/2026.
   if (request("editMessageText", query, response, false) != TgTransport::Confirmed) {
      Serial.printf("[%lu] TG: editMessageText transporte_falhou id=%ld transporte=%s\n", static_cast<unsigned long>(millis()),
                    static_cast<long>(messageId), tgTransportName(lastTransport_));
      return EditResult::Failed;
   }

   DynamicJsonDocument doc(2048);

   if (deserializeJson(doc, response.substring(response.indexOf("{\"ok\"")))) {
      Serial.printf("[%lu] TG: editMessageText json_nao_parseavel id=%ld\n", static_cast<unsigned long>(millis()), static_cast<long>(messageId));
      return EditResult::Failed;
   }

   const bool apiOk = doc["ok"] | false;
   const int errorCode = doc["error_code"] | 0;
   const String description = doc["description"] | "";

   Serial.printf("[%lu] TG: editMessageText resposta ok=%d error_code=%d description=\"%s\" id=%ld\n", static_cast<unsigned long>(millis()),
                 apiOk ? 1 : 0, errorCode, description.c_str(), static_cast<long>(messageId));

   noteApiResult(errorCode, description, doc["parameters"]["retry_after"] | 0);

   if (apiOk) {
      return EditResult::Edited;
   }

   noteDestFailure(dest);

   // Telegram answers this when the text already IS the substitute: the goal is met.
   if (errorCode == 400 && description.indexOf("message is not modified") >= 0) {
      Serial.printf("[%lu] TG: editMessageText ja_editada id=%ld\n", static_cast<unsigned long>(millis()), static_cast<long>(messageId));
      return EditResult::AlreadyText;
   }

   // The target message no longer exists: there is nothing to edit.
   if (errorCode == 400 && description.indexOf("message to edit not found") >= 0) {
      Serial.printf("[%lu] TG: editMessageText ja_inexistente id=%ld\n", static_cast<unsigned long>(millis()), static_cast<long>(messageId));
      return EditResult::Gone;
   }

   // Recusas PERMANENTES desta edicao (achado F29): nenhum retry as resolve, e enquanto o job ficasse na
   // cabeca da fila de edicoes ele seria tentado a cada 15 min para sempre. Sao reportadas como Gone
   // ("nada a editar"), o que faz o job sair da fila; o texto original permanece no chat.
   //   403 - bot sem direito de editar a mensagem (ou removido do chat);
   //   400 "message can't be edited" - mensagem antiga demais ou de tipo nao editavel;
   //   400 "message_id_invalid" - id inutilizavel para edicao;
   //   400 "message is too long" / "message text is empty" - o substituto nunca sera aceito.
   // Erros de CONFIGURACAO (401 token invalido, 409 webhook) continuam Failed: corrigir a credencial volta
   // a funcionar e nao faz sentido perder o job por isso.
   if (errorCode == 403) {
      Serial.printf("[%lu] TG: editMessageText impossivel (sem direito) id=%ld; edicao descartada\n", static_cast<unsigned long>(millis()),
                    static_cast<long>(messageId));
      return EditResult::Gone;
   }

   if (errorCode == 400 && (description.indexOf("message can't be edited") >= 0 || description.indexOf("message can not be edited") >= 0 ||
                            description.indexOf("message_id_invalid") >= 0 || description.indexOf("message is too long") >= 0 ||
                            description.indexOf("message text is empty") >= 0)) {
      Serial.printf("[%lu] TG: editMessageText impossivel id=%ld description=\"%s\"; edicao descartada\n", static_cast<unsigned long>(millis()),
                    static_cast<long>(messageId), description.c_str());
      return EditResult::Gone;
   }

   return EditResult::Failed;
}

Telegram::DeleteResult Telegram::deleteMessage(int32_t messageId, TgDest dest) {
   if (messageId <= 0) {
      // Diagnostic-only: the id handed to the API was not usable. Retrying an unusable id
      // can never succeed, so it is reported as permanent (the caller drops it).
      Serial.printf("[%lu] TG: deleteMessage id_invalido=%ld\n", static_cast<unsigned long>(millis()), static_cast<long>(messageId));
      return DeleteResult::Impossible;
   }

   String response;

   const char *chatId = resolveChatId(dest);

   const String query =
      "chat_id=" + urlEncode(chatId) +
      "&message_id=" + String(messageId);

   // Diagnostic-only: the exact target of this deletion (chat_id is not the token).
   Serial.printf("[%lu] TG: deleteMessage envio destino=%s chat_id=%s message_id=%ld\n", static_cast<unsigned long>(millis()),
                 tgDestNameForLog(dest), chatId, static_cast<long>(messageId));

   // Conexao nova (achado F34). A exclusao e' idempotente na pratica (repeti-la devolve "message to delete
   // not found", que o chamador conta como sucesso), mas a conexao nova evita o Ambiguous que deixava o id
   // pendente por minutos.
   if (request("deleteMessage", query, response, false) != TgTransport::Confirmed) {
      Serial.printf("[%lu] TG: deleteMessage transporte_falhou id=%ld transporte=%s\n", static_cast<unsigned long>(millis()),
                    static_cast<long>(messageId), tgTransportName(lastTransport_));
      return DeleteResult::Failed;
   }

   DynamicJsonDocument doc(1024);

   if (deserializeJson(doc, response.substring(response.indexOf("{\"ok\"")))) {
      // Diagnostic-only: the reply body was not parseable JSON.
      Serial.printf("[%lu] TG: deleteMessage json_nao_parseavel id=%ld body=\"%s\"\n", static_cast<unsigned long>(millis()), static_cast<long>(messageId),
                    diagBody(response).c_str());
      return DeleteResult::Failed;
   }

   const bool apiOk = doc["ok"] | false;
   const int errorCode = doc["error_code"] | 0;
   const String description = doc["description"] | "";

   // Diagnostic-only: the parsed API verdict for this deletion.
   Serial.printf("[%lu] TG: deleteMessage resposta ok=%d error_code=%d description=\"%s\" id=%ld\n", static_cast<unsigned long>(millis()), apiOk ? 1 : 0,
                 errorCode, description.c_str(), static_cast<long>(messageId));

   noteApiResult(errorCode, description, doc["parameters"]["retry_after"] | 0);

   noteDestFailure(dest);

   if (apiOk) {
      // Telegram answers {"ok":true,"result":true} for a real deletion. Requiring the boolean
      // result rejects a foreign/replayed body that merely carries "ok":true (for example a
      // stale sendMessage reply read on a reused connection), which would otherwise be counted
      // as a deletion that never happened - exactly what let duplicates accumulate.
      const bool deleted = doc["result"] | false;

      if (!deleted) {
         Serial.printf("[%lu] TG: deleteMessage ok_sem_result id=%ld (a exclusao NAO foi confirmada)\n", static_cast<unsigned long>(millis()),
                       static_cast<long>(messageId));
      }

      return deleted ? DeleteResult::Deleted : DeleteResult::Failed;
   }

   // Telegram answers this specific error when the target message no longer exists: the
   // deletion is already satisfied, so it counts as a logical success and
   // TelegramNotifier::stepDelOld() clears the stored id and advances phase exactly as after
   // a confirmed deletion.
   if (errorCode == 400 && description.indexOf("message to delete not found") >= 0) {
      // Logged distinctly: hitting this repeatedly means the stored id does not match a live
      // message, which must be investigated (it is NOT a normal success path).
      Serial.printf("[%lu] TG: deleteMessage ja_inexistente id=%ld\n", static_cast<unsigned long>(millis()), static_cast<long>(messageId));
      return DeleteResult::NotFound;
   }

   // The message is older than 48 h, or the bot has no right to delete it. No retry can
   // change that: the caller drops the id and the sequence continues. The old bubble stays
   // in the chat (logged here so the cause is never silent).
   if (deleteRefusedForever(errorCode, description)) {
      Serial.printf("[%lu] TG: deleteMessage impossivel error_code=%d id=%ld description=\"%s\" (idade > 48h ou bot sem direito de apagar)\n",
                    static_cast<unsigned long>(millis()), errorCode, static_cast<long>(messageId), description.c_str());
      return DeleteResult::Impossible;
   }

   return DeleteResult::Failed;
}

bool Telegram::processUpdates(const String &response) {
   // Diagnostic-only: instant this poll started and the offset BEFORE processing, so a frozen
   // offset is visible in a single line.
   const uint32_t diagStart = millis();
   const int64_t offsetBefore = updateOffset_;

   const int jsonStart = response.indexOf("{\"ok\"");

   if (jsonStart < 0) {
      // Diagnostic-only: the reply carried no Telegram API object at all.
      Serial.printf("[%lu] TG UPD JSON parse=NO_OBJECT bytes=%u\n", static_cast<unsigned long>(millis()), static_cast<unsigned>(response.length()));
      return false;
   }

   // Keep ONLY the fields the processing reads (see tg_updates.h). Everything else Telegram sends
   // (from, date, entities, reply_to_message, ...) is dropped by the parser, so the document below
   // is a fraction of the old 8192 and fits the small contiguous block available while polling.
   StaticJsonDocument<TG_UPD_FILTER_CAPACITY> filter;
   buildGetUpdatesFilter(filter.to<JsonObject>());
   const bool filterOverflow = filter.overflowed();

   DynamicJsonDocument doc(TG_UPD_DOC_CAPACITY);

   const DeserializationError jsonErr = deserializeJson(doc, response.substring(jsonStart), DeserializationOption::Filter(filter));

   if (jsonErr) {
      // Diagnostic-only: capacity, overflow flag and the parser error are reported explicitly, so
      // a heap/allocation failure ("NoMemory") is told apart from a malformed body
      // ("InvalidInput"/"IncompleteInput"). The body itself is NEVER printed.
      Serial.printf("[%lu] TG UPD JSON doc_capacity=%u filter_capacity=%u overflow=%d filter_overflow=%d parse=FAIL err=%s\n",
                    static_cast<unsigned long>(millis()), static_cast<unsigned>(doc.capacity()), static_cast<unsigned>(filter.capacity()),
                    doc.overflowed() ? 1 : 0, filterOverflow ? 1 : 0, jsonErr.c_str());

      // Achado F26: sem avancar o offset, o MESMO lote voltaria em todo poll e nenhum comando seria
      // atendido ate' o Telegram expirar o update (~24 h). A contingencia rele o corpo com um filtro
      // minimo e avanca o offset alem do lote; os comandos desse lote sao perdidos (registrado).
      return skipUnparseableBatch(response.substring(jsonStart));
   }

   // Diagnostic-only: a parse that succeeded but OVERFLOWED the document silently drops values -
   // exactly the case that would freeze the offset with no transport error at all.
   Serial.printf("[%lu] TG UPD JSON doc_capacity=%u filter_capacity=%u overflow=%d filter_overflow=%d parse=OK\n",
                 static_cast<unsigned long>(millis()), static_cast<unsigned>(doc.capacity()), static_cast<unsigned>(filter.capacity()),
                 doc.overflowed() ? 1 : 0, filterOverflow ? 1 : 0);

   if (!(doc["ok"] | false)) {
      // Diagnostic-only: the API itself refused the poll (ok=false).
      Serial.printf("[%lu] TG UPD JSON ok=false error_code=%d\n", static_cast<unsigned long>(millis()), doc["error_code"] | 0);

      // A getUpdates() refused by the API (bad token, webhook set) is surfaced the same way,
      // so the caller of the poll can tell it apart from a transport problem.
      noteApiResult(doc["error_code"] | 0, doc["description"] | "", doc["parameters"]["retry_after"] | 0);
      return false;
   }

   JsonArray results = doc["result"].as<JsonArray>();

   // Achado F39: realinhamento do cursor pos-boot. Se o offset RESTAURADO estava a frente do stream
   // do bot atual (herdado de outro bot/token na troca de ambiente), o lote inteiro termina antes
   // dele e o avanco monotono nunca alcanca a fila: canal mudo permanente (medido na bancada em
   // 22/12/2026: offset=406423264 contra id64=254443135). No primeiro lote com ids apos o boot, o
   // cursor realinha para max+1 e o lote volta a ser executavel. No replay normal do MESMO bot o
   // lote termina em max+1 == offset restaurado e a regra nao dispara (anti-replay intacto).
   if (realignArmed_) {
      int64_t batchMaxId = 0;

      for (JsonObject upd : results) {
         const int64_t updId = upd["update_id"].as<int64_t>();

         if (updId > batchMaxId) {
            batchMaxId = updId;
         }
      }

      if (batchMaxId > 0) {
         const int64_t realigned = offsetRealignCandidate(restoredOffset_, batchMaxId);

         if (realigned > 0) {
            Serial.printf("[%lu] TG UPD REALIGN: offset restaurado %lld a frente do lote (max=%lld); cursor realinhado para %lld\n",
                          static_cast<unsigned long>(millis()), static_cast<long long>(restoredOffset_),
                          static_cast<long long>(batchMaxId), static_cast<long long>(realigned));
            updateOffset_ = realigned;
         }

         realignArmed_ = false;
      }
   }

   // Diagnostic-only counters for this batch (no behavioural effect).
   const size_t batchCount = results.size();
   uint32_t iterated = 0;
   uint32_t chatMatch = 0;
   uint32_t commands = 0;
   int64_t idMin = 0;
   int64_t idMax = 0;
   bool haveId = false;

   for (JsonObject update : results) {
      // Leitura UNICA de 64 bits (achado F38): o offset funcional e' int64_t desde a 2.1.3. Antes, a
      // leitura era int32_t com guarda `id < INT32_MAX`: um update_id acima desse teto era IGNORADO,
      // o cursor nunca avancava e o mesmo lote voltava a cada poll (loop de 22/12/2026). `fits_int32`
      // segue no log apenas como diagnostico do valor.
      const int64_t id64 = update["update_id"].as<int64_t>();
      const bool idFitsInt32 = (id64 >= 0) && (id64 <= static_cast<int64_t>(INT32_MAX));

      // Offset MONOTONICO (achados F26/F38): so' anda para frente, sem teto de 32 bits. Um item sem
      // update_id (0) ou um lote fora de ordem nao pode regredir o cursor.
      updateOffset_ = updateOffsetAdvance(updateOffset_, id64);

      // Anti-replay (achado F38): um update ja' confirmado no inicio do lote (id < offsetBefore) ja'
      // foi executado - tipicamente um lote reentregue porque o boot anterior nao persistiu o offset.
      // Ele avanca o cursor acima, mas NAO liga flag de comando de novo. O lote do first-poll
      // (alignOnlyPoll_) segue a mesma regra de nao executar: ele so' alinha.
      const bool isNew = updateIsNew(offsetBefore, id64);
      const bool mayExecute = isNew && !alignOnlyPoll_;

      if (!haveId) {
         idMin = idMax = id64;
         haveId = true;
      } else {
         if (id64 < idMin) {
            idMin = id64;
         }
         if (id64 > idMax) {
            idMax = id64;
         }
      }

      const bool hasMessage = !update["message"].isNull();
      const bool hasChatId = !update["message"]["chat"]["id"].isNull();

      const char *text = update["message"]["text"] | "";

      // chat.id arrives as a JSON number (ours does not fit in 32 bits), so it must be
      // compared numerically: read as a string the number yields the default "" and
      // every message would be dropped by the check below.
      const long long chatId = update["message"]["chat"]["id"] | 0LL;
      // Achado F41: origem entre os DOIS chats do bot (principal/ADMIN/outro), pelo parse estrito
      // de tg_commands.h. No modo legado (ADMIN == principal ou invalido) tudo cai em Main, como
      // antes do F41.
      const long long mainId = mainChatId();
      const long long adminId = adminChatId();
      const TgChatOrigin origin = tgChatOriginOf(chatId, mainId, adminId);
      const bool onKnownChat = (origin != TgChatOrigin::Other);
      const char *originName = (origin == TgChatOrigin::Main) ? "MAIN" : (origin == TgChatOrigin::Admin) ? "ADMIN" : "OTHER";

      // Diagnostic-only: shape of this update. Never prints the chat number, the message text,
      // any credential or the JSON body; the chat is reported only as origin (MAIN/ADMIN/OTHER).
      Serial.printf("[%lu] TG UPD ITEM n=%u id64=%lld fits_int32=%d message=%d chat_id=%d chat=%s text=%d new=%d exec=%d\n",
                    static_cast<unsigned long>(millis()), static_cast<unsigned>(iterated), static_cast<long long>(id64), idFitsInt32 ? 1 : 0,
                    hasMessage ? 1 : 0, hasChatId ? 1 : 0, originName, (text[0] != '\0') ? 1 : 0, isNew ? 1 : 0, mayExecute ? 1 : 0);

      ++iterated;

      if (!onKnownChat) {
         continue;
      }

      ++chatMatch;

      String command = String(text);
      command.trim();
      command.toLowerCase();

      // O mapping vive no classifyTgCommand() puro (tg_commands.h), coberto pelo harness host.
      // A leitura TOLERANTE a "@bot" (classifyTgCommandForRefusal) serve SO' para a recusa no
      // principal em modo dividido: em grupo o Telegram entrega "/s@NomeDoBot" e o parser estrito
      // (execucao) o ignora de proposito - sem isto /s, /reboot e /ota tocados no grupo nao
      // receberiam recusa nenhuma. Execucao continua estrita, sempre.
      const TgCommand cmdClass = classifyTgCommand(command.c_str());
      const TgCommand refusalClass = classifyTgCommandForRefusal(command.c_str());
      const TgCommand effectiveClass = (cmdClass != TgCommand::None) ? cmdClass : refusalClass;

      // Diagnostic-only: count recognised commands WITHOUT touching the switch below.
      if (effectiveClass != TgCommand::None) {
         ++commands;
      }

      const char *cmdName = (effectiveClass == TgCommand::Reboot)          ? "REBOOT"
                            : (effectiveClass == TgCommand::Ota)           ? "OTA"
                            : (effectiveClass == TgCommand::OtaForce)      ? "OTA_FORCE"
                            : (effectiveClass == TgCommand::OtaForceConfirm) ? "OTA_FORCE_CONFIRM"
                            : (effectiveClass == TgCommand::Status)        ? "STATUS"
                            : (effectiveClass == TgCommand::Help)          ? "HELP"
                                                                             : "NONE";
      Serial.printf("[%lu] TG UPD ITEM chat=%s class=%s\n", static_cast<unsigned long>(millis()), originName, cmdName);

      // Roteamento F41: o que este comando pode fazer a partir DESTA origem, neste modo.
      const TgCommandRoute route = tgCommandRoute(origin, adminSplitActive(), adminBroken_);

      // Anti-replay / alinhamento (achado F38): comando de update ja' confirmado, ou de qualquer
      // update do first-poll, NAO e' executado NEM recusado. O offset ja' avancou acima.
      if (!mayExecute) {
         if (effectiveClass != TgCommand::None) {
            Serial.printf("[%lu] TG UPD ITEM comando ignorado (replay/alinhamento) class=%s id64=%lld\n",
                          static_cast<unsigned long>(millis()), cmdName, static_cast<long long>(id64));
         }
         continue;
      }

      if (route == TgCommandRoute::RefuseInMain) {
         // Modo dividido, ADMIN sao, comando (mesmo tolerante a "@bot") no principal: UMA recusa
         // por lote, best-effort (serviceMainRefusal em main.cpp). Nada e' executado - nem mesmo
         // as flags que o switch abaixo ligaria; um "/ota force ok" aqui NAO consome o armamento
         // feito no ADMIN (a confirmacao so' e' consumida por um comando EXECUTADO).
         if (effectiveClass != TgCommand::None) {
            mainRefusalPending_ = true;
            Serial.printf("[%lu] TG UPD ITEM comando no principal RECUSADO (modo dividido F41) class=%s id64=%lld\n",
                          static_cast<unsigned long>(millis()), cmdName, static_cast<long long>(id64));
         }
         continue;
      }

      if (route == TgCommandRoute::Ignore) {
         continue;
      }

      // A partir daqui e' EXECUCAO: so' o parser estrito vale (cmdClass). Um "/s@Bot" tolerado
      // para a recusa nunca chega aqui (no principal dividido vira RefuseInMain; no ADMIN, um
      // comando com "@bot" e' simplesmente ignorado, como sempre foi).
      const TgCommand execClass = cmdClass;

      switch (execClass) {
         case TgCommand::Reboot:
            rebootRequested_ = true;
            break;
         case TgCommand::Ota:
            otaRequested_ = true;
            break;
         case TgCommand::OtaForce:
            otaRequested_ = true;
            otaForceRequested_ = true;
            break;
         case TgCommand::OtaForceConfirm:
            // Segunda etapa do /ota force: NAO liga otaRequested_. Quem decide se o pedido armado pode
            // ser executado (e dentro da janela) e' o chamador, que e' o dono do estado em RAM.
            otaForceConfirmRequested_ = true;
            break;
         case TgCommand::Status:
            statusRequested_ = true;
            break;
         case TgCommand::Help:
            helpRequested_ = true;
            break;
         case TgCommand::None:
         default:
            break;
      }
   }

   // Diagnostic-only: batch summary. `ignored` counts messages from the active chat that were not
   // a recognised command; offset_before/after exposes whether the functional offset moved at all.
   Serial.printf("[%lu] TG UPD RESULT received=%u processed=%u chat_match=%u commands=%u ignored=%u "
                 "offset_before=%lld offset_after=%lld id_min=%lld id_max=%lld dur=%lums\n",
                 static_cast<unsigned long>(millis()), static_cast<unsigned>(batchCount), static_cast<unsigned>(iterated), static_cast<unsigned>(chatMatch),
                 static_cast<unsigned>(commands), static_cast<unsigned>(chatMatch - commands), static_cast<long long>(offsetBefore),
                 static_cast<long long>(updateOffset_), static_cast<long long>(idMin), static_cast<long long>(idMax),
                 static_cast<unsigned long>(millis() - diagStart));

   // O lote foi consumido: o offset reflete o que ja' foi processado.
   return true;
}

bool Telegram::skipUnparseableBatch(const String &json) {
   StaticJsonDocument<TG_OFFSET_SKIP_FILTER_CAPACITY> filter;
   buildOffsetOnlyFilter(filter.to<JsonObject>());

   DynamicJsonDocument doc(TG_OFFSET_SKIP_DOC_CAPACITY);

   if (deserializeJson(doc, json, DeserializationOption::Filter(filter))) {
      // Nem o documento minimo parseou: nada seguro a fazer com o offset (mante-lo e' a unica opcao).
      Serial.printf("[%lu] TG UPD SKIP: contingencia nao parseou; offset mantido em %lld\n", static_cast<unsigned long>(millis()),
                    static_cast<long long>(updateOffset_));
      return false;
   }

   const int64_t next = maxUpdateOffset(doc["result"].as<JsonArray>());

   if (next <= 0 || next <= updateOffset_) {
      // Achado F39: a contingencia tambem realinha quando o lote inteiro termina antes do offset
      // restaurado (offset de outro bot). Sem isto, um lote longo que nao cabe no documento manteria
      // o canal mudo mesmo com o realinhamento do caminho normal.
      const int64_t realigned = realignArmed_ ? offsetRealignCandidate(restoredOffset_, next - 1) : 0;

      if (realigned > 0) {
         Serial.printf("[%lu] TG UPD SKIP REALIGN: lote termina em %lld, antes do offset restaurado %lld; cursor realinhado para %lld; comandos do lote perdidos\n",
                       static_cast<unsigned long>(millis()), static_cast<long long>(next - 1),
                       static_cast<long long>(restoredOffset_), static_cast<long long>(realigned));
         updateOffset_ = realigned;
         realignArmed_ = false;
         return true;
      }

      Serial.printf("[%lu] TG UPD SKIP: lote sem update_id aproveitavel; offset mantido em %lld\n", static_cast<unsigned long>(millis()),
                    static_cast<long long>(updateOffset_));
      return false;
   }

   // Explicito no log: os comandos DESTE lote nao foram executados (o parse completo falhou). O que se
   // evita e' o canal ficar surdo ate' o Telegram expirar os updates.
   Serial.printf("[%lu] TG UPD SKIP: lote descartado (parse completo falhou); offset %lld -> %lld; comandos do lote perdidos\n",
                 static_cast<unsigned long>(millis()), static_cast<long long>(updateOffset_), static_cast<long long>(next));

   updateOffset_ = next;
   return true;
}

void Telegram::update(uint32_t now) {
   if (WiFi.status() != WL_CONNECTED) {
      return;
   }

   // Polled at most once every pollDelayMs_, counted from the END of the previous getUpdates().
   // millis() is read here instead of using the caller's `now`: that value is sampled at the top of the
   // main loop and may already be seconds old, which would let the next poll start before the interval
   // really elapsed. The unsigned subtraction is wrap-safe.
   //
   // pollDelayMs_ is not fixed: nextTelegramPollDelay() (include/tg_poll_backoff.h) keeps it at
   // TELEGRAM_GETUPDATES_INTERVAL_MS in the normal regime and opens it up to TG_POLL_MAX_MS while the
   // poll fails. Without that, with the Wi-Fi up and the DNS dead, every attempt spends ~14 s inside
   // hostByName() and the acquisition stayed blind in ~56 % of the outage (measured 09/12/2026).
   if (static_cast<uint32_t>(millis() - lastPoll_) < pollDelayMs_) {
      return;
   }

   String response;

   String query;

   // Achado F38: o lote do first-poll SO' alinha o cursor (alignOnlyPoll_ so' vale nesta chamada) -
   // nenhum comando dele e' executado, nem um /reboot antigo, que era o que `offset=-1` prometia
   // evitar e o codigo nao fazia.
   alignOnlyPoll_ = firstPoll_;

   if (firstPoll_) {
      // Ignore a stale backlog after a long offline period. The first poll
      // starts at the newest update so an old /reboot cannot unexpectedly
      // restart the device.
      query = "offset=-1&limit=1&timeout=0";
   } else {
      query =
         "offset=" + String(updateOffset_) +
         "&limit=5&timeout=0";
   }

   // Diagnostic-only: exactly what this poll sends (offset -1 is the first poll) and whether it
   // is the first poll. Never prints the token or the URL.
   Serial.printf("[%lu] TG UPD REQUEST offset=%lld first=%d\n", static_cast<unsigned long>(millis()),
                 static_cast<long long>(firstPoll_ ? -1 : updateOffset_), firstPoll_ ? 1 : 0);

   const uint32_t pollStartedMs = millis();

   const TgTransport pollTransport = request("getUpdates", query, response, false);

   // O poll nao muda nada no chat: para ele basta "a resposta chegou inteira". O veredito de transporte
   // fica registrado para o diagnostico (achado F34).
   const bool framed = (pollTransport == TgTransport::Confirmed);

   const uint32_t pollDurationMs = static_cast<uint32_t>(millis() - pollStartedMs);

   // Diagnostic-only: body size and transport framing of the reply (the exact values under watch).
   Serial.printf("[%lu] TG UPD RESPONSE bytes=%u framed=%d\n", static_cast<unsigned long>(millis()), static_cast<unsigned>(response.length()),
                 framed ? 1 : 0);

   if (framed) {
      // So' encerra a protecao do primeiro poll quando o lote foi REALMENTE consumido (achado F27): uma
      // resposta enquadrada mas com JSON invalido (ou ok=false) deixava firstPoll_ = false e o poll
      // seguinte pedia offset=0, reentregando o backlog antigo.
      if (processUpdates(response)) {
         firstPoll_ = false;
      }
   }

   // Spacing policy (achado F6): a poll that spent seconds in DNS/handshake is a dead DNS/route, so the
   // next attempt jumps to the cap instead of retrying every 20 s and blinding the acquisition for ~14 s
   // each time. Achado F17: the criterion is the CONNECTION phase, not the total - a request that was
   // written and then timed out waiting for the reply is server slowness and only doubles (20 -> 40 s).
   pollDelayMs_ = nextTelegramPollDelay(framed, lastConnectMs_, pollDelayMs_);

   if (!framed && telegramSlowConnect(lastConnectMs_)) {
      Serial.printf("[%lu] TG POLL: falha lenta (conexao %lums de %lums; DNS/rota); proximo poll em %lums\n", static_cast<unsigned long>(millis()),
                    static_cast<unsigned long>(lastConnectMs_), static_cast<unsigned long>(pollDurationMs),
                    static_cast<unsigned long>(pollDelayMs_));
   }

   // Stamped after the call returned, so the interval is measured end -> next start.
   lastPoll_ = millis();
}

bool Telegram::commandRebootRequested() {
   const bool result = rebootRequested_;
   rebootRequested_ = false;
   return result;
}

bool Telegram::commandOtaRequested(bool &force) {
   force = otaForceRequested_;

   const bool result = otaRequested_;

   otaRequested_ = false;
   otaForceRequested_ = false;
   return result;
}

bool Telegram::commandOtaForceConfirmRequested() {
   const bool result = otaForceConfirmRequested_;
   otaForceConfirmRequested_ = false;
   return result;
}

bool Telegram::commandHelpRequested() {
   const bool result = helpRequested_;
   helpRequested_ = false;
   return result;
}

bool Telegram::commandStatusRequested() {
   const bool result = statusRequested_;
   statusRequested_ = false;
   return result;
}

int64_t Telegram::updateOffset() const {
   return updateOffset_;
}
