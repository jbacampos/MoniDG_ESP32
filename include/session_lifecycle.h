#pragma once

// Etapa 7 - ciclo de vida do TsKind entre sessoes.
//
// TsKind tem tres estados e a fronteira entre eles e exatamente o reboot:
//
//   - SessionMillis: millis() da sessao ATUAL. Resolvivel contra a referencia NTP desta sessao
//     (resolveSessionTimestamp em types.h), e SOMENTE nesta sessao.
//   - LostSession: millis() de uma sessao ANTERIOR. Depois de um reboot millis() recomeca do zero,
//     entao resolver esse valor contra a referencia NTP nova produziria uma epoca que nunca
//     existiu (um "epoch inventado" do passado). Por isso o carimbo e rebaixado no boot, ANTES de
//     qualquer tentativa de resolucao.
//   - Epoch: instante absoluto. Nao se mexe, nem no boot, nem ao sincronizar.
//
// O rebaixamento preserva value/subsecond bit a bit: o INSTANTE nunca e perdido, apenas sua
// resolubilidade. E a mesma regra que o Monitora_DG aplica em setup() a alive.timestamp,
// tgTimestamp e redeFailStarted; aqui ela fica numa funcao pura, coberta pelo harness host, para
// que a decisao nao dependa de releitura do firmware de origem.
//
// CONTRATO DO CHAMADOR: o Timestamp nao guarda de qual sessao veio - so o seu TsKind. Portanto
// demote*() rebaixa incondicionalmente qualquer SessionMillis que receba, e o chamador e quem
// garante que apenas carimbos LIDOS DO ARMAZENAMENTO (de um boot anterior) passem por aqui, antes
// de a sessao atual criar os seus proprios (setup() rebaixa antes de adoptBaseline()).
//
// Deliberadamente NAO inclui <Arduino.h>: o mesmo header compila no firmware e no host.

#include "types.h"

// Rebaixa um carimbo de sessao para LostSession. Retorna true quando havia o que rebaixar (sinal
// de que state.bin precisa ser regravado). Idempotente: uma segunda passada retorna false.
inline bool demoteSessionTimestamp(Timestamp &ts) {
   if (ts.kind != TsKind::SessionMillis) {
      return false;
   }

   ts.kind = TsKind::LostSession;
   return true;
}

// Aplica o rebaixamento a todos os carimbos persistidos que um reboot transforma em sessao
// anterior. Retorna true quando state.bin precisa ser reescrito.
inline bool demotePersistedSessionTimestamps(PersistedState &state) {
   bool changed = false;

   if (demoteSessionTimestamp(state.alive.timestamp)) {
      changed = true;
   }

   if (demoteSessionTimestamp(state.tgTimestamp)) {
      changed = true;
   }

   // Instante da ultima FALTA confirmada (duracao do RETORNO): e' um instante real do evento, entao
   // segue a mesma regra dos outros carimbos. `value == 0` e' o marcador de "nunca houve FALTA" (o
   // campo e' zerado nos resets), e um campo nunca usado nao deve forcar regravacao do state.bin.
   if (state.lastFallTs.value != 0 && demoteSessionTimestamp(state.lastFallTs)) {
      changed = true;
   }

   // Segundo evento da fila de avisos FALTA/RETORNO (achado F11): mesma regra, senao um RETORNO
   // enfileirado antes do reboot seria resolvido contra a referencia NTP errada. So' vale quando ha
   // um evento na segunda posicao: uma posicao vazia nao carrega instante nenhum.
   if (state.tgPending2 && demoteSessionTimestamp(state.tgPending2Ts)) {
      changed = true;
   }

   if (demoteSessionTimestamp(state.redeFailStarted)) {
      changed = true;
   }

   // Instante da ultima mudanca do estado composto (linha "Estado inalterado por ..." do /s): mesma regra
   // dos outros carimbos. `value == 0` = desconhecido (nunca preenchido), e um campo assim nao deve forcar
   // regravacao do state.bin. Um Epoch NAO e' tocado: a duracao continua valendo entre reinicios.
   if (state.powerSince.value != 0 && demoteSessionTimestamp(state.powerSince)) {
      changed = true;
   }

   return changed;
}
