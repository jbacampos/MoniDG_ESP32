#pragma once

#include "types.h"

// Fila dos avisos FALTA/RETORNO ainda NAO entregues ao Telegram (achado F11, 09/12/2026).
//
// O notificador guardava UM evento pendente e derivava a DIRECAO do estado atual no momento do envio.
// Quando a rede caia e voltava inteira dentro de uma indisponibilidade (o caso normal de uma queda de
// Wi-Fi), o RETORNO sobrescrevia o instante da FALTA e o "coalescing" descartava os dois: o operador
// nao recebia nada no chat, mesmo o ThingsBoard tendo o par completo no historico.
//
// Esta fila guarda DIRECAO, INSTANTE e (desde o achado F40) o SNAPSHOT DO ESTADO de cada evento,
// em duas posicoes:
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
   bool pendingPowerValid = false; // o snapshot do evento 1 existe (F40; false = imagem pre-2.1.6)
   PowerState pendingPower{};      // estado CONGELADO na confirmacao do evento 1 (achado F40)
   bool second = false;       // ha evento na segunda posicao
   bool secondRede = false;   // direcao do evento 2
   Timestamp secondTs{};      // instante do evento 2
   bool secondPowerValid = false; // o snapshot do evento 2 existe (F40)
   PowerState secondPower{};      // estado CONGELADO na confirmacao do evento 2 (achado F40)

   // TRANSITORIO (nao e' persistido nem lido de PersistedState): true quando ESTE push descartou o evento
   // da segunda posicao, para o chamador registrar no Serial. readEventQueue() monta um struct novo a
   // cada uso, portanto o campo sempre nasce false - ele descreve o push atual, nao um historico.
   bool droppedSecond = false;
};

// Enfileira um evento confirmado. `rede` e' o valor de redeDisponivel NO INSTANTE do evento (true =
// RETORNO) e `eventPower` e' o estado composto CONGELADO nesse mesmo instante (achado F40: e' ele
// que a faixa do aviso vai mostrar, e nao o estado do instante do envio - medido em 25/12/2026
// 12:28, quando um "FALTOU LUZ!" atrasado saiu com a faixa da rede ja' de volta). Mesma direcao do
// evento ainda nao entregue apenas atualiza instante e snapshot (coalescing de um evento repetido,
// sem sentido mandar dois avisos iguais).
inline TgEventQueue tgEventPush(TgEventQueue q, bool rede, const Timestamp &ts, const PowerState &eventPower) {
   if (!q.pending) {
      q.pending = true;
      q.pendingRede = rede;
      q.pendingTs = ts;
      q.pendingPowerValid = true;
      q.pendingPower = eventPower;
      return q;
   }

   if (q.pendingRede == rede) {
      // Terceiro evento alternado (achado F31): FALTA t0 -> RETORNO t1 -> FALTA t2. A primeira posicao
      // continua com FALTA, mas sua direcao agora e' a do evento MAIS NOVO; manter o RETORNO de t1 na
      // segunda posicao faria o chat receber "FALTOU LUZ" (t2) e depois "A LUZ VOLTOU" (t1) - fora de
      // ordem, com duracao invalida, e terminando num estado que NAO e' o atual (apagao). Com duas
      // posicoes e tres eventos, sacrifica-se o do MEIO: o instante final e' o mais recente, a ordem
      // cronologica se mantem e o chat fecha no estado atual. O ThingsBoard guarda o par completo.
      if (q.second) {
         q.second = false;
         q.secondRede = false;
         q.secondTs = Timestamp{};
         q.secondPowerValid = false;
         q.secondPower = PowerState{};
         q.droppedSecond = true;
      }

      q.pendingTs = ts;
      q.pendingPowerValid = true;
      q.pendingPower = eventPower;
      return q;
   }

   // Direcao oposta: o par FALTA/RETORNO tem de sobreviver ate' o chat sair.
   q.second = true;
   q.secondRede = rede;
   q.secondTs = ts;
   q.secondPowerValid = true;
   q.secondPower = eventPower;
   return q;
}

// Consome a posicao 1 depois de entregue. `deliveredRede` e' a direcao realmente enviada,
// `currentRede`/`currentPower` o estado atual: sem segundo evento, a posicao 1 e' re-armada quando
// o estado atual ainda diverge do que foi entregue (reconciliacao do RETORNO que ficou sem aviso,
// sem evento novo), levando o snapshot do estado atual (achado F40).
inline TgEventQueue tgEventPop(TgEventQueue q, bool deliveredRede, bool currentRede, const PowerState &currentPower) {
   if (q.second) {
      q.pending = true;
      q.pendingRede = q.secondRede;
      q.pendingTs = q.secondTs;
      q.pendingPowerValid = q.secondPowerValid;
      q.pendingPower = q.secondPower;
      q.second = false;
      q.secondRede = false;
      q.secondTs = Timestamp{};
      q.secondPowerValid = false;
      q.secondPower = PowerState{};
      return q;
   }

   q.pending = (deliveredRede != currentRede);
   q.pendingRede = currentRede;
   q.pendingPowerValid = true;
   q.pendingPower = currentPower;
   return q;
}
