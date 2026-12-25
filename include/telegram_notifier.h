#pragma once

#include <Arduino.h>

#include "types.h"

class Telegram;
class StateStore;

// Reconciles the Telegram state. Telegram is NOT a history: it only ever has to
// reflect the current redeDisponivel state (ThingsBoard keeps the full history).
class TelegramNotifier {
public:
   static constexpr size_t kAdjectiveCount = 94;
   static constexpr size_t kFailureVerbCount = 17;
   static constexpr size_t kReturnVerbCount = 17;

   void begin(Telegram *telegram, StateStore *store, PersistedState *state);

   // A confirmed redeDisponivel transition during normal operation. `eventPower` is the composite
   // state FROZEN at the confirmation instant (achado F40): for a FALTA it is persisted.power at the
   // end of the grace window (ATS already settled); for a RETORNO, the transition's own state. It
   // travels with the event so the band inside the notice shows the EVENT's state, never whatever
   // the installation happens to be doing when the text is finally sent.
   void onRedeTransition(const Timestamp &ts, const PowerState &eventPower);

   // A RETORNO reconstructed at boot (case C). The reboot rule has priority over
   // the plain coalescing, so this is forced. `eventPower` is the state observed at this boot.
   void onBootReturnReconstruction(const Timestamp &ts, const PowerState &eventPower);

   // Runs at most one delivery step when Telegram is reachable.
   void update();

   // Achado F36 (10/12/2026): a faixa publicada DENTRO do aviso tambem e' uma linha do chat. `main.cpp`
   // mantem um espelho em RAM (`lastVisualState`) do que a ultima faixa mostra, para nao publicar uma
   // duplicata; sem esta informacao o espelho ficava com o estado da ultima faixa e uma transicao que
   // voltasse exatamente aquele estado era descartada como duplicata - a faixa do aviso ficava para
   // tras (medido no ensaio de 10/12/2026: o ultimo RETORNO nao atualizou a faixa). Devolve o estado da
   // faixa publicada desde a ultima consulta; RAM only (um reboot publica o estado atual no aviso de boot).
   bool takePublishedBand(PowerState &out);

   // Exclusao ADIADA do sticker de RETORNO da queda anterior (achado F34). Apagar esse sticker nao e'
   // necessario para o aviso da FALTA nova sair, mas no ensaio de 09/12/2026 19:31 essa exclusao ficou
   // entre a confirmacao da queda e o "FALTOU LUZ!" por 12,3 s (NO_DATA_TIMEOUT + retry). Aqui ela roda
   // so' com a sequencia terminada e fora do caminho critico. No-op quando nao ha id pendente.
   //
   // Devolve true quando nao ha nada pendente ou a exclusao foi resolvida; false SO' numa falha
   // transitoria, para o chamador agendar a proxima tentativa (sem isso o id pendente seria tentado em
   // todo passo do loop - cada tentativa e' um HTTPS bloqueante).
   bool serviceStickerCleanup();

private:
   Telegram *telegram_ = nullptr;
   StateStore *store_ = nullptr;
   PersistedState *state_ = nullptr;

   int adjectiveOrder_[kAdjectiveCount]{};
   int failureOrder_[kFailureVerbCount]{};
   int returnOrder_[kReturnVerbCount]{};

   size_t adjectivePosition_ = kAdjectiveCount;
   size_t failurePosition_ = kFailureVerbCount;
   size_t returnPosition_ = kReturnVerbCount;

   // Diagnostic-only: millis() when the current Telegram sequence started.
   // Never persisted, never used for control flow.
   uint32_t seqStartMillis_ = 0;

   // Achado F36: estado da faixa que o ultimo aviso publicou (RAM only, consumido por takePublishedBand()).
   // Atualizado SEMPRE que o aviso foi confirmado; o message_id e' que pode faltar numa resposta anomala
   // (ok=true sem id), e ele e' apenas diagnostico.
   PowerState publishedBand_{};
   bool publishedBandValid_ = false;

   // Achado F40: snapshot do evento em curso, capturado no startSequence() (o texto pode sair
   // minutos depois, ou depois de um reboot retomar a fase - nesse caso vem do campo persistido).
   // RAM only: a fonte duravel e' PersistedState::tgPendingPower(+Valid).
   PowerState eventPower_{};
   bool eventPowerValid_ = false;

