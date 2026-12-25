#include "telegram_notifier.h"

#include <WiFi.h>

#include "config.h"
#include "event_duration.h"
#include "secrets.h"
#include "state_store.h"
#include "sticker_maint.h"
#include "telegram.h"
#include "tg_event_queue.h"
#include "tg_poll_backoff.h"
#include "tg_random.h"
#include "time_source.h"
#include "visual_line.h"

namespace {
// Ponte entre a fila PURA de avisos (include/tg_event_queue.h) e os campos persistidos em
// PersistedState (achado F11). Os campos ficam no fim do layout para o state.bin antigo continuar
// sendo um prefixo exato.
TgEventQueue readEventQueue(const PersistedState &s) {
   TgEventQueue q;
   q.pending = s.tgPending;
   q.pendingRede = s.tgPendingRede;
   q.pendingTs = s.tgTimestamp;
   q.second = s.tgPending2;
   q.secondRede = s.tgPending2Rede;
   q.secondTs = s.tgPending2Ts;
   // Achado F40: o snapshot do evento viaja junto (imagem pre-2.1.6 chega com validade false).
   q.pendingPowerValid = s.tgPendingPowerValid;
   q.pendingPower = s.tgPendingPower;
   q.secondPowerValid = s.tgPending2PowerValid;
   q.secondPower = s.tgPending2Power;
   return q;
}

void writeEventQueue(const TgEventQueue &q, PersistedState &s) {
   s.tgPending = q.pending;
   s.tgPendingRede = q.pendingRede;
   s.tgTimestamp = q.pendingTs;
   s.tgPending2 = q.second;
   s.tgPending2Rede = q.secondRede;
   s.tgPending2Ts = q.secondTs;
   s.tgPendingPowerValid = q.pendingPowerValid;
   s.tgPendingPower = q.pendingPower;
   s.tgPending2PowerValid = q.secondPowerValid;
   s.tgPending2Power = q.secondPower;
}

// Preserved verbatim from the existing draft. Do not edit the contents.
// As listas (94 qualidades, 17 verbos de falha, 17 de retorno) e o Fisher-Yates vivem em
// include/tg_random.h, compartilhados com o harness host (pendencia da Etapa 4). Os static_assert de
// tamanho estao la. Nada do conteudo foi alterado.

constexpr char EMOJI_FALL[] = "\xF0\x9F\x95\xAF\xEF\xB8\x8F"; // candle
constexpr char EMOJI_RETURN[] = "\xF0\x9F\x92\xA1";           // bulb
constexpr char EMOJI_CLOCK[] = "\xF0\x9F\x95\x92";            // clock (🕒)
// Ampulheta (⏳ U+23F3): prefixa a linha da duracao, para essa linha seguir o mesmo padrao das
// anteriores (emoji + espaco + conteudo) e o texto ficar alinhado.
constexpr char EMOJI_HOURGLASS[] = "\xE2\x8F\xB3";

// Diagnostic-only mirror of the persisted phase names (see main.cpp phaseName()).
// Does not change any behaviour; used purely for Serial instrumentation.
const char *tgPhaseName(uint8_t phase) {
   switch (phase) {
      case TG_PHASE_NONE:
         return "none";
      case TG_PHASE_DEL_OLD:
         return "del_old";
      case TG_PHASE_SEND_FALL:
         return "send_fall";
      case TG_PHASE_TEXT_FALL:
         return "text_fall";
      case TG_PHASE_SEND_RET:
         return "send_ret";
      case TG_PHASE_TEXT_RET:
         return "text_ret";
      default:
         return "?";
   }
}
} // namespace

void TelegramNotifier::begin(Telegram *telegram, StateStore *store, PersistedState *state) {
   telegram_ = telegram;
   store_ = store;
   state_ = state;

   for (size_t i = 0; i < kAdjectiveCount; ++i) {
      adjectiveOrder_[i] = static_cast<int>(i);
   }

   for (size_t i = 0; i < kFailureVerbCount; ++i) {
      failureOrder_[i] = static_cast<int>(i);
   }

   for (size_t i = 0; i < kReturnVerbCount; ++i) {
      returnOrder_[i] = static_cast<int>(i);
   }

   // Platform delta: the ESP8266 seeds from ESP.getCycleCount() ^ micros(). The ESP32 has a hardware
   // RNG (esp_random), which is a better source for the same purpose (Fisher-Yates over the lists).
   randomSeed(esp_random() ^ micros());
}

void TelegramNotifier::save() {
   if (store_ != nullptr && state_ != nullptr) {
      store_->save(*state_);
   }
}

