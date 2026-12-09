#pragma once

// Pure decision for the visual state line (no Arduino, no network, no allocation), so it is
// covered by the host tests in test/host together with the rest of the pure logic.
//
// The queue itself lives in types.h (VisualQueue), because it is persisted inside PersistedState;
// this header only answers whether a queued confirmed transition is waiting to be sent.

#include <stdint.h>

#include "types.h"

// What the visual channel should send next.
enum class VisualSendKind : uint8_t {
   None,      // nothing queued
   RealChange // a queued confirmed transition: normal notification
};

inline VisualSendKind visualNextSend(bool queueEmpty) {
   return queueEmpty ? VisualSendKind::None : VisualSendKind::RealChange;
}

// O snapshot da FALTA e' RETRO-DATADO: ele descreve o instante da queda, mas so' e' confirmado depois da
// carencia (REDE_FAIL_GRACE_MS). Quando a fila ja tem transicoes mais novas esperando, ele entra no
// INICIO (ordem cronologica, e a ultima linha continua sendo o estado atual).
//
// Com a fila VAZIA, porem, o chat ja reflete o estado mais recente e publicar um estado passado faria o
// espelho REGREDIR - medido em 09/12/2026 11:39: "rede disponivel" e "alimentacao pela rede" cairam
// juntas (snapshot = tudo apagado), o offgrid foi ligado em seguida e, 15 s depois, o snapshot da queda
// substituiu a linha correta no chat. A API devolve false nesse caso: o snapshot e' HISTORIA
// (ThingsBoard), nao espelho de estado. Sem nenhuma linha enviada ainda (`visualStateKnown` false) ele
// continua sendo a melhor informacao disponivel.
inline bool visualBackDatedAccepted(bool queueEmpty, bool visualStateKnown) {
   return !queueEmpty || !visualStateKnown;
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
