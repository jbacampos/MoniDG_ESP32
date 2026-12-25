#pragma once

#include <Arduino.h>

#include "tg_poll_backoff.h"
#include "tg_transport.h"

class Telegram {
public:
   // Verdict of deleteMessage(). The caller MUST tell "the message is gone" apart from
   // "Telegram refuses to delete it", because the second one is permanent (message older
   // than 48 h, or a bot without the can_delete_messages right) and retrying can never
   // succeed. Treating it as a transient failure used to block DEL_OLD forever, which also
   // blocked the getUpdates() poll and therefore every command (/reboot, /ota).
   enum class DeleteResult : uint8_t {
      Deleted,    // {"ok":true,"result":true}
      NotFound,   // "message to delete not found": the deletion is already satisfied
      Impossible, // Telegram refuses permanently (age/rights): drop the id and go on
      Failed      // transient (transport, 5xx, 429, unconfirmed reply): retry later
   };

   // restoredUpdateOffset is the persisted update_id + 1 (0 when nothing is known yet).
   // It is restored so an update already processed before a reboot is not executed again.
   // int64_t desde a 2.1.3 (achado F38): um update_id acima de INT32_MAX era ignorado pelo
   // avanco e o mesmo lote voltava para sempre; o offset nao cabe mais em 32 bits.
   bool begin(int64_t restoredUpdateOffset = 0);

   void update(uint32_t now);

   // Drops the persistent Telegram TLS connection (if any). Called when a
   // notification sequence ends and immediately before OTA.
   void closeConnection();

   // Destination of a Telegram call (achado F41): ONE bot in TWO chats. Main is the group that
   // receives FALTA/RETORNO notices and transitions; the ADMIN chat (same bot) receives the boot
   // notice and every command reply. AdminEffective resolves to the ADMIN chat, falling back to
   // Main for THIS boot only when the ADMIN destination is proven broken (fatal destination error).
   enum class TgDest : uint8_t {
      Main = 0,        // chat principal (grupo)
      Admin,           // chat ADMIN literal (nunca cai para o principal)
      AdminEffective   // ADMIN, ou principal se o latch de fallback deste boot estiver armado
   };

   bool sendText(const String &message, TgDest dest = TgDest::Main);
   // sendMessage() variant that also reports the created message_id, so the caller can
   // replace (delete) the previous visual message. Returns the API ok flag; messageId is
   // set to 0 when the reply carried no id.
   bool sendText(const String &message, int32_t &messageId, TgDest dest = TgDest::Main);
   // sendMessage() variant that can post silently (disable_notification=true). Used only by the
   // LED state line, which must never ring.
   bool sendText(const String &message, int32_t &messageId, bool disableNotification, TgDest dest = TgDest::Main);
   bool sendSticker(const String &stickerId, int32_t &messageId, TgDest dest = TgDest::Main);
   // Variant that also reports the API-confirmed send instant (Unix seconds; 0 when the reply
   // carried no date). Used to start a sticker's maintenance window.
   bool sendSticker(const String &stickerId, int32_t &messageId, uint32_t &dateEpoch, TgDest dest = TgDest::Main);

   // Verdict of editMessageText().
   enum class EditResult : uint8_t {
      Edited,      // {"ok":true}: the substitute text is in place
      AlreadyText, // "message is not modified": it already carries the substitute text
      Gone,        // "message to edit not found": there is nothing to edit
      Failed       // transient (transport, 5xx, 429, unconfirmed reply): retry later
   };
   // Replaces the text of an existing message, keeping its message_id (never sends a new message).
   EditResult editMessageText(int32_t messageId, const String &text, TgDest dest = TgDest::Main);

   // Returns Deleted/NotFound when the id no longer refers to a live message,
   // Impossible when Telegram will never accept the deletion and Failed when the
   // deletion may still succeed on a later attempt.
   DeleteResult deleteMessage(int32_t messageId, TgDest dest = TgDest::Main);

   // --- Achado F41: roteamento principal/ADMIN ---------------------------------------------
   // True when a DISTINCT, valid ADMIN chat is configured (split mode). False = legacy mode: the
   // main chat behaves exactly as before F41 (notices, boot and commands all there).
   bool adminSplitActive() const;
   // The latch armed this boot by a proven ADMIN destination failure (see tgErrorIsAdminDestinationFatal).
   bool adminBroken() const { return adminBroken_; }
   // The chat a boot notice / command reply goes to RIGHT NOW (AdminEffective in split mode;
   // Main in legacy mode or while the latch is armed). True when that is the ADMIN chat.
   bool effectiveDestIsAdmin() const;
   // One-shot: a recognised command arrived in the MAIN chat while in split mode with a healthy
   // ADMIN (achado F41). The caller sends ONE refusal in the main chat, best-effort, no retry queue.
   bool consumeMainRefusal();