void TelegramNotifier::onRedeTransition(const Timestamp &ts, const PowerState &eventPower) {
   if (state_ == nullptr) {
      return;
   }

   // Achado F11: a fila guarda a DIRECAO e o INSTANTE de cada evento. Antes o evento pendente era unico
   // e a direcao vinha do estado no momento do envio, entao uma FALTA e o RETORNO que aconteceram
   // inteiros dentro de uma indisponibilidade se cancelavam e nada aparecia no chat.
   // Achado F40: junto vai tambem o SNAPSHOT DO ESTADO congelado na confirmacao - a faixa do aviso
   // mostra o estado do EVENTO, nao o do envio (que pode ser minutos depois, ja' com a rede de volta).
   TgEventQueue q = readEventQueue(*state_);
   q = tgEventPush(q, eventPower.redeDisponivel, ts, eventPower);

   if (q.droppedSecond) {
      // Explicito: um terceiro evento alternado nao cabe em duas posicoes e o do MEIO foi descartado para
      // o chat nao terminar num estado que nao e' o atual (achado F31).
      Serial.printf("[%lu] TG: terceiro evento alternado; o evento do MEIO foi descartado (chat fica no estado atual, historico no TB)\n",
                    static_cast<unsigned long>(millis()));
   }

   writeEventQueue(q, *state_);

   // Normal transitions keep the plain coalescing semantics.
   state_->tgForceNotify = false;
}

void TelegramNotifier::onBootReturnReconstruction(const Timestamp &ts, const PowerState &eventPower) {
   if (state_ == nullptr) {
      return;
   }

   // O RETORNO reconstruido no boot tem prioridade sobre a coalescencia simples: ele toma a primeira
   // posicao e a segunda e' descartada (uma FALTA de uma sessao anterior ja nao tem ordem para sair
   // depois do RETORNO; o ThingsBoard guarda o historico completo). O snapshot e' o estado observado
   // neste boot (achado F40) - o mesmo que o aviso de boot publica na faixa.
   TgEventQueue q;
   q.pending = true;
   q.pendingRede = true;
   q.pendingTs = ts;
   q.pendingPowerValid = true;
   q.pendingPower = eventPower;
   writeEventQueue(q, *state_);

   state_->tgForceNotify = true;
   // A mandatory RETORNO must not inherit an incompatible FALTA phase.
   state_->tgPhase = TG_PHASE_NONE;
}

void TelegramNotifier::update() {
   if (state_ == nullptr || telegram_ == nullptr) {
      return;
   }

   // Reconciliation via the STATE is used for the RETURN direction only: Telegram can
   // be left reporting "rede indisponivel" with no event to carry it, because a fall
   // discarded inside the grace window is never reported as a transition (main.cpp
   // handleTransition returns without notifying). That divergence must be acted on,
   // otherwise the missing RETORNO would never be sent.
   //
   // The opposite direction is deliberately NOT derived from the state. A fall is
   // announced only once the grace window confirms it (main.cpp
   // serviceRedeFailGrace -> onRedeTransition): while the grace is still running
   // persisted.power.redeDisponivel is already false, so acting on that divergence
   // would start the FALTA — deleting the previous stickers — for a fall that may
   // still be transient. A FALTA is therefore only ever started by the confirmation
   // event.
   const bool returnPending = (!state_->tgForceNotify && !state_->tgNotifiedRede && state_->power.redeDisponivel);

   if (!state_->tgPending && !returnPending) {
      return;
   }

   if (WiFi.status() != WL_CONNECTED) {
      return;
   }

   // Plain coalescing. A forced reboot reconstruction is never suppressed here.
   //
   // It is only valid when NO sequence is in flight: with an active phase Telegram
   // does not yet reflect tgNotifiedRede (a sequence can be half sent, e.g. the
   // FALTA sticker already posted), so the state must never be considered already
   // delivered — otherwise the sequence would be abandoned mid-way and the phase
   // would stay stuck forever.
   if (state_->tgPhase == TG_PHASE_NONE && !state_->tgForceNotify && !state_->tgPending2 &&
       state_->tgNotifiedRede == state_->power.redeDisponivel) {
      state_->tgPending = false;
      save();
      return;
   }

   // Diagnostic-only: make sure a resumed sequence (phase restored from Flash)
   // still has a start reference for its total-time report.
   if (seqStartMillis_ == 0) {
      seqStartMillis_ = millis();
   }

   // Retry gate. A step that failed is not repeated on the next loop pass: each attempt is a
   // full TLS round-trip and a group chat accepts only 20 messages per minute, so retrying
   // every pass made a transient error worse (429 flood) instead of fixing it. Any phase change
   // clears the gate, so a sequence that is actually advancing is never delayed.
   const uint8_t phase = state_->tgPhase;

   if (phase != stepPhase_) {
      stepPhase_ = phase;
      stepAttempts_ = 0;
      retryDelayMs_ = 0;
      retryPending_ = false;
   }

   if (retryPending_ && static_cast<int32_t>(millis() - nextAttemptMillis_) < 0) {
      return;
   }

   const uint8_t phaseBefore = state_->tgPhase;

   // returnPending: o estado ja voltou e nenhum RETORNO foi entregue (a transicao anterior nao chegou a
   // ser avisada). A direcao agora e' POR EVENTO, entao a reconciliacao arma explicitamente um RETORNO
   // em vez de depender do estado no momento do envio.
   if (state_->tgPhase == TG_PHASE_NONE && !state_->tgPending) {
      state_->tgPending = true;
      state_->tgPendingRede = true;
      // Achado F40: o RETORNO reconciliado nasce com o snapshot do estado atual.
      state_->tgPendingPowerValid = true;
      state_->tgPendingPower = state_->power;
      save();
   }

   switch (state_->tgPhase) {
      case TG_PHASE_NONE:
         startSequence();
         break;
      case TG_PHASE_DEL_OLD:
         stepDelOld();
         break;
      case TG_PHASE_SEND_FALL:
         stepSendFall();
         break;
      case TG_PHASE_TEXT_FALL:
         stepTextFall();
         break;
      case TG_PHASE_SEND_RET:
         stepSendRet();
         break;
      case TG_PHASE_TEXT_RET:
         stepTextRet();
         break;
      default:
         state_->tgPhase = TG_PHASE_NONE;
         break;
   }

   // A step that did not move the sequence forward failed. If Telegram refused it with an
   // error that no retry can change (bad token, chat not found, no rights to send, invalid
   // sticker), the sequence is abandoned instead of being retried forever: the persisted
   // phase would never be released and the command poll waits for it. Any other failure is
   // retried after the backoff delay below, which is sized by the CONNECTION phase of the
   // failed call (achado F17), never by its total duration.
   if (state_->tgPhase == phaseBefore) {
      if (telegram_->lastErrorFatal()) {
         abortSequence("erro fatal da API");
      } else {
         scheduleRetry(telegram_->lastConnectDurationMs());
      }
   } else {
      stepPhase_ = state_->tgPhase;
      stepAttempts_ = 0;
      retryDelayMs_ = 0;
      retryPending_ = false;
   }
}

