#pragma once

#include <stddef.h>
#include <stdio.h>

#include "types.h"

// A "faixa de estado": a linha com os quatro LEDs, na ordem fixa (rede disponivel, alimentacao pela rede,
// offgrid, gerador). Circulo branco = sinal apagado; um espaco simples entre eles, sem texto, sem rotulo e
// sem quebra de linha.
//
// Vive num header proprio porque DOIS caminhos a publicam: o espelho do chat (main.cpp) e a mensagem do
// aviso FALTA/RETORNO (telegram_notifier.cpp), que passou a carregar a faixa no fim (achado F35). Logica
// pura (sem Arduino, sem rede, sem alocacao), coberta pelo harness host.
constexpr char LED_REDE_ON[] = "\xF0\x9F\x9F\xA2";      // 🟢 rede disponivel
constexpr char LED_ALIM_REDE_ON[] = "\xF0\x9F\x94\xB5"; // 🔵 alimentacao pela rede
constexpr char LED_OFFGRID_ON[] = "\xF0\x9F\x9F\xA1";   // 🟡 alimentacao pelo offgrid
constexpr char LED_GERADOR_ON[] = "\xF0\x9F\x94\xB4";   // 🔴 alimentacao pelo gerador
constexpr char LED_OFF[] = "\xE2\x9A\xAA";              // ⚪ estado OFF/inativo

// Tamanho maximo da faixa: 4 LEDs (3-4 bytes cada) + 3 espacos + NUL.
constexpr size_t VISUAL_BAND_MAX = 24;

inline void visualLine(const PowerState &s, char *out, size_t outSize) {
   snprintf(out, outSize, "%s %s %s %s", s.redeDisponivel ? LED_REDE_ON : LED_OFF, s.alimentacaoRede ? LED_ALIM_REDE_ON : LED_OFF,
            s.alimentacaoOffgrid ? LED_OFFGRID_ON : LED_OFF, s.alimentacaoGerador ? LED_GERADOR_ON : LED_OFF);
}

// Texto publicado no chat: o texto-base (o aviso FALTA/RETORNO, o aviso de boot) e, no FIM, a faixa dos
// LEDs. Sem texto-base o proprio texto e' a faixa (mensagem so' da faixa).
//
// A faixa vai no FIM de proposito: ela continua sendo a ULTIMA coisa do chat (ordem F16) e, quando o aviso
// e' reduzido aos 36 h (sticker apagado + texto simplificado), a faixa sai junto com o texto antigo
// (achado F35) - a mensagem e' uma so'.
inline void composeVisualText(const char *base, const char *band, char *out, size_t outSize) {
   if (base == nullptr || base[0] == '\0') {
      snprintf(out, outSize, "%s", (band != nullptr) ? band : "");
      return;
   }

   snprintf(out, outSize, "%s\n%s", base, (band != nullptr) ? band : "");
}

// A mensagem-ancora da faixa e' utilizavel para uma NOVA edicao? Um id nao basta: e' preciso saber o que
// reescrever nela.
//
//   - faixa avulsa (STANDALONE): o proprio texto e' a faixa, nada mais a preservar;
//   - aviso (ALERT): precisa do texto-base guardado, senao reeditar apagaria o texto do aviso;
//   - kind NONE com id: imagem de um firmware ANTERIOR ao F35, quando `lastVisualMessageId` era sempre uma
//     mensagem so' com os LEDs - vale como faixa avulsa (e o chat nao ganha uma faixa orfa na atualizacao);
//   - texto-base com kind desconhecido: nao arrisca (a faixa e' republicada como mensagem propria).
inline bool visualCarrierUsable(int32_t carrierId, uint8_t carrierKind, const char *base) {
   if (carrierId <= 0) {
      return false;
   }

   const bool hasBase = (base != nullptr && base[0] != '\0');

   if (carrierKind == static_cast<uint8_t>(VISUAL_CARRIER_ALERT)) {
      return hasBase;
   }

   return !hasBase;
}

// A faixa AVULSA anterior (mensagem so' com os LEDs) fica redundante quando OUTRA mensagem passa a carregar
// a faixa - o texto de um aviso FALTA/RETORNO ou o aviso de boot (achado F36). Ela entra na exclusao adiada
// (`visualDeletePendingId`), resolvida por `serviceVisualNotice()`.
//
// Uma faixa dentro de um aviso NAO e' apagada por isso: ela e' historico do chat e sai junto com o texto
// quando o aviso e' reduzido aos 36 h. Um id sem tipo (`VISUAL_CARRIER_NONE`) tambem nao e' apagado: pode
// ser de outro ambiente/historico, e apagar por id num chat diferente atingiria uma mensagem alheia.
inline bool visualSupersededStandalone(int32_t previousId, uint8_t previousKind, int32_t newId) {
   return previousId > 0 && previousId != newId && previousKind == static_cast<uint8_t>(VISUAL_CARRIER_STANDALONE);
}
