#include "input_monitor.h"

#include <Arduino.h>

#include "config.h"

void InputMonitor::begin() {
   pins_[0] = {PIN_REDE_DISP, INPUT_REDE_DISPONIVEL_INVERTED};
   pins_[1] = {PIN_ALIM_REDE, INPUT_ALIMENTACAO_REDE_INVERTED};
   pins_[2] = {PIN_ALIM_OFFGRID, INPUT_ALIMENTACAO_OFFGRID_INVERTED};
   pins_[3] = {PIN_ALIM_GERADOR, INPUT_ALIMENTACAO_GERADOR_INVERTED};

   // External interfaces must provide a defined 0–3.3 V level. Do not silently
   // add internal pulls whose electrical polarity depends on the field wiring.
   for (const auto &pin : pins_) {
      pinMode(pin.gpio, INPUT);
   }

   bool levels[InputGroup::COUNT];
   readLevels(levels);

   const uint32_t start = millis();
   group_.begin(levels, start, INPUT_DEBOUNCE_MS);

   // Require both the original minimum settling interval and a fully settled
   // four-channel composite. Oscillation cannot hang boot indefinitely.
   while ((millis() - start) < INPUT_STABILIZE_MS || !group_.settled()) {
      const uint32_t now = millis();
      readLevels(levels);
      group_.sample(levels, now);

      if ((now - start) >= INPUT_STABILIZE_MAX_MS) {
         Serial.println("AVISO: entradas oscilando no boot; estado inicial provisorio.");
         break;
      }

      delay(5);
   }

   rebuild();

   // Se a espera limitada venceu no meio de um debounce, o estado acima e' PROVISORIO. A primeira
   // composicao completa NAO e' mais suprimida (achado F30): main.cpp ja' descarta o evento redundante com
   // samePowerState() e, quando o estado estabilizado e' OUTRO, ele precisa virar transicao - suprimir
   // deixava persisted.power preso no provisorio do boot (podia omitir uma FALTA real e manter o "alive"
   // com a rede caida).
   changed_ = false;
}

void InputMonitor::readLevels(bool levels[InputGroup::COUNT]) const {
   for (uint8_t i = 0; i < InputGroup::COUNT; ++i) {
      const bool electricalHigh = digitalRead(pins_[i].gpio) == HIGH;
      levels[i] = inputLogicalLevel(electricalHigh, pins_[i].inverted);
   }
}

void InputMonitor::rebuild() {
   state_ = group_.state();
}

void InputMonitor::update(uint32_t now) {
   bool levels[InputGroup::COUNT];
   readLevels(levels);

   if (group_.sample(levels, now)) {
      changed_ = true;
   }

   if (changed_) {
      rebuild();
   }
}