void TelegramNotifier::scheduleRetry(uint32_t connectDurationMs) {
   if (stepAttempts_ < 0xFFFF) {
      stepAttempts_++;
   }

   // Telegram's own retry_after (429 flood limit) wins when it asks for more, bounded by
   // TELEGRAM_RETRY_AFTER_MAX_S.
   uint32_t retryAfterMs = static_cast<uint32_t>(telegram_->lastRetryAfterSeconds()) * 1000UL;

   if (retryAfterMs > (TELEGRAM_RETRY_AFTER_MAX_S * 1000UL)) {
      retryAfterMs = TELEGRAM_RETRY_AFTER_MAX_S * 1000UL;
   }

   // Achado F15: a curva 3/6/12/24/48/60 s e' para falha RAPIDA. Uma tentativa que gastou segundos no
   // DNS/handshake (DNS/rota mortos: ~14 s medidos em 09/12/2026) salta direto ao teto - insistir rapido
   // custava mais 14 s de loop cego por tentativa e manteve a FALTA bloqueada por 121 s.
   //
   // Achado F17: o que decide e' a fase de CONEXAO, nao a duracao total. Em 09/12/2026 13:30 um
   // deleteMessage gastou 2 s no handshake e 6 s sem resposta (NO_DATA_TIMEOUT) e foi tratado como rota
   // morta: a FALTA ficou 60 s na fila (`total=76609ms`) com a internet respondendo normalmente.
   const uint32_t delayMs = nextTelegramRetryDelay(stepAttempts_, connectDurationMs, retryAfterMs);

   retryPending_ = true;
   retryDelayMs_ = delayMs;
   nextAttemptMillis_ = millis() + delayMs;

   Serial.printf("[%lu] TG: retry fase=%s tentativa=%u em=%lums error_code=%d conexao=%lums%s\n", static_cast<unsigned long>(millis()), tgPhaseName(state_->tgPhase),
                 stepAttempts_, static_cast<unsigned long>(retryDelayMs_), telegram_->lastErrorCode(),
                 static_cast<unsigned long>(connectDurationMs),
                 telegramSlowConnect(connectDurationMs) ? " (falha lenta; DNS/rota)" : "");

   // Attempt budget: a step that keeps failing is given up on, so the phase can never park the
   // command poll forever.
   if (stepAttempts_ >= TELEGRAM_MAX_STEP_ATTEMPTS) {
      abortSequence("tentativas esgotadas");
   }
}

