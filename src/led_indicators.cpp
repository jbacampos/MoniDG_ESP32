#include "led_indicators.h"

#include <Arduino.h>

#include "config.h"

void LedIndicators::begin() {
   leds_[0] = {PIN_LED_REDE_DISP, LED_INDICATORS_ACTIVE_HIGH};
   leds_[1] = {PIN_LED_ALIM_REDE, LED_INDICATORS_ACTIVE_HIGH};
   leds_[2] = {PIN_LED_ALIM_OFFGRID, LED_INDICATORS_ACTIVE_HIGH};
   leds_[3] = {PIN_LED_ALIM_GERADOR, LED_INDICATORS_ACTIVE_HIGH};

   // Todos apagados primeiro: um LED nao pode mostrar estado nenhum antes de o firmware medir um. O
   // cache fica invalido de proposito, para o primeiro update() escrever a mascara real.
   for (const auto &led : leds_) {
      pinMode(led.gpio, OUTPUT);
      digitalWrite(led.gpio, ledElectricalLevel(false, led.activeHigh) ? HIGH : LOW);
   }

   shownMask_ = 0;
   valid_ = false;
}

void LedIndicators::update(const PowerState &state) {
   const uint8_t mask = ledMask(state);

   // Caminho comum: os pinos ja' refletem este estado. Nenhuma escrita de GPIO.
   if (valid_ && mask == shownMask_) {
      return;
   }

   for (uint8_t i = 0; i < LED_COUNT; ++i) {
      const bool on = (((mask >> i) & 0x01U) != 0);
      digitalWrite(leds_[i].gpio, ledElectricalLevel(on, leds_[i].activeHigh) ? HIGH : LOW);
   }

   shownMask_ = mask;
   valid_ = true;

   // Diagnostico de bancada: uma linha por mudanca, com o estado JA' confirmado (o mesmo publicado pelo
   // Telegram/ThingsBoard). Nao participa de nenhuma decisao.
   Serial.printf("[%lu] LEDS: rede=%d alim_rede=%d offgrid=%d gerador=%d\n", static_cast<unsigned long>(millis()),
                 state.redeDisponivel ? 1 : 0, state.alimentacaoRede ? 1 : 0, state.alimentacaoOffgrid ? 1 : 0,
                 state.alimentacaoGerador ? 1 : 0);
}
