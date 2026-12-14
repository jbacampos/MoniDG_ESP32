#pragma once

#include <stdint.h>

#include "types.h"

// LEDs indicadores fisicos do gabinete: um espelho do PowerState CONFIRMADO - o MESMO valor que a faixa
// do Telegram publica e que vai para o ThingsBoard -, nunca a leitura instantanea dos GPIOs. Assim o LED
// nao pisca durante o debounce nem mostra um estado que o firmware nao considerou real.
//
// A ordem dos canais e' a MESMA da faixa (include/visual_line.h) e de InputGroup: rede disponivel,
// alimentacao pela rede, alimentacao pelo offgrid, alimentacao pelo gerador.
//
// Este header e' puro (sem Arduino): a mascara e o nivel eletrico sao cobertos pelo harness host. As
// escritas de GPIO ficam em src/led_indicators.cpp.

constexpr uint8_t LED_COUNT = 4;

constexpr uint8_t LED_BIT_REDE_DISP = 0x01;
constexpr uint8_t LED_BIT_ALIM_REDE = 0x02;
constexpr uint8_t LED_BIT_ALIM_OFFGRID = 0x04;
constexpr uint8_t LED_BIT_ALIM_GERADOR = 0x08;

// Mascara dos estados logicos presentes (bit i = canal i, na ordem acima). O hardware acende o LED i a
// partir do bit i, entao trocar a posicao de um bit aqui acende o LED errado.
inline uint8_t ledMask(const PowerState &s) {
   uint8_t mask = 0;

   if (s.redeDisponivel) {
      mask |= LED_BIT_REDE_DISP;
   }

   if (s.alimentacaoRede) {
      mask |= LED_BIT_ALIM_REDE;
   }

   if (s.alimentacaoOffgrid) {
      mask |= LED_BIT_ALIM_OFFGRID;
   }

   if (s.alimentacaoGerador) {
      mask |= LED_BIT_ALIM_GERADOR;
   }

   return mask;
}

// Nivel eletrico de um indicador para "aceso"/"apagado" conforme a montagem (anodo no GPIO ou no 3V3).
inline bool ledElectricalLevel(bool on, bool activeHigh) {
   return activeHigh ? on : !on;
}

class LedIndicators {
public:
   // Configura os quatro pinos como saida e apaga todos (nenhum LED pode mostrar um estado antes de o
   // firmware medir um).
   void begin();

   // Reflete `state` nos LEDs. Idempotente e barato: nada e' escrito quando os pinos ja' correspondem ao
   // estado, portanto pode ser chamada em todo passo do loop sem custo de I/O.
   void update(const PowerState &state);

private:
   struct Led {
      uint8_t gpio = 0;
      bool activeHigh = true;
   };

   Led leds_[LED_COUNT]{};
   uint8_t shownMask_ = 0;
   bool valid_ = false; // false = os pinos ainda NAO refletem shownMask_
};