void TelegramNotifier::startSequence() {
   // Achado F11: a direcao vem do EVENTO enfileirado, nao do estado atual. Numa queda de rede o estado
   // ja voltou quando a FALTA finalmente sai, e derivar do estado transformava a FALTA num RETORNO.
   const bool retorno = state_->tgPendingRede;

   const uint32_t tStart = millis();
   seqStartMillis_ = tStart;

   Serial.printf("[%lu] TG: inicio %s\n", static_cast<unsigned long>(tStart), retorno ? "RETORNO" : "FALTA");
   Serial.printf("[%lu] TG: target rede=%d fila=%d\n", static_cast<unsigned long>(tStart), retorno ? 1 : 0, state_->tgPending2 ? 2 : 1);
   Serial.printf("[%lu] TG: tgNotifiedRede=%d\n", static_cast<unsigned long>(tStart), state_->tgNotifiedRede ? 1 : 0);
   Serial.printf("[%lu] TG: tgForceNotify=%d\n", static_cast<unsigned long>(tStart), state_->tgForceNotify ? 1 : 0);
   Serial.printf("[%lu] TG: tgPending=%d\n", static_cast<unsigned long>(tStart), state_->tgPending ? 1 : 0);
   Serial.printf("[%lu] TG: tgPhase=%s\n", static_cast<unsigned long>(tStart), tgPhaseName(state_->tgPhase));
   Serial.printf("[%lu] TG: timestamp evento kind=%d value=%lu\n", static_cast<unsigned long>(tStart), static_cast<int>(state_->tgTimestamp.kind),
                 static_cast<unsigned long>(state_->tgTimestamp.value));

   // Achado F40: o snapshot do evento e' capturado AQUI (e persistido na fila), para o texto - que
   // pode sair minutos depois, ou depois de um reboot retomar a fase - mostrar o estado do EVENTO.
   eventPower_ = state_->tgPendingPower;
   eventPowerValid_ = state_->tgPendingPowerValid;
   Serial.printf("[%lu] TG: snapshot evento valido=%d rede=%d alim_rede=%d offgrid=%d gerador=%d\n", static_cast<unsigned long>(tStart),
                 eventPowerValid_ ? 1 : 0, eventPower_.redeDisponivel ? 1 : 0, eventPower_.alimentacaoRede ? 1 : 0,
                 eventPower_.alimentacaoOffgrid ? 1 : 0, eventPower_.alimentacaoGerador ? 1 : 0);

   pickIndices(retorno);

   state_->tgPhase = retorno ? TG_PHASE_SEND_RET : TG_PHASE_DEL_OLD;
   save();
}

void TelegramNotifier::pickIndices(bool returnOfEnergy) {
   state_->tgAdjectiveIndex = static_cast<uint8_t>(nextIndex(adjectiveOrder_, kAdjectiveCount, adjectivePosition_));

   state_->tgVerbIndex = returnOfEnergy ? static_cast<uint8_t>(nextIndex(returnOrder_, kReturnVerbCount, returnPosition_))
                                        : static_cast<uint8_t>(nextIndex(failureOrder_, kFailureVerbCount, failurePosition_));
}

void TelegramNotifier::finishSequence(bool deliveredValue) {
   const uint32_t tDone = millis();
   const uint32_t total = static_cast<uint32_t>(tDone - seqStartMillis_);

   state_->tgNotifiedRede = deliveredValue;
   state_->tgPhase = TG_PHASE_NONE;
   state_->tgForceNotify = false;

   // A fila decide o que ainda falta avisar: promove o segundo evento do par FALTA/RETORNO ou, sem ele,
   // reconcilia o estado atual (o mesmo criterio de antes, agora com a direcao explicita).
   TgEventQueue q = readEventQueue(*state_);
   q = tgEventPop(q, deliveredValue, state_->power.redeDisponivel, state_->power);
   writeEventQueue(q, *state_);

   save();

   Serial.printf("[%lu] TG: %s total=%lums\n", static_cast<unsigned long>(tDone), deliveredValue ? "RETORNO concluido" : "FALTA concluida",
                 static_cast<unsigned long>(total));
   if (state_->tgPending) {
      Serial.printf("[%lu] TG: proximo aviso na fila rede=%d (segundo=%d)\n", static_cast<unsigned long>(millis()), state_->tgPendingRede ? 1 : 0,
                    state_->tgPending2 ? 1 : 0);
   }
}

void TelegramNotifier::abortSequence(const char *reason) {
   const uint32_t tDone = millis();
   const uint32_t total = static_cast<uint32_t>(tDone - seqStartMillis_);

   Serial.printf("[%lu] TG: sequencia ABORTADA motivo=%s fase=%s error_code=%d fatal=%s total=%lums\n", static_cast<unsigned long>(tDone), reason,
                 tgPhaseName(state_->tgPhase), telegram_->lastErrorCode(), telegram_->lastErrorFatal() ? "sim" : "nao",
                 static_cast<unsigned long>(total));

   // The current direction is marked as handled so the loop does not immediately restart the
   // same doomed sequence (a returnPending or a coalesced pending would re-arm it forever).
   // Nothing is claimed as delivered: Telegram reflects it on the next real transition.
   state_->tgNotifiedRede = state_->power.redeDisponivel;
   state_->tgPhase = TG_PHASE_NONE;
   state_->tgForceNotify = false;
   // A fila inteira e' descartada junto com a sequencia: insistir nos mesmos avisos num chat que a API
   // esta recusando nao levaria a nada (o ThingsBoard guarda o par no historico).
   state_->tgPending = false;
   state_->tgPending2 = false;
   // Achado F40: os snapshots morrem junto com a fila inteira.
   state_->tgPendingPowerValid = false;
   state_->tgPendingPower = PowerState{};
   state_->tgPending2PowerValid = false;
   state_->tgPending2Power = PowerState{};
   eventPowerValid_ = false;

   save();
}

