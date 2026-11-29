#include <Arduino.h>

#include "config.h"
#include "input_monitor.h"

namespace {
InputMonitor inputs;
uint32_t lastSample = 0;
}

void setup() {
   Serial.begin(115200);
   Serial.println("MoniDG_ESP32 - Etapa 5: aquisicao GPIO");

   inputs.begin();
   lastSample = millis();

   const PowerState &initial = inputs.state();
   Serial.printf("Entradas iniciais: rede=%d alim_rede=%d offgrid=%d gerador=%d settled=%d\n", initial.redeDisponivel ? 1 : 0,
                 initial.alimentacaoRede ? 1 : 0, initial.alimentacaoOffgrid ? 1 : 0, initial.alimentacaoGerador ? 1 : 0,
                 inputs.settled() ? 1 : 0);
}

void loop() {
   const uint32_t now = millis();

   if (static_cast<uint32_t>(now - lastSample) < INPUT_SAMPLE_MS) {
      return;
   }

   lastSample = now;
   inputs.update(now);

   // Never publish/log a mixed composite while any channel is in debounce.
   if (inputs.changed() && inputs.settled()) {
      const PowerState &state = inputs.state();
      Serial.printf("Transicao confirmada: rede=%d alim_rede=%d offgrid=%d gerador=%d\n", state.redeDisponivel ? 1 : 0,
                    state.alimentacaoRede ? 1 : 0, state.alimentacaoOffgrid ? 1 : 0, state.alimentacaoGerador ? 1 : 0);
      inputs.clearChanged();
   }
}