   bool commandRebootRequested();
   // True once when the authorised user sent "/ota"; `force` reports the "/ota force" variant, which
   // ARMS a forced reinstall of the published release (equal or older) and only runs after the
   // confirmation below, inside TELEGRAM_OTA_FORCE_CONFIRM_MS.
   bool commandOtaRequested(bool &force);
   // True once when the authorised user sent "/ota force ok": the second step that confirms an armed
   // "/ota force". The caller owns the armed flag and the deadline (RAM only, so a reboot disarms it).
   bool commandOtaForceConfirmRequested();
   // True once when the authorised user sent "/help" or "/h". The reply is built and sent by the
   // caller (main.cpp), which owns the command list.
   bool commandHelpRequested();
   // True once when the authorised user sent "/s". The reply is built and sent by the caller
   // (main.cpp), which owns the current state and the uptime, exactly like /reboot and /ota.
   bool commandStatusRequested();

   // update_id + 1 of the last processed batch. The caller persists it (achado F38) DURING the
   // session, as soon as it advances - not only on the reboot paths - so a power cut cannot
   // resurrect updates that were already executed.
   int64_t updateOffset() const;

   // Diagnostic counters, read by the periodic DIAG line.
   uint32_t reuseAttempts() const;
   uint32_t reuseSuccess() const;
   uint32_t reuseStalls() const;
   uint32_t newConnections() const;

   // Duration (ms) of the LAST request, successful or not. Diagnostic only: the retry policies use
   // lastConnectDurationMs(), because the total also carries the time the server spent answering.
   uint32_t lastRequestDurationMs() const { return lastRequestMs_; }

   // Duration (ms) of the CONNECTION PHASE of the last request: DNS (`WiFi.hostByName`) + TLS handshake,
   // measured around ensureConnection(). A reused connection costs ~0. This is the figure the spacing
   // policies use to tell a dead DNS/route (seconds inside hostByName -> jump to the cap) from a fast
   // refusal or a slow reply from the server (short retry), see include/tg_poll_backoff.h (F6/F15/F17).
   uint32_t lastConnectDurationMs() const { return lastConnectMs_; }

   // Verdict of the LAST API reply parsed by this class. lastErrorCode() is 0 when the
   // previous call failed before any API reply (a transport problem, transient by
   // definition). lastErrorFatal() is true only for the errors that can never succeed by
   // retrying (401 bad token, 403 no rights/kicked, 400 chat not found or invalid sticker id,
   // 409 webhook conflict): the caller must abandon the operation instead of retrying it
   // forever. lastRetryAfterSeconds() carries Telegram's retry_after on a 429.
   int lastErrorCode() const;
   bool lastErrorFatal() const;
   uint16_t lastRetryAfterSeconds() const;

   // Veredito de TRANSPORTE do ultimo pedido (achado F34, ver include/tg_transport.h).
   //
   // Ambiguous quer dizer "a requisicao saiu inteira e a resposta nao chegou": o Telegram PODE ter
   // executado a acao. Um sendMessage/sendSticker repetido nesse estado cria uma SEGUNDA mensagem (foi
   // assim que a faixa de LEDs ficou duplicada no ensaio de 09/12/2026 19:31), portanto quem repete um
   // envio depois de Ambiguous precisa usar uma acao idempotente (editar) ou aceitar a duplicata e
   // registra-la no Serial. NotSent garante que nada foi executado e a retentativa e' livre.
   TgTransport lastTransport() const;

private:
   uint32_t lastPoll_ = 0;

   // Espacamento corrente ate o proximo poll de comandos (achado F6): TELEGRAM_GETUPDATES_INTERVAL_MS no
   // regime normal e ate TG_POLL_MAX_MS enquanto o poll falha - falha rapida dobra, falha lenta (DNS/rota
   // mortos, ~14 s por tentativa) salta ao teto. RAM only, como o resto do estado do poll.
   uint32_t pollDelayMs_ = TELEGRAM_GETUPDATES_INTERVAL_MS;

   // Duration of the last request, in ms (achado F15): diagnostic only - the spacing policies use the
   // CONNECTION phase below. RAM only, diagnostic-grade.
   uint32_t lastRequestMs_ = 0;

