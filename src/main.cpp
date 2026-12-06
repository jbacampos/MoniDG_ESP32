#include <Arduino.h>
#include <LittleFS.h>

#include "config.h"
#include "input_monitor.h"
#include "state_store.h"
#include "tb_queue.h"
#include "time_source.h"
#include "types.h"

// Etapa 6: persistencia (state.bin + pending.bin) sobre o LittleFS do ESP32.
//
// This is still a bench target - there is no Wi-Fi, MQTT or Telegram - but it already honours
// the two rules the persistence layer exists for:
//   1. a confirmed GPIO change is written to flash BEFORE anything network-related can happen;
//   2. a storage failure never stops the GPIO acquisition: the monitor keeps sampling, logging
//      and counting gaps instead of blocking or formatting anything.
//
// The filesystem is never formatted automatically. On a new board (or after changing the
// partition table) send the filesystem image once: pio run -t uploadfs.

namespace {
InputMonitor inputs;
TimeSource timeSource;
StateStore stateStore;
TbQueue tbQueue;

PersistedState persisted{};

uint32_t lastSample = 0;
uint32_t lastDiag = 0;
bool fsMounted = false;

// Bench diagnostic only. The production interval constant arrives with the telemetry stage.
constexpr uint32_t STORAGE_DIAG_MS = 60000UL;

void saveState() {
   if (!fsMounted) {
      return;
   }

   if (!stateStore.save(persisted)) {
      // Diagnostic-only: a failed save silently loses ids/state and is exactly the failure that
      // breaks cross-reboot retention, so it is never hidden.
      Serial.printf("[%lu] AVISO: falha ao gravar state.bin\n", static_cast<unsigned long>(millis()));
   }
}

void printStorage(const char *tag) {
   if (!fsMounted) {
      Serial.printf("[%lu] %s: LittleFS indisponivel (sem persistencia)\n", static_cast<unsigned long>(millis()), tag);
      return;
   }

   const size_t total = LittleFS.totalBytes();
   const size_t used = LittleFS.usedBytes();

   Serial.printf("[%lu] %s: FS total=%u used=%u livre=%u | pending=%u reg | head=%u | gaps=%u\n", static_cast<unsigned long>(millis()), tag,
                 static_cast<unsigned>(total), static_cast<unsigned>(used), static_cast<unsigned>(total > used ? total - used : 0),
                 static_cast<unsigned>(tbQueue.count()), static_cast<unsigned>(persisted.tbLogHead), static_cast<unsigned>(persisted.tbGapCount));
}

void printPower(const char *tag, const PowerState &state) {
   Serial.printf("[%lu] %s: rede=%d alim_rede=%d offgrid=%d gerador=%d\n", static_cast<unsigned long>(millis()), tag, state.redeDisponivel ? 1 : 0,
                 state.alimentacaoRede ? 1 : 0, state.alimentacaoOffgrid ? 1 : 0, state.alimentacaoGerador ? 1 : 0);
}

// Etapa 6 equivalent of the original boot rule: a state image that is absent, unreadable or not
// yet reliable is replaced by the measured baseline. The ThingsBoard boot snapshot itself is a
// telemetry concern and arrives with that stage.
void adoptBaseline(const PowerState &actual, const Timestamp &ts) {
   persisted.power = actual;
   persisted.alive.timestamp = ts;
   persisted.alive.redeDisponivel = actual.redeDisponivel;
   persisted.validReliable = true;
   saveState();
}

void persistTransition(const PowerState &state) {
   const Timestamp ts = timeSource.now();

   PendingRecord record;
   record.timestamp = ts;
   record.power = state;
   record.rebootReason = REBOOT_REASON_NONE;

   if (record.timestamp.kind == TsKind::Epoch) {
      Serial.printf("[%lu] evento ts=epoch %u.%03u\n", static_cast<unsigned long>(millis()), static_cast<unsigned>(record.timestamp.value),
                    static_cast<unsigned>(record.timestamp.subsecond));
   } else {
      Serial.printf("[%lu] evento ts=session(millis) %u\n", static_cast<unsigned long>(millis()), static_cast<unsigned>(record.timestamp.value));
   }

   if (!tbQueue.append(record)) {
      persisted.tbGapCount++;
      Serial.println("AVISO: pending.bin sem espaco; evento nao registrado (diagnostico).");
   }

   persisted.power = state;
   persisted.alive.timestamp = ts;
   persisted.alive.redeDisponivel = state.redeDisponivel;
   persisted.validReliable = true;

   // state.bin is written after the history record: both are flash writes that happen before any
   // network use, and a reboot in between still replays the event from pending.bin.
   saveState();
   printStorage("pos-transicao");
}
} // namespace

void setup() {
   Serial.begin(115200);
   Serial.println("MoniDG_ESP32 - Etapa 6: persistencia (state.bin + pending.bin)");

   timeSource.begin();

   fsMounted = stateStore.begin();

   if (fsMounted && stateStore.load(persisted)) {
      Serial.println("STATE: state.bin carregado.");
   } else if (fsMounted) {
      Serial.println("STATE: sem state.bin valido; usando defaults.");
   }

   if (fsMounted && !tbQueue.begin()) {
      Serial.println("AVISO: pending.bin nao pode ser recuperado; historico indisponivel.");
   }

   inputs.begin();

   const PowerState &initial = inputs.state();
   printPower("Entradas iniciais", initial);

   if (!persisted.validReliable) {
      adoptBaseline(initial, timeSource.now());
   } else {
      printPower("Estado persistido", persisted.power);
      Serial.printf("STATE: head=%u gaps=%u\n", static_cast<unsigned>(persisted.tbLogHead), static_cast<unsigned>(persisted.tbGapCount));
   }

   printStorage("boot");
   lastSample = millis();
   lastDiag = lastSample;
}

void loop() {
   const uint32_t now = millis();

   if (static_cast<uint32_t>(now - lastSample) >= INPUT_SAMPLE_MS) {
      lastSample = now;
      inputs.update(now);

      // Never publish/log a mixed composite while any channel is in debounce.
      if (inputs.changed() && inputs.settled()) {
         const PowerState &state = inputs.state();
         printPower("Transicao confirmada", state);
         persistTransition(state);
         inputs.clearChanged();
      }
   }

   if (static_cast<uint32_t>(now - lastDiag) >= STORAGE_DIAG_MS) {
      lastDiag = now;
      printStorage("diagnostico");
   }
}
