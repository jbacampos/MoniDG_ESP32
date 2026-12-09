#pragma once

#include "types.h"

// Fila dos avisos FALTA/RETORNO ainda NAO entregues ao Telegram (achado F11, 09/12/2026).
//
// O notificador guardava UM evento pendente e derivava a DIRECAO do estado atual no momento do envio.
// Quando a rede caia e voltava inteira dentro de uma indisponibilidade (o caso normal de uma queda de
// Wi-Fi), o RETORNO sobrescrevia o instante da FALTA e o "coalescing" descartava os dois: o operador
// nao recebia nada no chat, mesmo o ThingsBoard tendo o par completo no historico.
//
// Esta fila guarda DIRECAO e INSTANTE de cada evento, em duas posicoes:
//   - a primeira e' o proximo aviso a ser enviado (pending/pendingRede/pendingTs);
//   - a segunda segura o evento seguinte (second/secondRede/secondTs), para que o par FALTA+RETORNO
//     nunca se cancele;
//   - um TERCEIRO evento antes de o chat sair coalesce a segunda posicao: preserva o primeiro e o mais
//     recente. O Telegram nao e' historico (o ThingsBoard guarda a serie completa); o notificador
//     registra no Serial quando isso acontece.
//
// Logica PURA (sem Arduino, sem rede, sem alocacao), coberta pelo harness host. Os campos ficam em
// PersistedState (append no fim), para que uma queda de energia no meio da indisponibilidade nao perca
// os avisos.
struct TgEventQueue {
   bool pending = false;      // ha evento na primeira posicao
   bool pendingRede = false;  // direcao do evento 1 (true = RETORNO)
   Timestamp pendingTs{};     // instante do evento 1
   bool second = false;       // ha evento na segunda posicao
   bool secondRede = false;   // direcao do evento 2
   Timestamp secondTs{};      // instante do evento 2
};

// Enfileira um evento confirmado. `rede` e' o valor de redeDisponivel NO INSTANTE do evento (true =
// RETORNO). Mesma direcao do evento ainda nao entregue apenas atualiza o instante (coalescing de um
// evento repetido, sem sentido mandar dois avisos iguais).
inline TgEventQueue tgEventPush(TgEventQueue q, bool rede, const Timestamp &ts) {
   if (!q.pending) {
      q.pending = true;
      q.pendingRede = rede;
      q.pendingTs = ts;
      return q;
   }

   if (q.pendingRede == rede) {
      q.pendingTs = ts;
      return q;
   }

   // Direcao oposta: o par FALTA/RETORNO tem de sobreviver ate' o chat sair.
   q.second = true;
   q.secondRede = rede;
   q.secondTs = ts;
   return q;
}

// Consome a posicao 1 depois de entregue. `deliveredRede` e' a direcao realmente enviada e
// `currentRede` o estado atual: sem segundo evento, a posicao 1 e' re-armada quando o estado atual
// ainda diverge do que foi entregue (reconciliacao do RETORNO que ficou sem aviso, sem evento novo).
inline TgEventQueue tgEventPop(TgEventQueue q, bool deliveredRede, bool currentRede) {
   if (q.second) {
      q.pending = true;
      q.pendingRede = q.secondRede;
      q.pendingTs = q.secondTs;
      q.second = false;
      q.secondRede = false;
      q.secondTs = Timestamp{};
      return q;
   }

   q.pending = (deliveredRede != currentRede);
   q.pendingRede = currentRede;
   return q;
}