   // Duration of the connection phase (DNS + TLS handshake) of the last request, in ms (achado F17). 0
   // when the connection was reused or never attempted.
   uint32_t lastConnectMs_ = 0;
   int64_t updateOffset_ = 0;
   bool firstPoll_ = true;
   // O lote do first-poll (`offset=-1`) SO' alinha o cursor: avanca o offset sem ligar flag
   // nenhuma de comando (achado F38). Antes, o update mais recente - possivelmente um /reboot
   // antigo - era EXECUTADO logo apos a troca de ambiente ou num dispositivo novo.
   bool alignOnlyPoll_ = false;
   // Offset RESTAURADO no begin() (0 = nada restaurado) e a trava do realinhamento do achado F39:
   // armada quando veio offset restaurado, ela e' avaliada no primeiro lote com ids apos o boot -
   // se esse lote inteiro termina antes do offset restaurado, o cursor e' realinhado para max+1
   // (o offset pertencia a outro bot/token e a fila atual nunca seria alcancada).
   int64_t restoredOffset_ = 0;
   bool realignArmed_ = false;

   bool rebootRequested_ = false;
   bool otaRequested_ = false;
   // "/ota force": the same request with the version comparison bypassed (it installs the published
   // release even when that is equal to or older than the running one).
   bool otaForceRequested_ = false;
   // "/ota force ok": second step that confirms the armed "/ota force" (see tg_commands.h).
   bool otaForceConfirmRequested_ = false;
   bool helpRequested_ = false;
   bool statusRequested_ = false;

   // Achado F41: latch de fallback DESTE boot (RAM only). Armado NA PRIMEIRA falha fatal de destino
   // num envio para o ADMIN (ver tgErrorIsAdminDestinationFatal): a partir dai o principal aceita
   // comandos e recebe boot/respostas ate' reiniciar. Um reboot desarma (o proximo boot tenta o
   // ADMIN de novo). Falha transitoria NUNCA arma o latch.
   bool adminBroken_ = false;
   // Achado F41: UMA recusa pendente no chat principal (RAM only, best-effort, sem fila de retry).
   bool mainRefusalPending_ = false;

   int lastErrorCode_ = 0;
   bool lastErrorFatal_ = false;
   uint16_t lastRetryAfterSeconds_ = 0;
   // Achado F41: descricao do ultimo erro da API guardada por noteApiResult(), para classificar
   // "destino ADMIN fatal" (403 / 400 chat not found) em noteDestFailure(). RAM only.
   String lastErrorDescription_;

   // Veredito de TRANSPORTE do ultimo pedido (achado F34): Confirmed / Ambiguous / NotSent.
   TgTransport lastTransport_ = TgTransport::NotSent;

   // Records the verdict of an API reply so the caller can tell a permanent failure from a
   // transient one. Called by every method that parses the reply.
   void noteApiResult(int errorCode, const String &description, uint16_t retryAfterSeconds);

   // Executa um pedido e devolve o veredito de TRANSPORTE (nunca um bool ambiguo). `allowReuse`
   // controla a conexao TLS persistente; os pedidos que MUDAM o chat passam `false` (ver o comentario
   // do corpo em telegram.cpp, achado F34).
   TgTransport request(
      const String &method,
      const String &query,
      String &response,
      bool allowReuse = true
   );

   // Shared sendMessage() implementation. When outId is non-null it receives the
   // message_id from the Telegram reply (0 when the reply carried no id).
   bool sendMessageInternal(const String &message, int32_t *outId, bool disableNotification, TgDest dest);

   // Achado F41: resolve um TgDest para o chat_id textual a usar, logando a troca quando o latch
   // de fallback desvia um envio AdminEffective para o principal. `dest` e' o destino PEDIDO
   // (para o log); o retorno e' o chat_id efectivo.
   const char *resolveChatId(TgDest dest);
   long long mainChatId() const;
   long long adminChatId() const;
   // Achado F41: arma o latch quando um envio PARA O ADMIN falha com erro fatal de destino.
   // Chamado pelos caminhos de envio ao falhar (depois de noteApiResult), com o destino PEDIDO.
   void noteDestFailure(TgDest requestedDest);

   // Parses one getUpdates() reply. Returns true only when the batch was really CONSUMED: either the
   // API object parsed with ok=true (every item was walked and the offset updated), or the contingency
   // below advanced the offset past a batch that did not fit the document. false means the offset was
   // left untouched, so the caller must keep the "first poll" protection (achado F27).
   bool processUpdates(const String &response);

   // Contingencia para um lote que nao coube no documento de parse (achado F26): rele o MESMO corpo com
   // um filtro minimo (apenas update_id), avanca o offset alem do lote e registra no Serial que os
   // comandos daquele lote foram perdidos. Sem isso o lote voltaria para sempre e nenhum comando seria
   // atendido ate' o Telegram expirar o update. true quando o offset avancou.
   bool skipUnparseableBatch(const String &json);

   static String urlEncode(const String &value);
};