   // Retry gate, RAM only (a reboot resumes the persisted phase and retries immediately).
   // It keeps a failing step from being repeated on every loop pass: nextAttemptMillis_ is the
   // earliest instant the step may run again, stepAttempts_ counts the consecutive failures of
   // the phase in stepPhase_ and retryDelayMs_ is the delay in use (reported in the log).
   uint32_t nextAttemptMillis_ = 0;
   uint16_t stepAttempts_ = 0;
   uint32_t retryDelayMs_ = 0;
   uint8_t stepPhase_ = TG_PHASE_NONE;
   bool retryPending_ = false;

   // Applies the backoff curve, honours Telegram's retry_after and abandons the sequence when
   // the attempt budget of the current step is exhausted. `connectDurationMs` is how long the failed
   // step spent in DNS + TLS handshake (`Telegram::lastConnectDurationMs()`): a dead route jumps
   // straight to the cap (achado F15), while a slow reply from the server keeps the short curve
   // (achado F17).
   void scheduleRetry(uint32_t connectDurationMs);

   void save();
   void startSequence();
   void pickIndices(bool returnOfEnergy);
   void finishSequence(bool deliveredValue);
   // Gives up on the current sequence after an error no retry can fix, leaving the state
   // consistent (phase NONE, nothing pending) so the loop and the command poll resume.
   void abortSequence(const char *reason);

   void stepDelOld();
   // Resolves one persisted sticker id: true when it no longer blocks (deleted, already gone or
   // permanently refused); false only for a transient failure. `deleted` (optional) reports
   // whether the sticker is actually GONE (deleted or already missing) as opposed to refused.
   bool resolveStickerDelete(int32_t &id, const char *label, bool *deleted = nullptr);
   void stepSendFall();
   void stepTextFall();
   void stepSendRet();
   void stepTextRet();

   // Moves a slot's still-owed text edit into the persisted edit queue (the slot is about to be
   // reused by a newer event) and clears the slot. Never loses the sticker<->text association.
   void retireStickerEvent(StickerEvent &slot, int32_t targetId, bool deleted);

   // Achado F35: o aviso FALTA/RETORNO e' publicado com a faixa dos LEDs no FIM (uma mensagem so').
   // Desde o achado F40, `s` e' o SNAPSHOT DO EVENTO (congelado na confirmacao e persistido com a
   // fila), nunca o estado do instante do envio: uma rede que volta entre a confirmacao e o texto
   // nao pode mais pintar um "FALTOU LUZ!" com a faixa da rede restaurada (medido em 25/12/2026).
   String withVisualBand(const String &base, const PowerState &s) const;

   // O snapshot do evento em curso (achado F40): o guardado na fila quando ele existe; o estado
   // atual como FALLBACK para um evento herdado de uma imagem pre-2.1.6 (snapshot invalido).
   PowerState eventBandState() const;

   // A mensagem recem-publicada passa a ser a ULTIMA faixa do chat: avisa `main.cpp` do estado
   // publicado e guarda o id (DIAGNOSTICO). A fila visual so' e' dispensada quando a faixa do aviso
   // ja' mostra o estado ATUAL (achado F40); havendo estado mais novo, ela fica para a faixa avulsa.
   //
   // O espelho e a fila sao atualizados SEMPRE que o envio foi confirmado, mesmo que a resposta da API nao
   // tenha trazido o message_id. Sem isso uma faixa AVULSA igual a que acabou de sair no aviso seria
   // publicada logo depois - a faixa avulsa nunca pode repetir a faixa anterior, inclusive quando a anterior
   // veio no boot ou num aviso de FALTA/RETORNO.
   //
   // Retrocesso de 11/12/2026: nao existe mais mensagem-ancora. A faixa NAO e' editada por transicoes
   // seguintes (uma edicao nao notifica o grupo) e a faixa antiga NAO e' apagada - ela fica no chat como
   // historico e so' sai junto com o texto do aviso quando este e' reduzido aos 36 h.
   void adoptVisualBand(int32_t messageId);

   String buildMessage(bool returnOfEnergy) const;
   // Texto substituto do evento atual em state_->tgTimestamp (instante original, nunca o da edicao):
   // "<emoji>Energia caiu/voltou em dd/mm/yyyy hh:mm[, após <duracao>]". Preenche `out` (sempre NUL) para
   // o chamador guardar tanto a copia curta de StickerEvent::shortText quanto a longa (com a duracao da
   // queda) em PersistedState::longTexts.
   void buildShortText(bool returnOfEnergy, char *out, size_t outSize) const;

   int nextIndex(int *order, size_t count, size_t &position);
   void shuffle(int *order, size_t count);
};