void TelegramNotifier::stepDelOld() {
   // Only clear an id once the deletion was resolved: Telegram confirmed it, the message was
   // already gone, or Telegram refused it permanently (message older than 48 h / bot without
   // can_delete_messages). An outright refusal used to keep the sequence parked in DEL_OLD
   // forever - and with it the getUpdates() poll, so /reboot and /ota went dead while
   // ThingsBoard kept working. A transient failure still keeps the id and the phase.
   //
   // Achado F34: SO' o sticker da FALTA e' apagado aqui. A exclusao do sticker de RETORNO anterior saiu
   // do caminho critico do aviso: ela nao e' necessaria para o "FALTOU LUZ!" sair e, em 09/12/2026
   // 19:31, custou 12,3 s (NO_DATA_TIMEOUT de 6,6 s + espera de 3 s + nova tentativa de 2,7 s) entre a
   // confirmacao da queda (59,9 s) e o sticker do aviso (81,9 s). O id fica em retDeletePendingId e
   // serviceStickerCleanup() o resolve quando a sequencia terminar.
   const int32_t fallTarget = state_->lastFallStickerId;
   bool fallDeleted = false;
   if (!resolveStickerDelete(state_->lastFallStickerId, "DEL_FALL", &fallDeleted)) {
      return;
   }
   retireStickerEvent(state_->fallMaint, fallTarget, fallDeleted);

   state_->tgPhase = TG_PHASE_SEND_FALL;
   save();
}

bool TelegramNotifier::serviceStickerCleanup() {
   if (state_ == nullptr || telegram_ == nullptr) {
      return true;
   }

   if (state_->retDeletePendingId <= 0) {
      return true; // nada pendente
   }

   // Nunca no meio de uma sequencia: a ordem no chat (aviso -> espelho) e o heap do TLS sao dela.
   if (state_->tgPhase != TG_PHASE_NONE) {
      return true;
   }

   if (WiFi.status() != WL_CONNECTED) {
      return true; // sem link nao ha o que tentar; o id continua persistido
   }

   const int32_t target = state_->retDeletePendingId;

   // O slot do RETORNO pode ja' ter sido reutilizado por um RETORNO novo: nesse caso o evento atual NAO
   // pode ser aposentado (perderia a associacao sticker <-> texto dele). O sticker antigo simplesmente
   // fica no chat.
   const bool slotIsTarget = (state_->returnMaint.stickerId == target);

   bool deleted = false;
   if (!resolveStickerDelete(state_->retDeletePendingId, "DEL_RET", &deleted)) {
      return false; // transitorio: o id continua persistido e o chamador agenda a nova tentativa
   }

   if (slotIsTarget) {
      retireStickerEvent(state_->returnMaint, target, deleted);
   }

   state_->retDeletePendingId = 0;
   save();
   return true;
}

bool TelegramNotifier::resolveStickerDelete(int32_t &id, const char *label, bool *deleted) {
   if (id <= 0) {
      Serial.printf("[%lu] TG: %s skip id=0\n", static_cast<unsigned long>(millis()), label);
      if (deleted != nullptr) {
         *deleted = true; // nothing to delete
      }
      return true;
   }

   const int32_t target = id;
   const uint32_t tDel = millis();

   Serial.printf("[%lu] TG: %s inicio id=%ld\n", static_cast<unsigned long>(millis()), label, static_cast<long>(target));

   // Achado F41: stickers/textos da FALTA/RETORNO vivem SEMPRE no chat principal.
   const Telegram::DeleteResult result = telegram_->deleteMessage(target, Telegram::TgDest::Main);

   const char *verdict = "FALHA";

   switch (result) {
      case Telegram::DeleteResult::Deleted:
         verdict = "OK";
         break;
      case Telegram::DeleteResult::NotFound:
         verdict = "JA_INEXISTENTE";
         break;
      case Telegram::DeleteResult::Impossible:
         verdict = "IMPOSSIVEL";
         break;
      case Telegram::DeleteResult::Failed:
         break;
   }

   Serial.printf("[%lu] TG: %s resultado=%s id=%ld duracao=%lums\n", static_cast<unsigned long>(millis()), label, verdict, static_cast<long>(target),
                 static_cast<unsigned long>(millis() - tDel));

   if (result == Telegram::DeleteResult::Failed) {
      return false; // keep the id persisted and stay in the phase; retried later
   }

   if (result == Telegram::DeleteResult::Impossible) {
      // The old sticker stays in the chat (Telegram will never delete it), but the sequence
      // must go on: blocking here also blocked the command poll.
      Serial.printf("[%lu] TG: %s descartado sem apagar (exclusao impossivel) id=%ld\n", static_cast<unsigned long>(millis()), label,
                    static_cast<long>(target));
   }

   // The sticker is actually gone only when Telegram deleted it or reported it already missing;
   // a permanent refusal leaves it in the chat.
   if (deleted != nullptr) {
      *deleted = (result != Telegram::DeleteResult::Impossible);
   }

   id = 0;
   save();
   return true;
}

