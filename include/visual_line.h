#pragma once

#include <stddef.h>
#include <stdio.h>

#include "types.h"

// A "faixa de estado": a linha com os quatro LEDs, na ordem fixa (rede disponivel, alimentacao pela rede,
// offgrid, gerador). Circulo branco = sinal apagado; um espaco simples entre eles, sem texto, sem rotulo e
// sem quebra de linha. No FIM vai um caractere invisivel (U+2063), para a bolha ter a largura normal de uma
// mensagem mesmo com os quatro LEDs apagados.
//
// Vive num header proprio porque DOIS caminhos a publicam: o espelho do chat (main.cpp) e a mensagem do
// aviso FALTA/RETORNO (telegram_notifier.cpp), que carrega a faixa no fim (achado F35). Logica pura (sem
// Arduino, sem rede, sem alocacao), coberta pelo harness host.
//
// Retrocesso de 11/12/2026 (docs/ETAPA13_CHECKLIST.md secao 20): cada transicao confirmada publica uma
// faixa em MENSAGEM PROPRIA (o Telegram nao notifica uma edicao) e as faixas anteriores ficam no chat como
// historico. Nao existe mais "mensagem-ancora" nem exclusao da faixa antiga; a unica coisa que ainda leva
// uma faixa embora e' a reducao dos 36 h, que substitui o texto do aviso e, com ele, a faixa que viajava no
// FIM daquele texto.
constexpr char LED_REDE_ON[] = "\xF0\x9F\x9F\xA2";      // 🟢 rede disponivel
constexpr char LED_ALIM_REDE_ON[] = "\xF0\x9F\x94\xB5"; // 🔵 alimentacao pela rede
constexpr char LED_OFFGRID_ON[] = "\xF0\x9F\x9F\xA1";   // 🟡 alimentacao pelo offgrid
constexpr char LED_GERADOR_ON[] = "\xF0\x9F\x94\xB4";   // 🔴 alimentacao pelo gerador
constexpr char LED_OFF[] = "\xE2\x9A\xAA";              // ⚪ estado OFF/inativo

// Fecho INVISIVEL da faixa: U+2063 INVISIBLE SEPARATOR (3 bytes em UTF-8, zero coluna). Ele existe so' para
// a bolha da faixa ter a largura minima de uma mensagem no Telegram: quatro glifos curtos ("⚪ ⚪ ⚪ ⚪")
// deixavam a bolha menor que as outras, destoando do resto do chat. Nao e' espaco (nao quebra nem e'
// aparado), nao aparece e nao altera o significado da linha - o texto continua sendo SO' os quatro LEDs.
constexpr char LED_BAND_TAIL[] = "\xE2\x81\xA3"; // U+2063 INVISIBLE SEPARATOR (invisivel)

// Tamanho maximo da faixa: 4 LEDs (3-4 bytes cada) + 3 espacos + o fecho invisivel (3 bytes) + NUL.
// Pior caso: 4 x 4 + 3 + 3 = 22 bytes de texto, 23 com o NUL - os 24 deixam 1 byte de margem.
constexpr size_t VISUAL_BAND_MAX = 24;

inline void visualLine(const PowerState &s, char *out, size_t outSize) {
   snprintf(out, outSize, "%s %s %s %s%s", s.redeDisponivel ? LED_REDE_ON : LED_OFF, s.alimentacaoRede ? LED_ALIM_REDE_ON : LED_OFF,
            s.alimentacaoOffgrid ? LED_OFFGRID_ON : LED_OFF, s.alimentacaoGerador ? LED_GERADOR_ON : LED_OFF, LED_BAND_TAIL);
}

// Texto publicado no chat: o texto-base (o aviso FALTA/RETORNO, o aviso de boot) e, no FIM, a faixa dos
// LEDs. Sem texto-base o proprio texto e' a faixa (mensagem so' da faixa).
//
// A faixa vai no FIM de proposito: ela continua sendo a ULTIMA coisa daquela mensagem (ordem F16) e, quando
// o aviso e' reduzido aos 36 h (sticker apagado + texto simplificado), a faixa sai junto com o texto antigo
// (achado F35) - a mensagem e' uma so'.
inline void composeVisualText(const char *base, const char *band, char *out, size_t outSize) {
   if (base == nullptr || base[0] == '\0') {
      snprintf(out, outSize, "%s", (band != nullptr) ? band : "");
      return;
   }

   snprintf(out, outSize, "%s\n%s", base, (band != nullptr) ? band : "");
}
