#pragma once

// Pure decision for the visual state line (no Arduino, no network, no allocation), so it is
// covered by the host tests in test/host together with the rest of the pure logic.
//
// The queue itself lives in types.h (VisualQueue), because it is persisted inside PersistedState;
// this header only answers whether a queued confirmed transition is waiting to be sent.

#include <stdint.h>

#include "tg_transport.h"
#include "types.h"

// What the visual channel should send next.
enum class VisualSendKind : uint8_t {
   None,      // nothing queued
   RealChange // a queued confirmed transition: normal notification
};

inline VisualSendKind visualNextSend(bool queueEmpty) {
   return queueEmpty ? VisualSendKind::None : VisualSendKind::RealChange;
}

// O que fazer com um estado que espera a linha visual (achado F33, 09/12/2026 19:00).
enum class VisualEnqueuePlan : uint8_t {
   Skip,   // nada a fazer: a fila esta' vazia e o chat ja' mostra exatamente este estado
   Append, // entra no FIM da fila (ordem cronologica)
   Prepend // snapshot RETRO-DATADO que precede o que ja' esta' esperando: entra no INICIO
};

// Um estado confirmado entra na fila do espelho de estado (os quatro LEDs). Duas situacoes, uma regra:
//
//  - transicao confirmada agora (`backDated` falso): entra no FIM. A supressao de duplicata vale quando
//    nada esta' pendente (`queueEmpty`), o espelho conhece a ultima linha (`mirrorKnown`) e ela e' este
//    mesmo estado (`mirrorMatches`) - uma transicao que volta a um valor anterior NAO e' duplicata e
//    continua entrando;
//  - snapshot da FALTA (`backDated` verdadeiro): descreve o instante da queda, mas so' e' confirmado depois
//    da carencia (REDE_FAIL_GRACE_MS). Se uma transicao confirmada DURANTE a janela ja' pos um estado MAIS
//    NOVO na fila (`newerQueued`), ele entra no INICIO, mantendo a ordem cronologica - a ultima linha
//    continua sendo o estado atual (medido em 09/12/2026 11:39).
//
// A dispensa do snapshot pela fila vazia (1.7.5, `visualBackDatedAccepted()`) estava ERRADA e foi removida
// no achado F33. Ela supunha "fila vazia => o chat ja' mostra o estado mais recente", o que so' valia
// enquanto o espelho era publicado na hora. Com a espera do F16 (`visualHoldPending`) nada e' enviado
// durante a carencia e a transicao que ABRE a janela (rede 1 -> 0) nunca entra na fila
// (`handleTransition` retorna antes de `enqueueVisual`): na confirmacao, a fila vazia significava
// exatamente o contrario - que a FALTA era a UNICA linha faltando. Medido em 09/12/2026 18:58:
// `snapshot da queda descartado (fila vazia)` -> o chat nunca mostrou o apagao e, no RETORNO, a linha foi
// suprimida como duplicata do espelho velho (`fila=0` no log e `visualMsg` inalterado a sessao inteira).
inline VisualEnqueuePlan visualEnqueuePlan(bool queueEmpty, bool mirrorKnown, bool mirrorMatches, bool backDated, bool newerQueued) {
   if (queueEmpty && mirrorKnown && mirrorMatches) {
      return VisualEnqueuePlan::Skip;
   }

   if (backDated && newerQueued) {
      return VisualEnqueuePlan::Prepend;
   }

   return VisualEnqueuePlan::Append;
}

// O espelho de estado (linha dos LEDs) e' a ULTIMA coisa do chat a ser publicada numa queda - depois do
// sticker e da mensagem, nunca antes.
//
// Medido em 09/12/2026 13:27: a rede caiu, o ATS transferiu a carga e a linha "⚪ ⚪ 🟡 ⚪" entrou no chat
// ~20 s ANTES do "FALTOU LUZ!" (o aviso so' sai quando a carencia de 15 s confirma a queda, e o espelho
// nao sabia esperar). Com a carencia correndo a queda ainda pode ser confirmada; com uma sequencia em voo
// o chat esta' sendo escrito. Nos dois casos a linha espera: a ordem correta e' aviso -> espelho.
//
// A fila visual NAO perde nada nesse intervalo (`enqueueVisual` continua enfileirando): ela e' drenada em
// ordem cronologica assim que a sequencia termina.
inline bool visualHoldPending(bool fallGraceActive, bool sequenceInFlight) {
   return fallGraceActive || sequenceInFlight;
}

// Como a faixa de estado e' publicada (retrocesso de 11/12/2026, ver docs/ETAPA13_CHECKLIST.md secao 20).
//
// Os achados F34/F35 publicavam a faixa como EDICAO de uma mensagem-ancora para nunca duplicar mensagem
// depois de uma resposta perdida. O custo apareceu na bancada: o Telegram NAO notifica uma edicao, entao
// uma mudanca de estado passava em silencio. O modelo atual e' o inverso - cada transicao publica uma
// MENSAGEM NOVA (que notifica) e as faixas anteriores ficam no chat como historico. Logo:
//
//   - nao existe mais "mensagem-ancora" a proteger: a fila e' limpa quando a mensagem e' publicada;
//   - a unica ambiguidade que sobra e' de TRANSPORTE: o pedido saiu inteiro e a resposta nao chegou. Nesse
//     caso o Telegram provavelmente publicou a faixa e o `message_id` e' desconhecido; repetir criaria uma
//     SEGUNDA mensagem igual (foi exatamente o defeito medido em 09/12/2026 19:31), entao ela conta como
//     publicada com log explicito.
enum class VisualBandOutcome : uint8_t {
   Published,  // a mensagem foi confirmada: fila limpa e espelho atualizado
   Ambiguous,  // saiu inteira sem resposta: conta como publicada (repetir duplicaria), mas fica registrado
   Retry,      // falha transitoria: a fila e' mantida para a proxima tentativa
   Abandon     // erro fatal da API (token/chat/direito): nada sera' entregue neste boot
};

inline VisualBandOutcome visualBandOutcome(bool sent, TgTransport transport, bool fatalError) {
   if (sent) {
      return VisualBandOutcome::Published;
   }

   if (transport == TgTransport::Ambiguous) {
      return VisualBandOutcome::Ambiguous;
   }

   return fatalError ? VisualBandOutcome::Abandon : VisualBandOutcome::Retry;
}

// Janela de coalescencia da faixa: enquanto a ultima transicao aceita na fila for recente, a faixa espera.
// E' o que transforma "offgrid desliga (0 s)" + "gerador entra (2 s)" numa unica mensagem com o estado
// final, em vez de duas mensagens quase iguais - e o que impede uma rajada do ATS de virar rajada de
// mensagens num grupo que aceita 20 por minuto. Overflow-safe (subtracao em int32).
inline bool visualBandQuietElapsed(uint32_t now, uint32_t lastQueuedAt, uint32_t windowMs) {
   return static_cast<int32_t>(now - (lastQueuedAt + windowMs)) >= 0;
}