void TelegramNotifier::stepSendFall() {
   int32_t messageId = 0;
   uint32_t dateEpoch = 0;

   const uint32_t tSend = millis();

   Serial.printf("[%lu] TG: SEND_FALL inicio\n", static_cast<unsigned long>(tSend));

   const bool ok = telegram_->sendSticker(TELEGRAM_OLI_STICKER, messageId, dateEpoch, Telegram::TgDest::Main);

   Serial.printf("[%lu] TG: SEND_FALL resultado=%s message_id=%ld duracao=%lums\n", static_cast<unsigned long>(millis()), ok ? "OK" : "FALHA",
                 static_cast<long>(messageId), static_cast<unsigned long>(millis() - tSend));

   if (!ok) {
      return; // retry later
   }

   state_->lastFallStickerId = messageId;

   // Achado F34: o sticker de RETORNO anterior NAO e' apagado antes do aviso e nao perde o id - ele passa
   // para a exclusao ADIADA (serviceStickerCleanup), que roda com a sequencia terminada. Antes o id era
   // zerado aqui, portanto a limpeza tinha de acontecer dentro do DEL_OLD, no caminho critico do aviso.
   if (state_->lastReturnStickerId > 0 && state_->retDeletePendingId <= 0) {
      state_->retDeletePendingId = state_->lastReturnStickerId;
   }

   state_->lastReturnStickerId = 0;

   // A new FALTA event starts its own maintenance cycle from the API-confirmed send instant.
   // DEL_OLD already retired the previous slots into the edit queue, so these slots are free.
   state_->fallMaint = StickerEvent{};
   state_->fallMaint.stickerId = messageId;
   state_->fallMaint.sentEpoch = dateEpoch;
   state_->fallMaint.state = static_cast<uint8_t>(StickerMaintState::Waiting);

   state_->tgPhase = TG_PHASE_TEXT_FALL;
   save();
}

void TelegramNotifier::stepTextFall() {
   const uint32_t tText = millis();

   Serial.printf("[%lu] TG: TEXT_FALL inicio\n", static_cast<unsigned long>(millis()));

   // Achado F35: o texto do aviso leva a faixa de estado no FIM, na MESMA mensagem.
   // Achado F40: a faixa e' o SNAPSHOT DO EVENTO (congelado no startSequence a partir da fila
   // persistida), nao o estado do envio - a rede pode ter voltado entre a confirmacao e este
   // texto, e era exatamente isso que pintava um "FALTOU LUZ!" com a faixa da rede restaurada
   // (medido em 25/12/2026 12:28). A mensagem continua sendo uma so', sem requisicao extra.
   const String base = buildMessage(false);

   int32_t textId = 0;
   const bool ok = telegram_->sendText(withVisualBand(base, eventBandState()), textId, Telegram::TgDest::Main);

   Serial.printf("[%lu] TG: TEXT_FALL resultado=%s message_id=%ld duracao=%lums\n", static_cast<unsigned long>(millis()), ok ? "OK" : "FALHA",
                 static_cast<long>(textId), static_cast<unsigned long>(millis() - tText));

   if (!ok) {
      return;
   }

   // Record the association so the text can be simplified once the sticker is deleted. A FALTA nao tem
   // duracao: o texto cabe em StickerEvent::shortText e o armazenamento longo nao e' usado.
   state_->fallMaint.textId = textId;
   buildShortText(false, state_->fallMaint.shortText, sizeof(state_->fallMaint.shortText));

   adoptVisualBand(textId);

   finishSequence(false);
}

void TelegramNotifier::stepSendRet() {
   int32_t messageId = 0;
   uint32_t dateEpoch = 0;

   const uint32_t tSend = millis();

   Serial.printf("[%lu] TG: SEND_RET inicio\n", static_cast<unsigned long>(tSend));

   const bool ok = telegram_->sendSticker(TELEGRAM_HUNO_STICKER, messageId, dateEpoch, Telegram::TgDest::Main);

   Serial.printf("[%lu] TG: SEND_RET resultado=%s message_id=%ld duracao=%lums\n", static_cast<unsigned long>(millis()), ok ? "OK" : "FALHA",
                 static_cast<long>(messageId), static_cast<unsigned long>(millis() - tSend));

   if (!ok) {
      return;
   }

   state_->lastReturnStickerId = messageId;

   // A new RETORNO event starts its own maintenance cycle (the FALTA slot is preserved).
   state_->returnMaint = StickerEvent{};
   state_->returnMaint.stickerId = messageId;
   state_->returnMaint.sentEpoch = dateEpoch;
   state_->returnMaint.state = static_cast<uint8_t>(StickerMaintState::Waiting);

   state_->tgPhase = TG_PHASE_TEXT_RET;
   save();
}

void TelegramNotifier::stepTextRet() {
   const uint32_t tText = millis();

   Serial.printf("[%lu] TG: TEXT_RET inicio\n", static_cast<unsigned long>(tText));

   // Diagnostico: a duracao so' existe quando a FALTA que abriu a janela tem instante comparavel.
   char duration[24];
   const bool hasDuration = formatEventElapsed(state_->lastFallTs, state_->tgTimestamp, duration, sizeof(duration));

   Serial.printf("[%lu] TG: TEXT_RET duracao da queda=%s\n", static_cast<unsigned long>(millis()), hasDuration ? duration : "desconhecida");

   // Achado F35: a faixa dos LEDs vai no FIM do texto do RETORNO (uma mensagem so'), inclusive com a
   // duracao da queda antes dela.
   // Achado F40: como na FALTA, a faixa e' o SNAPSHOT DO EVENTO congelado na sua confirmacao (o
   // instante da volta), nao o estado do envio - uma nova queda entre a volta e este texto nao
   // pode mais pintar um "A LUZ VOLTOU!" com a faixa do apogao.
   const String base = buildMessage(true);

   int32_t textId = 0;
   const bool ok = telegram_->sendText(withVisualBand(base, eventBandState()), textId, Telegram::TgDest::Main);

   Serial.printf("[%lu] TG: TEXT_RET resultado=%s message_id=%ld duracao=%lums\n", static_cast<unsigned long>(millis()), ok ? "OK" : "FALHA",
                 static_cast<long>(textId), static_cast<unsigned long>(millis() - tText));

   if (!ok) {
      return;
   }

   // Record the association so the text can be simplified once the sticker is deleted. O texto do
   // RETORNO carrega a duracao da queda e NAO cabe nos 44 B de StickerEvent::shortText: a copia longa
   // vai para o armazenamento proprio (indexado pelo textId) e o shortText guarda a versao truncada
   // como fallback.
   state_->returnMaint.textId = textId;

   char longText[STICKER_LONG_TEXT_MAX];
   buildShortText(true, longText, sizeof(longText));

   // Copia CURTA (fallback) em StickerEvent::shortText: o campo tem STICKER_SHORT_TEXT_MAX e o texto
   // longo nao cabe. O truncamento e' EXPLICITO com "%.*s" (um "%s" direto geraria o aviso
   // -Wformat-truncation do toolchain do ESP32); a versao integra esta em longTexts.
   snprintf(state_->returnMaint.shortText, sizeof(state_->returnMaint.shortText), "%.*s",
            static_cast<int>(sizeof(state_->returnMaint.shortText) - 1), longText);

   if (!state_->longTexts.put(textId, longText)) {
      Serial.printf("[%lu] TG: textos longos cheios; entrada mais antiga descartada (dropped=%u)\n", static_cast<unsigned long>(millis()),
                    static_cast<unsigned>(state_->longTexts.dropped));
   }

   adoptVisualBand(textId);

   finishSequence(true);
}

String TelegramNotifier::buildMessage(bool returnOfEnergy) const {
   const char *adjective = TG_ADJECTIVES[state_->tgAdjectiveIndex % TG_ADJECTIVE_COUNT];
   const char *person = returnOfEnergy ? "Huno" : "Oliver";
   const char *verb = returnOfEnergy ? TG_RETURN_VERBS[state_->tgVerbIndex % TG_RETURN_VERB_COUNT]
                                     : TG_FAILURE_VERBS[state_->tgVerbIndex % TG_FAILURE_VERB_COUNT];
   const char *text = returnOfEnergy ? "<b>A LUZ VOLTOU!</b>" : "<b>FALTOU LUZ!</b>";
   const char *emoji = returnOfEnergy ? EMOJI_RETURN : EMOJI_FALL;

   char when[40];

   if (state_->tgTimestamp.kind == TsKind::Epoch) {
      TimeSource::formatBrasilia(state_->tgTimestamp.value, when, sizeof(when));
   } else {
      snprintf(when, sizeof(when), "horário desconhecido");
   }

   // Duracao total da queda: so' no RETORNO e so' quando os dois instantes sao comparaveis (o RETORNO
   // reconstruido no boot sem a FALTA desta sessao/estado persistido nao tem janela para medir). A linha
   // segue o padrao das anteriores (emoji + espaco + conteudo): "⏳ Queda: 3d 20h 36m 59s".
   //
   // O rotulo e' "Queda:", nao "Duracao:" (pedido de produto, 14/12/2026): a palavra diz O QUE foi medido
   // (quanto tempo a energia ficou fora), sem repetir o nome do formato.
   char outage[56] = {0};

   if (returnOfEnergy) {
      char duration[24];

      if (formatEventElapsed(state_->lastFallTs, state_->tgTimestamp, duration, sizeof(duration))) {
         snprintf(outage, sizeof(outage), "\n%s Queda: %s", EMOJI_HOURGLASS, duration);
      }
   }

   char buffer[360];
   snprintf(buffer, sizeof(buffer), "O %s Sr. %s %s:\n%s %s %s\n%s %s%s", adjective, person, verb, emoji, text, emoji, EMOJI_CLOCK, when, outage);

   return String(buffer);
}

String TelegramNotifier::withVisualBand(const String &base, const PowerState &s) const {
   char band[VISUAL_BAND_MAX];
   visualLine(s, band, sizeof(band));

   char text[VISUAL_CARRIER_BASE_MAX + VISUAL_BAND_MAX + 2];
   composeVisualText(base.c_str(), band, text, sizeof(text));

   return String(text);
}

// O estado que a faixa DESTE aviso publica (achado F40): o snapshot do evento capturado no
// startSequence; sem ele (evento herdado de uma imagem pre-2.1.6, ou fase retomada sem o
// startSequence ter rodado nesta sessao) o estado guardado na fila; e, em ultimo caso, o estado
// atual - o comportamento antigo, so' para nao publicar uma faixa inventada.
PowerState TelegramNotifier::eventBandState() const {
   if (eventPowerValid_) {
      return eventPower_;
   }

   if (state_->tgPendingPowerValid) {
      return state_->tgPendingPower;
   }

   return state_->power;
}

void TelegramNotifier::adoptVisualBand(int32_t messageId) {
   // A faixa que este aviso publicou e' a ULTIMA linha do chat, independentemente de a resposta da API ter
   // trazido o message_id. Ele e' DIAGNOSTICO (nada e' editado nem apagado por causa dele), portanto uma
   // resposta ok=true sem id nao pode deixar o espelho para tras: sem esta atualizacao uma faixa AVULSA
   // igual a que acabou de sair no aviso seria publicada logo depois, repetindo a faixa anterior - o
   // criterio que a faixa avulsa precisa observar (mesmo quando a anterior veio no boot ou num aviso).
   if (messageId > 0) {
      // Retrocesso de 11/12/2026: esta mensagem passa a ser a ULTIMA faixa do chat e nada mais. Ela nao e'
      // reeditada por transicoes seguintes (uma edicao nao notifica o grupo) e nenhuma faixa anterior e'
      // apagada - as faixas ficam no chat como historico. A unica excecao continua sendo a reducao dos 36 h,
      // que substitui o TEXTO do aviso e leva junto a faixa que viajava nele.
      state_->lastVisualMessageId = messageId;
   }

   // A faixa do aviso mostra o SNAPSHOT DO EVENTO (achado F40), que pode ser MAIS VELHO que o
   // estado atual (a rede voltou enquanto o aviso saia). So' quando ela ja' mostra o estado atual
   // e' que tudo o que esperava na fila visual esta' superado (achado F36) e a fila e' dispensada;
   // havendo estado mais novo, a fila FICA: serviceVisualNotice() publica o estado atual como faixa
   // avulsa logo depois desta sequencia - e o historico cronologico continua nos avisos e no TB.
   const PowerState band = eventBandState();
   if (samePowerState(band, state_->power)) {
      state_->visualQueue.clear();
   }

   // O espelho do chat em main.cpp precisa saber que a linha enviada foi esta (achado F36): sem isso uma
   // transicao que voltasse ao estado da faixa anterior seria descartada como duplicata.
   publishedBand_ = band;
   publishedBandValid_ = true;
}

bool TelegramNotifier::takePublishedBand(PowerState &out) {
   if (!publishedBandValid_) {
      return false;
   }

   publishedBandValid_ = false;
   out = publishedBand_;

   return true;
}

void TelegramNotifier::retireStickerEvent(StickerEvent &slot, int32_t targetId, bool deleted) {
   const bool matches = (targetId > 0 && slot.stickerId == targetId);
   const bool editOwed = (slot.textId > 0 && slot.state != static_cast<uint8_t>(StickerMaintState::Done) &&
                          slot.state != static_cast<uint8_t>(StickerMaintState::None));

   // Keep the association before the slot is reused: a slot already awaiting its edit, or a
   // sticker DEL_OLD just removed, moves into the persisted edit queue. A sticker Telegram refused
   // to delete (still present in the chat) is NOT simplified.
   if (editOwed && (slot.state == static_cast<uint8_t>(StickerMaintState::EditPending) || (deleted && matches))) {
      StickerEvent job = slot;
      job.stickerId = 0;
      job.state = static_cast<uint8_t>(StickerMaintState::EditPending);
      job.nextAttemptEpoch = 0;

      if (!state_->editQueue.push(job)) {
         Serial.printf("[%lu] TG: fila de edicoes cheia; edicao mais antiga coalescida (dropped=%u)\n", static_cast<unsigned long>(millis()),
                       static_cast<unsigned>(state_->editQueue.dropped));
      }
   }

   slot = StickerEvent{};
}

void TelegramNotifier::buildShortText(bool returnOfEnergy, char *out, size_t outSize) const {
   char when[24];

   if (state_->tgTimestamp.kind == TsKind::Epoch) {
      TimeSource::formatBrasilia(state_->tgTimestamp.value, when, sizeof(when));
   } else {
      snprintf(when, sizeof(when), "horário desconhecido");
   }

   // No RETORNO a duracao total da queda acompanha o texto ("... após 3d 20h 36m 59s"), inclusive
   // depois de o sticker ser apagado e a mensagem ser simplificada.
   char duration[24];
   const bool hasDuration = returnOfEnergy && formatEventElapsed(state_->lastFallTs, state_->tgTimestamp, duration, sizeof(duration));

   if (hasDuration) {
      snprintf(out, outSize, "%sEnergia voltou em %s, após %s", EMOJI_RETURN, when, duration);
   } else {
      snprintf(out, outSize, "%sEnergia %s em %s", returnOfEnergy ? EMOJI_RETURN : EMOJI_FALL, returnOfEnergy ? "voltou" : "caiu", when);
   }
}

int TelegramNotifier::nextIndex(int *order, size_t count, size_t &position) {
   // The algorithm now lives in include/tg_random.h (pure, host-tested). `random()` is the only
   // platform dependency left, and it is injected here.
   auto rng = [](long n) -> long { return random(n); };

   return tgNextCycleIndex(order, count, position, rng);
}

void TelegramNotifier::shuffle(int *order, size_t count) {
   auto rng = [](long n) -> long { return random(n); };

   tgShuffle(order, count, rng);
}