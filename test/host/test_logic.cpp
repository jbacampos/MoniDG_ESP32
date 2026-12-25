// Host tests for the pure logic of Monitora_DG (no Arduino, no network, no filesystem).
//
// Covered here:
//   - the debounce timing of one channel (unchanged behaviour);
//   - the composite gate of InputGroup, which is the fix for the impossible snapshot that
//     appeared in the "Historico de Transicoes" widget (grid available + fed by the grid +
//     fed by the offgrid at the same timestamp);
//   - the millisecond fraction of Timestamp and its conversion to/from SessionMillis;
//   - the on-flash layout guards of Timestamp/PendingRecord.
//
// Build and run (from the repository root):
//   clang++ -std=c++17 -Wall -Wextra -Iinclude test/host/test_logic.cpp -o test/host/test_logic.exe
//   .\test\host\test_logic.exe
// or with g++/MinGW:
//   g++ -std=c++17 -Wall -Wextra -Iinclude test/host/test_logic.cpp -o test/host/test_logic.exe
//
// Exit code: 0 when everything passed, otherwise the number of failed checks (capped at 100).

#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "boot_reason.h"
#include "env_tag.h"
#include "event_duration.h"
#include "input_group.h"
#include "led_indicators.h"
#include "ota_asset.h"
#include "ota_body.h"
#include "ota_version.h"
#include "tb_backoff.h"
#include "session_lifecycle.h"
#include "state_store.h"
#include "status_msg.h"
#include "sticker_maint.h"
#include "tb_copy_budget.h"
#include "tg_commands.h"
#include "tg_event_queue.h"
#include "tg_maint.h"
#include "tg_poll_backoff.h"
#include "tg_random.h"
#include "tg_transport.h"
#include "types.h"
#include "visual_line.h"

// The getUpdates() parsing tests need ArduinoJson. It is header-only and works on the host, so
// they are compiled whenever its headers are reachable (add its include path to the build, e.g.
//   g++ -std=c++17 -Wall -Wextra -Iinclude -I<arduinojson>/src test/host/test_logic.cpp ...
// Without that path the rest of this harness still builds and runs; only these tests are skipped.
#if defined(__has_include)
#if __has_include(<ArduinoJson.h>)
#define HAVE_TG_UPDATES_TESTS 1
#endif
#endif

#ifdef HAVE_TG_UPDATES_TESTS
#include "tg_offset_skip.h"
#include "tg_updates.h"
#endif

namespace {
int failures = 0;
int checks = 0;

void expect(bool condition, const char *what, int line) {
   ++checks;

   if (!condition) {
      ++failures;
      printf("FALHOU (linha %d): %s\n", line, what);
   }
}

#define EXPECT(cond) expect((cond), #cond, __LINE__)

void expectState(const PowerState &actual, bool rede, bool alimRede, bool offgrid, bool gerador, const char *what, int line) {
   ++checks;

   const bool ok = actual.redeDisponivel == rede && actual.alimentacaoRede == alimRede && actual.alimentacaoOffgrid == offgrid &&
                   actual.alimentacaoGerador == gerador;

   if (!ok) {
      ++failures;
      printf("FALHOU (linha %d): %s -> obtido rede=%d alim_rede=%d offgrid=%d gerador=%d, esperado %d%d%d%d\n", line, what,
             actual.redeDisponivel ? 1 : 0, actual.alimentacaoRede ? 1 : 0, actual.alimentacaoOffgrid ? 1 : 0, actual.alimentacaoGerador ? 1 : 0,
             rede ? 1 : 0, alimRede ? 1 : 0, offgrid ? 1 : 0, gerador ? 1 : 0);
   }
}

#define EXPECT_STATE(actual, rede, alimRede, offgrid, gerador) expectState((actual), (rede), (alimRede), (offgrid), (gerador), #actual, __LINE__)

PowerState makeState(bool rede, bool alimRede, bool offgrid, bool gerador) {
   PowerState s;
   s.redeDisponivel = rede;
   s.alimentacaoRede = alimRede;
   s.alimentacaoOffgrid = offgrid;
   s.alimentacaoGerador = gerador;
   return s;
}

// ---------------------------------------------------------------------------------------------
// On-flash layout: the millisecond fraction must live in bytes that used to be padding, so that
// state.bin / pending.bin written by 1.4.0 keep their size and offsets.
// ---------------------------------------------------------------------------------------------
void testLayout() {
   EXPECT(sizeof(Timestamp) == 8);
   EXPECT(offsetof(Timestamp, kind) == 0);
   EXPECT(offsetof(Timestamp, subsecond) == 2);
   EXPECT(offsetof(Timestamp, value) == 4);

   EXPECT(sizeof(PendingRecord) == 16);
   EXPECT(offsetof(PendingRecord, power) == 8);
   EXPECT(offsetof(PendingRecord, rebootReason) == 12);
}


// ---------------------------------------------------------------------------------------------
// One channel: the debounce timing itself is unchanged (150 ms of a stable raw level).
// ---------------------------------------------------------------------------------------------
void testDebounceTiming() {
   InputDebounce input;

   input.reset(false, 0);

   EXPECT(!input.sample(true, 100, 150)); // raw change, not confirmed
   EXPECT(!input.settled());
   EXPECT(!input.sample(true, 249, 150)); // 149 ms of stability
   EXPECT(!input.settled());
   EXPECT(input.sample(true, 250, 150)); // 150 ms -> confirms
   EXPECT(input.settled());
   EXPECT(input.stable);

   // A bounce back before the debounce completes restarts the window.
   input.reset(false, 0);
   EXPECT(!input.sample(true, 100, 150));
   EXPECT(!input.sample(false, 200, 150)); // back to the old level: nothing to confirm
   EXPECT(input.settled());
   EXPECT(!input.stable);
   EXPECT(!input.sample(true, 300, 150));
   EXPECT(!input.sample(true, 449, 150));
   EXPECT(input.sample(true, 450, 150));
   EXPECT(input.stable);
}

// ---------------------------------------------------------------------------------------------
// Electrical active-high normalization and optional per-channel inversion.
// ---------------------------------------------------------------------------------------------
void testInputPolarity() {
   EXPECT(inputLogicalLevel(false, false) == false);
   EXPECT(inputLogicalLevel(true, false) == true);
   EXPECT(inputLogicalLevel(false, true) == true);
   EXPECT(inputLogicalLevel(true, true) == false);
}

// ---------------------------------------------------------------------------------------------
// Physical indicator LEDs: the mask has to follow the SAME order as PowerState / the Telegram band
// (visual_line.h). Swapping two bits here would light the wrong LED in the enclosure while the chat
// stayed correct, which is exactly the kind of divergence this test exists to prevent.
// ---------------------------------------------------------------------------------------------
void testLedIndicators() {
   EXPECT(LED_COUNT == 4);
   EXPECT(LED_BIT_REDE_DISP == 0x01);
   EXPECT(LED_BIT_ALIM_REDE == 0x02);
   EXPECT(LED_BIT_ALIM_OFFGRID == 0x04);
   EXPECT(LED_BIT_ALIM_GERADOR == 0x08);

   EXPECT(ledMask(makeState(false, false, false, false)) == 0x00);
   EXPECT(ledMask(makeState(true, false, false, false)) == LED_BIT_REDE_DISP);
   EXPECT(ledMask(makeState(false, true, false, false)) == LED_BIT_ALIM_REDE);
   EXPECT(ledMask(makeState(false, false, true, false)) == LED_BIT_ALIM_OFFGRID);
   EXPECT(ledMask(makeState(false, false, false, true)) == LED_BIT_ALIM_GERADOR);
   EXPECT(ledMask(makeState(true, true, false, false)) == 0x03);
   EXPECT(ledMask(makeState(false, false, true, true)) == 0x0C);
   EXPECT(ledMask(makeState(true, true, true, true)) == 0x0F);

   // Electrical level: an active-high assembly lights on HIGH, an active-low one on LOW.
   EXPECT(ledElectricalLevel(true, true));
   EXPECT(!ledElectricalLevel(false, true));
   EXPECT(!ledElectricalLevel(true, false));
   EXPECT(ledElectricalLevel(false, false));
}

// ---------------------------------------------------------------------------------------------
// The composite gate: settled() is false while ANY channel is still debouncing.
// ---------------------------------------------------------------------------------------------
void testGroupSettled() {
   InputGroup group;
   const bool start[4] = {true, true, false, false};

   group.begin(start, 0, 150);

   EXPECT(group.settled());
   EXPECT_STATE(group.state(), true, true, false, false);

   bool next[4];

   for (uint8_t i = 0; i < 4; ++i) {
      next[i] = start[i];
   }

   next[3] = true;

   EXPECT(!group.sample(next, 100)); // raw change only
   EXPECT(!group.settled());         // one channel mid-debounce blocks the composite

   EXPECT(group.sample(next, 250)); // confirms the fourth channel
   EXPECT(group.settled());
   EXPECT_STATE(group.state(), true, true, false, true);
}


// ---------------------------------------------------------------------------------------------
// Regression of the widget artifact.
//
// Scenario: the ATS transfers the load back to the grid. The grid contactor closes (grid
// available = 1, fed by the grid = 1) and, 200 ms later, the offgrid contactor opens (fed by the
// offgrid = 0). A loop that samples every 100 ms and commits as soon as ANY channel confirms
// (the old InputMonitor::update + main loop) commits 1/1/1 in between, because the offgrid value
// is still the OLD stable one while the other two are already the NEW ones. That composite never
// existed: the widget showed green + blue + yellow at the same instant.
//
// With the group gate nothing is committed until the fourth channel also settles, so the
// impossible composite is never produced and the transition is reported once, complete.
// ---------------------------------------------------------------------------------------------
void testStaggeredTransferRegression() {
   InputGroup group;

   bool raw[4] = {false, false, true, false}; // steady: fed by the offgrid
   group.begin(raw, 0, 150);

   // Reference: reproduce the OLD behaviour in the test, committing a composite every time a
   // single channel confirms on its own.
   InputDebounce legacy[4];

   for (uint8_t i = 0; i < 4; ++i) {
      legacy[i].reset(raw[i], 0);
   }

   bool legacySawImpossible = false;
   bool gateSawImpossible = false;
   int commits = 0;

   for (uint32_t t = 100; t <= 2000; t += 100) {
      if (t == 1000) {
         raw[0] = true; // grid available
         raw[1] = true; // grid contactor closed
      }
      if (t == 1200) {
         raw[2] = false; // offgrid contactor opened 200 ms later
      }

      // Old behaviour: one composite per confirmed channel.
      bool legacyChanged = false;

      for (uint8_t i = 0; i < 4; ++i) {
         if (legacy[i].sample(raw[i], t, 150)) {
            legacyChanged = true;
         }
      }

      if (legacyChanged) {
         const PowerState mixed = makeState(legacy[0].stable, legacy[1].stable, legacy[2].stable, legacy[3].stable);

         if (mixed.redeDisponivel && mixed.alimentacaoRede && mixed.alimentacaoOffgrid) {
            legacySawImpossible = true;
         }
      }

      // Current behaviour (main loop): commit only a settled composite.
      group.sample(raw, t);

      if (!group.settled()) {
         continue;
      }

      const PowerState composite = group.state();

      if (composite.redeDisponivel && composite.alimentacaoRede && composite.alimentacaoOffgrid) {
         gateSawImpossible = true;
      }

      if (!samePowerState(composite, makeState(false, false, true, false))) {
         ++commits;
      }
   }

   // The old code really produced the artifact (otherwise this test would prove nothing).
   EXPECT(legacySawImpossible);

   // The gate does not.
   EXPECT(!gateSawImpossible);

   // The transfer is still reported, completely: {1,1,0} is reached.
   EXPECT(group.settled());
   EXPECT_STATE(group.state(), true, true, false, false);
   EXPECT(commits >= 1);
}


// ---------------------------------------------------------------------------------------------
// A real overlap longer than the debounce is NOT hidden: it is reported as measured (and main.cpp
// logs it). Suppressing it would hide a contactor/wiring fault, which is worse than an odd graph.
// ---------------------------------------------------------------------------------------------
void testLongOverlapIsReported() {
   InputGroup group;

   bool raw[4] = {false, false, true, false};
   group.begin(raw, 0, 150);

   bool sawImpossible = false;

   for (uint32_t t = 100; t <= 2500; t += 100) {
      if (t == 1000) {
         raw[0] = true;
         raw[1] = true;
      }
      if (t == 1600) { // 600 ms later: longer than the debounce, so the overlap is real
         raw[2] = false;
      }

      group.sample(raw, t);

      if (group.settled()) {
         const PowerState composite = group.state();

         if (composite.redeDisponivel && composite.alimentacaoRede && composite.alimentacaoOffgrid) {
            sawImpossible = true;
         }
      }
   }

   EXPECT(sawImpossible);
   EXPECT(powerStateContradictory(makeState(true, true, true, false)));
}

// ---------------------------------------------------------------------------------------------
// Timestamp: millisecond fraction, forward conversion and resolution of a SessionMillis instant.
// ---------------------------------------------------------------------------------------------
void testTimestamps() {
   const uint32_t epochAtSync = 1700000000UL;

   Timestamp ts;
   setEpochTimestampFromInstant(ts, epochAtSync, 5000, 5250);
   EXPECT(ts.kind == TsKind::Epoch);
   EXPECT(ts.value == epochAtSync);
   EXPECT(ts.subsecond == 250);
   EXPECT(timestampEpochMilliseconds(ts) == 1700000000250ULL);

   // Events inside the same second keep distinct instants (and the right order).
   Timestamp a;
   Timestamp b;
   setEpochTimestampFromInstant(a, epochAtSync, 5000, 5100);
   setEpochTimestampFromInstant(b, epochAtSync, 5000, 5900);
   EXPECT(a.value == b.value);
   EXPECT(a.subsecond != b.subsecond);
   EXPECT(a.subsecond < b.subsecond);

   // Forward conversion is exact for 5 s of millis, including the second boundaries.
   bool forwardOk = true;

   for (uint32_t elapsed = 0; elapsed <= 5000; ++elapsed) {
      Timestamp forward;
      setEpochTimestampFromInstant(forward, epochAtSync, 10000, 10000 + elapsed);

      if (timestampEpochMilliseconds(forward) != static_cast<unsigned long long>(epochAtSync) * 1000ULL + elapsed) {
         forwardOk = false;
      }
   }

   EXPECT(forwardOk);

   // Exactly at the sync instant: no elapsed time, so no fraction.
   setEpochTimestampFromInstant(ts, epochAtSync, 5000, 5000);
   EXPECT(ts.value == epochAtSync);
   EXPECT(ts.subsecond == 0);

   // Resolution of a SessionMillis instant BEFORE the sync: exact to the millisecond, and the
   // record is not resolvable twice.
   bool resolveOk = true;

   for (uint32_t elapsed = 0; elapsed <= 5000; ++elapsed) {
      Timestamp before;
      before.kind = TsKind::SessionMillis;
      before.value = 10000 - elapsed;

      Timestamp resolved = before;

      if (!resolveSessionTimestamp(resolved, epochAtSync, 10000)) {
         resolveOk = false;
         continue;
      }

      if (timestampEpochMilliseconds(resolved) != static_cast<unsigned long long>(epochAtSync) * 1000ULL - elapsed) {
         resolveOk = false;
      }

      if (resolved.kind != TsKind::Epoch) {
         resolveOk = false;
      }

      // Idempotent: an Epoch record is never shifted again.
      Timestamp again = resolved;

      if (resolveSessionTimestamp(again, epochAtSync, 10000) || again.value != resolved.value || again.subsecond != resolved.subsecond) {
         resolveOk = false;
      }
   }

   EXPECT(resolveOk);

   // Garbage in the fraction (a record written by 1.4.0) is ignored, never published.
   Timestamp garbage;
   garbage.kind = TsKind::Epoch;
   garbage.value = epochAtSync;
   garbage.subsecond = 4321;
   EXPECT(timestampEpochMilliseconds(garbage) == static_cast<unsigned long long>(epochAtSync) * 1000ULL);

   // A SessionMillis "in the future" relative to the sync is refused, not silently shifted.
   Timestamp future;
   future.kind = TsKind::SessionMillis;
   future.value = 10001;
   EXPECT(!resolveSessionTimestamp(future, epochAtSync, 10000));
   EXPECT(future.kind == TsKind::SessionMillis);
   EXPECT(future.value == 10001);

   // Only SessionMillis is resolvable.
   Timestamp already;
   already.kind = TsKind::Epoch;
   already.value = epochAtSync;
   EXPECT(!resolveSessionTimestamp(already, epochAtSync, 10000));
   EXPECT(already.value == epochAtSync);
}

// ---------------------------------------------------------------------------------------------
// Etapa 7: ciclo de vida do TsKind entre sessoes (SessionMillis -> LostSession no boot) e por que
// o rebaixamento existe. Puro: as mesmas funcoes que o firmware usa em setup()/onTimeSynced().
// ---------------------------------------------------------------------------------------------
void testSessionLifecycle() {
   const uint32_t epochAtSync = 1700000000UL;

   // Contrato: qualquer SessionMillis que chegue a esta funcao veio do state.bin carregado no boot,
   // isto e, de uma sessao anterior - por isso o rebaixamento e incondicional. Garantir que o carimbo
   // da sessao ATUAL nao passe por aqui e responsabilidade do chamador: setup() rebaixa ANTES de
   // adoptBaseline(), que cria o primeiro carimbo desta sessao.
   Timestamp loaded;
   loaded.kind = TsKind::SessionMillis;
   loaded.value = 12345;
   EXPECT(demoteSessionTimestamp(loaded));
   EXPECT(loaded.kind == TsKind::LostSession);
   EXPECT(loaded.value == 12345);

   // Ja rebaixado num boot anterior: idempotente, nada a regravar em state.bin.
   EXPECT(!demoteSessionTimestamp(loaded));
   EXPECT(loaded.kind == TsKind::LostSession);

   // Por que o rebaixamento existe: sem ele, o millis() de uma sessao anterior seria resolvido
   // contra a referencia desta sessao e produziria uma epoca que NUNCA existiu.
   Timestamp stale;
   stale.kind = TsKind::SessionMillis;
   stale.value = 90000; // millis da sessao anterior (o reboot reinicia o contador)

   Timestamp invented = stale;
   EXPECT(resolveSessionTimestamp(invented, epochAtSync, 95000));
   EXPECT(timestampEpochMilliseconds(invented) == 1699999995000ULL);

   // Rebaixado no boot, o mesmo carimbo preserva o valor original e deixa de ser resolvivel.
   Timestamp previous = stale;
   EXPECT(demoteSessionTimestamp(previous));
   EXPECT(previous.kind == TsKind::LostSession);
   EXPECT(previous.value == 90000);
   EXPECT(previous.subsecond == 0);

   Timestamp stillLost = previous;
   EXPECT(!resolveSessionTimestamp(stillLost, epochAtSync, 95000));
   EXPECT(stillLost.kind == TsKind::LostSession);
   EXPECT(stillLost.value == 90000);

   // Idempotente: uma segunda passada nao pede outra gravacao de state.bin.
   EXPECT(!demoteSessionTimestamp(previous));
   EXPECT(previous.kind == TsKind::LostSession);

   // Epoch sobrevive ao reboot intacto, inclusive a fracao de milissegundo.
   Timestamp epoch;
   epoch.kind = TsKind::Epoch;
   epoch.value = epochAtSync;
   epoch.subsecond = 250;
   EXPECT(!demoteSessionTimestamp(epoch));
   EXPECT(epoch.kind == TsKind::Epoch);
   EXPECT(epoch.value == epochAtSync);
   EXPECT(epoch.subsecond == 250);

   // Estado persistido completo: os tres carimbos que um reboot transforma em sessao anterior.
   PersistedState state;
   state.validReliable = true;
   state.alive.timestamp.kind = TsKind::SessionMillis;
   state.alive.timestamp.value = 1000;
   state.tgTimestamp.kind = TsKind::SessionMillis;
   state.tgTimestamp.value = 2000;
   state.redeFailStarted.kind = TsKind::SessionMillis;
   state.redeFailStarted.value = 3000;
   // Instante da mudanca do estado atual (/s): tambem e' um carimbo de sessao.
   state.powerSince.kind = TsKind::SessionMillis;
   state.powerSince.value = 4000;

   EXPECT(demotePersistedSessionTimestamps(state));
   EXPECT(state.alive.timestamp.kind == TsKind::LostSession);
   EXPECT(state.tgTimestamp.kind == TsKind::LostSession);
   EXPECT(state.redeFailStarted.kind == TsKind::LostSession);
   EXPECT(state.powerSince.kind == TsKind::LostSession);
   EXPECT(state.alive.timestamp.value == 1000);
   EXPECT(state.tgTimestamp.value == 2000);
   EXPECT(state.redeFailStarted.value == 3000);
   EXPECT(state.powerSince.value == 4000);
   EXPECT(!demotePersistedSessionTimestamps(state));

   // Um estado que ja estava em epoch (sincronizado antes do reboot) nao e rebaixado.
   PersistedState synced;
   synced.alive.timestamp.kind = TsKind::Epoch;
   synced.alive.timestamp.value = epochAtSync;
   synced.tgTimestamp.kind = TsKind::Epoch;
   synced.tgTimestamp.value = epochAtSync + 1;
   synced.redeFailStarted.kind = TsKind::Epoch;
   synced.redeFailStarted.value = epochAtSync + 2;
   synced.powerSince.kind = TsKind::Epoch;
   synced.powerSince.value = epochAtSync + 3;

   EXPECT(!demotePersistedSessionTimestamps(synced));
   EXPECT(synced.alive.timestamp.kind == TsKind::Epoch);
   EXPECT(synced.tgTimestamp.kind == TsKind::Epoch);
   EXPECT(synced.redeFailStarted.kind == TsKind::Epoch);
   EXPECT(synced.powerSince.kind == TsKind::Epoch);
   EXPECT(synced.alive.timestamp.value == epochAtSync);
   EXPECT(synced.tgTimestamp.value == epochAtSync + 1);
   EXPECT(synced.redeFailStarted.value == epochAtSync + 2);
   EXPECT(synced.powerSince.value == epochAtSync + 3);
}

// ---------------------------------------------------------------------------------------------
// Achado F18: `lastFallTs.value == 0` e' a sentinela de "nunca houve FALTA" (o campo nasce zerado num
// state.bin vazio ou depois de um reset de historico) e NAO pode ser resolvido no primeiro sync.
// resolveSessionTimestamp() aceita qualquer SessionMillis <= syncMillis, INCLUSIVE o valor 0, e o
// resultado seria o Epoch do instante do boot - um instante que nunca existiu, capaz de fazer o
// RETORNO seguinte publicar uma "duracao da queda" ficticia. Por isso onTimeSynced() so' resolve o
// campo quando ele carrega um instante (value != 0), o mesmo criterio que
// demotePersistedSessionTimestamps() ja' aplica ao rebaixar o carimbo.
// ---------------------------------------------------------------------------------------------
void testLastFallSentinel() {
   Timestamp empty;
   EXPECT(empty.kind == TsKind::SessionMillis);
   EXPECT(empty.value == 0);

   // O perigo, documentado: sem a guarda, a sentinela vira Epoch no instante do sync.
   Timestamp hazard = empty;
   EXPECT(resolveSessionTimestamp(hazard, 1700000000UL, 60000UL));
   EXPECT(hazard.kind == TsKind::Epoch);
   EXPECT(hazard.value == 1700000000UL - 60UL);

   // A guarda que o firmware usa: o campo vazio nunca chega a resolve(), porque o criterio e' o VALOR
   // do campo (nao o tipo). Sem ela, o MESMO resolve() acima devolveria true e fabricaria o epoch.
   Timestamp guarded = empty;
   const bool carriesInstant = (guarded.value != 0);
   EXPECT(!carriesInstant);
   EXPECT(guarded.kind == TsKind::SessionMillis); // intocado
   EXPECT(guarded.value == 0);

   // Um instante real continua sendo resolvido: a guarda e' pelo VALOR do campo, nao pelo tipo.
   Timestamp real;
   real.kind = TsKind::SessionMillis;
   real.value = 1;
   EXPECT(real.value != 0);
   EXPECT(resolveSessionTimestamp(real, 1700000000UL, 60000UL));
   EXPECT(real.kind == TsKind::Epoch);
}

// ---------------------------------------------------------------------------------------------
// Etapa 9: motivo do reset (esp_reset_reason) -> codigo ESTAVEL publicado em reboot_reason.
// ---------------------------------------------------------------------------------------------
void testResetCauseMapping() {
   EXPECT(classifyResetCause(RESET_CAUSE_POWERON, false) == REBOOT_REASON_POWER_ON);
   EXPECT(classifyResetCause(RESET_CAUSE_EXT, false) == REBOOT_REASON_EXTERNAL_SYSTEM);
   EXPECT(classifyResetCause(RESET_CAUSE_SW, false) == REBOOT_REASON_SOFTWARE_RESTART);
   EXPECT(classifyResetCause(RESET_CAUSE_PANIC, false) == REBOOT_REASON_EXCEPTION);
   EXPECT(classifyResetCause(RESET_CAUSE_INT_WDT, false) == REBOOT_REASON_SOFTWARE_WATCHDOG);
   EXPECT(classifyResetCause(RESET_CAUSE_TASK_WDT, false) == REBOOT_REASON_SOFTWARE_WATCHDOG);
   EXPECT(classifyResetCause(RESET_CAUSE_WDT, false) == REBOOT_REASON_HARDWARE_WATCHDOG);
   EXPECT(classifyResetCause(RESET_CAUSE_DEEPSLEEP, false) == REBOOT_REASON_DEEP_SLEEP);
   EXPECT(classifyResetCause(RESET_CAUSE_BROWNOUT, false) == REBOOT_REASON_UNKNOWN);
   EXPECT(classifyResetCause(RESET_CAUSE_SDIO, false) == REBOOT_REASON_UNKNOWN);
   EXPECT(classifyResetCause(RESET_CAUSE_UNKNOWN, false) == REBOOT_REASON_UNKNOWN);
   EXPECT(classifyResetCause(200, false) == REBOOT_REASON_UNKNOWN); // codigo fora da tabela

   // O marcador de OTA persistido vence QUALQUER motivo: no ESP32 a atualizacao reinicia como
   // SW/POWERON, exatamente como um /reboot, entao o marcador e a unica distincao possivel.
   EXPECT(classifyResetCause(RESET_CAUSE_POWERON, true) == REBOOT_REASON_OTA);
   EXPECT(classifyResetCause(RESET_CAUSE_SW, true) == REBOOT_REASON_OTA);
   EXPECT(classifyResetCause(RESET_CAUSE_PANIC, true) == REBOOT_REASON_OTA);
   EXPECT(classifyResetCause(RESET_CAUSE_UNKNOWN, true) == REBOOT_REASON_OTA);

   // Contrato do texto: nenhum motivo de reset mapeia para REBOOT_REASON_NONE (que nao e publicado) e
   // todo codigo devolvido tem descricao na tabela unica de types.h.
   bool noneMapped = false;
   bool allDescribed = true;

   for (uint8_t cause = 0; cause <= RESET_CAUSE_SDIO; ++cause) {
      const uint8_t code = classifyResetCause(cause, false);

      if (code == REBOOT_REASON_NONE) {
         noneMapped = true;
      }

      const char *text = rebootReasonDescription(code);

      if (text == nullptr || text[0] == '\0') {
         allDescribed = false;
      }
   }

   EXPECT(!noneMapped);
   EXPECT(allDescribed);
}

// ---------------------------------------------------------------------------------------------
// Etapa 12: politica de versao do OTA (MAJOR.MINOR.PATCH), pura e sem comparacao textual.
// ---------------------------------------------------------------------------------------------
void testOtaVersion() {
   // Formatos aceitos: X.Y.Z, com 'v'/'V' opcional e espacos nas pontas.
   EXPECT(ota_version::isNewer("1.7.0", "1.6.1"));
   EXPECT(ota_version::isNewer("v1.7.0", "1.6.1"));
   EXPECT(ota_version::isNewer(" 2.0.0 ", "1.9.9"));
   EXPECT(ota_version::isNewer("1.10.0", "1.9.0")); // numerico, nao textual
   EXPECT(!ota_version::isNewer("1.9.0", "1.10.0"));

   // Igual ou anterior nunca e' "mais nova".
   EXPECT(!ota_version::isNewer("1.6.1", "1.6.1"));
   EXPECT(!ota_version::isNewer("1.6.0", "1.6.1"));

   // Formatos invalidos NUNCA caem para comparacao textual: nada e' instalado.
   EXPECT(!ota_version::isNewer("1.7", "1.6.1"));
   EXPECT(!ota_version::isNewer("1.7.0.1", "1.6.1"));
   EXPECT(!ota_version::isNewer("v1.7.0-beta", "1.6.1"));
   EXPECT(!ota_version::isNewer("", "1.6.1"));
   EXPECT(!ota_version::isNewer(nullptr, "1.6.1"));
   EXPECT(!ota_version::isNewer("1.7.0", "abc"));
   EXPECT(!ota_version::isNewer("70000.0.0", "1.6.1")); // grupo acima de 65535
   EXPECT(!ota_version::isNewer("1.7.0", "1.6"));

   // shouldInstall: normal exige tag posterior; `force` aceita igual/anterior; tag invalida nunca.
   EXPECT(ota_version::shouldInstall("1.7.0", "1.6.1", false));
   EXPECT(!ota_version::shouldInstall("1.6.1", "1.6.1", false));
   EXPECT(ota_version::shouldInstall("1.6.1", "1.6.1", true));
   EXPECT(ota_version::shouldInstall("1.6.0", "1.6.1", true));
   EXPECT(!ota_version::shouldInstall("lixo", "1.6.1", true));
}

// ---------------------------------------------------------------------------------------------
// Etapa 13 (achado F1): politica de espacamento do MQTT. Falha LENTA (DNS/rota) nao pode dobrar
// 5 -> 10 -> 20 s: ela salta ao teto, porque cada tentativa ja cegou o loop por ~13-15 s.
// ---------------------------------------------------------------------------------------------
void testMqttBackoff() {
   // Sucesso volta ao espacamento base.
   EXPECT(nextMqttReconnectDelay(true, 2000, 40000) == MQTT_RECONNECT_MS);

   // Falha LENTA: salta direto ao teto, qualquer que seja o espacamento atual.
   EXPECT(nextMqttReconnectDelay(false, MQTT_SLOW_FAIL_MS, 0) == MQTT_RECONNECT_MAX_MS);
   EXPECT(nextMqttReconnectDelay(false, 13342, MQTT_RECONNECT_MS) == MQTT_RECONNECT_MAX_MS);
   EXPECT(nextMqttReconnectDelay(false, 14000, 10000) == MQTT_RECONNECT_MAX_MS);

   // Falha rapida: dobra 5 -> 10 -> 20 -> 40 -> 60 e para no teto.
   EXPECT(nextMqttReconnectDelay(false, 1500, 0) == MQTT_RECONNECT_MS);
   EXPECT(nextMqttReconnectDelay(false, 1500, MQTT_RECONNECT_MS) == 10000);
   EXPECT(nextMqttReconnectDelay(false, 1500, 20000) == 40000);
   EXPECT(nextMqttReconnectDelay(false, 1500, 40000) == MQTT_RECONNECT_MAX_MS);
   EXPECT(nextMqttReconnectDelay(false, 1500, MQTT_RECONNECT_MAX_MS) == MQTT_RECONNECT_MAX_MS);

   // Limite exato: 4.999 ms ainda e' falha rapida; 5.000 ms ja e' lenta.
   EXPECT(nextMqttReconnectDelay(false, MQTT_SLOW_FAIL_MS - 1, 20000) == 40000);
   EXPECT(nextMqttReconnectDelay(false, MQTT_SLOW_FAIL_MS, 20000) == MQTT_RECONNECT_MAX_MS);
}

// ---------------------------------------------------------------------------------------------
// Etapa 13 (achado F6): espacamento do poll do Telegram. Com o Wi-Fi de pe e o DNS morto cada
// getUpdates custou ~14,0 s e o loop ficou cego em ~56 % da janela (pior intervalo 28.118 ms). A
// falha LENTA salta ao teto, como no MQTT; a rapida dobra 20 -> 40 -> 60 s.
// ---------------------------------------------------------------------------------------------
void testTelegramPollBackoff() {
   // Sucesso: volta ao intervalo base, qualquer que seja o espacamento corrente.
   EXPECT(nextTelegramPollDelay(true, 2400, TG_POLL_MAX_MS) == TELEGRAM_GETUPDATES_INTERVAL_MS);
   EXPECT(nextTelegramPollDelay(true, 14040, 40000) == TELEGRAM_GETUPDATES_INTERVAL_MS);

   // Falha LENTA (DNS/rota mortos): salta direto ao teto.
   EXPECT(nextTelegramPollDelay(false, TG_POLL_SLOW_FAIL_MS, TELEGRAM_GETUPDATES_INTERVAL_MS) == TG_POLL_MAX_MS);
   EXPECT(nextTelegramPollDelay(false, 14040, TELEGRAM_GETUPDATES_INTERVAL_MS) == TG_POLL_MAX_MS);
   EXPECT(nextTelegramPollDelay(false, 9703, 40000) == TG_POLL_MAX_MS);

   // Falha rapida (CONNECT_FAIL de ~2 s): dobra 20 -> 40 -> 60 s e fica no teto.
   EXPECT(nextTelegramPollDelay(false, 2025, TELEGRAM_GETUPDATES_INTERVAL_MS) == 40000);
   EXPECT(nextTelegramPollDelay(false, 2025, 40000) == TG_POLL_MAX_MS);
   EXPECT(nextTelegramPollDelay(false, 2025, TG_POLL_MAX_MS) == TG_POLL_MAX_MS);

   // Limite exato: 4.999 ms ainda e' falha rapida; 5.000 ms ja e' lenta.
   EXPECT(nextTelegramPollDelay(false, TG_POLL_SLOW_FAIL_MS - 1, TELEGRAM_GETUPDATES_INTERVAL_MS) == 40000);
   EXPECT(nextTelegramPollDelay(false, TG_POLL_SLOW_FAIL_MS, TELEGRAM_GETUPDATES_INTERVAL_MS) == TG_POLL_MAX_MS);

   // Estado nao inicializado (0) nunca encolhe o intervalo abaixo da base.
   EXPECT(nextTelegramPollDelay(false, 1000, 0) == 40000);

   // Achado F17: a "falha lenta" e' o tempo gasto na CONEXAO (DNS + handshake), nao a duracao total da
   // chamada. Um NO_DATA_TIMEOUT de 8 s (2 s de conexao + 6 s sem resposta) tem rota viva e nao pode
   // congelar o canal por 60 s.
   EXPECT(!telegramSlowConnect(2029));
   EXPECT(!telegramSlowConnect(TG_POLL_SLOW_FAIL_MS - 1));
   EXPECT(telegramSlowConnect(TG_POLL_SLOW_FAIL_MS));
   EXPECT(telegramSlowConnect(14038));      // hostByName() esperando o timeout do lwIP
   EXPECT(!telegramSlowConnect(0));         // conexao reusada ou nunca tentada
}

// ---------------------------------------------------------------------------------------------
// Etapa 13 (achado F15): espacamento dos RETRIES de uma notificacao. Com o DNS morto cada tentativa
// custava ~14 s e a curva 3/6/12/24 s manteve a FALTA bloqueada por 121 s; a falha lenta salta ao teto.
// ---------------------------------------------------------------------------------------------
void testTelegramRetryBackoff() {
   // Falha rapida: curva 3 -> 6 -> 12 -> 24 -> 48 -> 60 s (teto).
   EXPECT(nextTelegramRetryDelay(1, 2025, 0) == 3000);
   EXPECT(nextTelegramRetryDelay(2, 2025, 0) == 6000);
   EXPECT(nextTelegramRetryDelay(3, 2025, 0) == 12000);
   EXPECT(nextTelegramRetryDelay(4, 2025, 0) == 24000);
   EXPECT(nextTelegramRetryDelay(5, 2025, 0) == 48000);
   EXPECT(nextTelegramRetryDelay(6, 2025, 0) == TELEGRAM_RETRY_BACKOFF_MAX_MS);
   EXPECT(nextTelegramRetryDelay(9, 2025, 0) == TELEGRAM_RETRY_BACKOFF_MAX_MS);

   // Falha LENTA (DNS/rota mortos, ~14 s medidos): salta ao teto ja na primeira tentativa.
   EXPECT(nextTelegramRetryDelay(1, 14038, 0) == TELEGRAM_RETRY_BACKOFF_MAX_MS);
   EXPECT(nextTelegramRetryDelay(1, TG_POLL_SLOW_FAIL_MS, 0) == TELEGRAM_RETRY_BACKOFF_MAX_MS);
   EXPECT(nextTelegramRetryDelay(1, TG_POLL_SLOW_FAIL_MS - 1, 0) == 3000);

   // retry_after (429) do Telegram vence quando pede mais, ja limitado pelo chamador.
   EXPECT(nextTelegramRetryDelay(1, 2025, 20000) == 20000);
   EXPECT(nextTelegramRetryDelay(1, 14038, 20000) == TELEGRAM_RETRY_BACKOFF_MAX_MS);

   // Achado F17 (09/12/2026 13:30): a exclusao do sticker da FALTA gastou 2 s no handshake e 6 s sem
   // resposta (NO_DATA_TIMEOUT). A duracao total (8 s) passava do limiar, mas a CONEXAO nao: com o criterio
   // antigo a FALTA levou 76609 ms para sair (60 s de espera) num link que respondia normalmente. Agora a
   // curva curta vale e a sequencia segue em 3 s.
   EXPECT(nextTelegramRetryDelay(1, 2020, 0) == 3000);
   EXPECT(nextTelegramRetryDelay(2, 2020, 0) == 6000);
}

// ---------------------------------------------------------------------------------------------
// Etapa 13 (achado F11): a fila de avisos FALTA/RETORNO. Uma FALTA seguida de RETORNO durante a mesma
// indisponibilidade nao pode se cancelar - os dois avisos tem de chegar ao chat, cada um com o seu
// instante.
// ---------------------------------------------------------------------------------------------
void testTgEventQueue() {
   Timestamp fallTs;
   fallTs.kind = TsKind::Epoch;
   fallTs.value = 1000;

   Timestamp retTs;
   retTs.kind = TsKind::Epoch;
   retTs.value = 1015;

   // Snapshots do achado F40: cada evento carrega o estado composto CONGELADO na sua confirmacao
   // (a FALTA aqui ja' com o ATS assentado; o RETORNO com a rede de volta) - e' ele que a faixa do
   // aviso mostra, mesmo que o estado atual mude antes de o texto sair.
   const PowerState fallPower = makeState(false, false, true, false);
   const PowerState retPower = makeState(true, true, false, false);

   // FALTA enfileirada.
   TgEventQueue q = tgEventPush(TgEventQueue{}, false, fallTs, fallPower);
   EXPECT(q.pending);
   EXPECT(!q.pendingRede);
   EXPECT(!q.second);
   EXPECT(q.pendingTs.value == 1000);
   EXPECT(q.pendingPowerValid);
   EXPECT_STATE(q.pendingPower, false, false, true, false);

   // RETORNO chega antes de o chat sair: a FALTA e' preservada (com o snapshot dela) e o RETORNO
   // entra na segunda posicao (com o snapshot dele).
   q = tgEventPush(q, true, retTs, retPower);
   EXPECT(q.pending);
   EXPECT(!q.pendingRede);
   EXPECT(q.pendingTs.value == 1000);
   EXPECT_STATE(q.pendingPower, false, false, true, false);
   EXPECT(q.second);
   EXPECT(q.secondRede);
   EXPECT(q.secondTs.value == 1015);
   EXPECT(q.secondPowerValid);
   EXPECT_STATE(q.secondPower, true, true, false, false);

   // FALTA entregue: o RETORNO e' promovido e segue pendente, levando o snapshot dele.
   q = tgEventPop(q, false, true, retPower);
   EXPECT(q.pending);
   EXPECT(q.pendingRede);
   EXPECT(q.pendingTs.value == 1015);
   EXPECT(q.pendingPowerValid);
   EXPECT_STATE(q.pendingPower, true, true, false, false);
   EXPECT(!q.second);
   EXPECT(!q.secondPowerValid);

   // RETORNO entregue: nada pendente (o estado bate com o que foi entregue).
   q = tgEventPop(q, true, true, retPower);
   EXPECT(!q.pending);
   EXPECT(!q.second);

   // Repeticao da MESMA direcao antes de entregar: coalesce (nao empilha dois avisos iguais) e o
   // snapshot acompanha o evento mais recente (achado F40).
   Timestamp fallTs2 = fallTs;
   fallTs2.value = 1005;
   const PowerState fallPower2 = makeState(false, false, false, true);
   TgEventQueue same = tgEventPush(tgEventPush(TgEventQueue{}, false, fallTs, fallPower), false, fallTs2, fallPower2);
   EXPECT(!same.second);
   EXPECT(same.pendingTs.value == 1005);
   EXPECT(same.pendingPowerValid);
   EXPECT_STATE(same.pendingPower, false, false, false, true);

   // Terceiro evento alternado (FALTA t0, RETORNO t1, FALTA t2), achado F31: com duas posicoes, o evento
   // do MEIO e' descartado. Manter o par enviaria FALTA(t2) ANTES de RETORNO(t1) - fora de ordem, com
   // duracao invalida - e o chat terminaria em "A LUZ VOLTOU" durante um apagao. Fica FALTA(t2): ordem
   // cronologica e estado atual corretos; o par completo continua no ThingsBoard.
   Timestamp fallTs3 = fallTs;
   fallTs3.value = 1099;

   q = TgEventQueue{};
   q = tgEventPush(q, false, fallTs, fallPower);
   q = tgEventPush(q, true, retTs, retPower);
   EXPECT(!q.droppedSecond); // ainda e' um par normal

   TgEventQueue third = tgEventPush(q, false, fallTs3, fallPower2);
   EXPECT(third.pending);
   EXPECT(!third.pendingRede);
   EXPECT(third.pendingTs.value == 1099); // instante mais recente
   EXPECT_STATE(third.pendingPower, false, false, false, true); // snapshot do evento mais novo
   EXPECT(!third.second);                 // o RETORNO do meio saiu
   EXPECT(!third.secondPowerValid);       // ...e o snapshot dele junto
   EXPECT(third.droppedSecond);           // e o descarte e' reportado

   // Espelho do mesmo caso (RETORNO t0, FALTA t1, RETORNO t2): idem, fecha em RETORNO(t2).
   Timestamp retTs3 = retTs;
   retTs3.value = 1105;
   TgEventQueue mirror =
      tgEventPush(tgEventPush(tgEventPush(TgEventQueue{}, true, retTs, retPower), false, fallTs2, fallPower), true, retTs3, retPower);
   EXPECT(mirror.pending);
   EXPECT(mirror.pendingRede);
   EXPECT(mirror.pendingTs.value == 1105);
   EXPECT_STATE(mirror.pendingPower, true, true, false, false);
   EXPECT(!mirror.second);
   EXPECT(mirror.droppedSecond);

   // Reconciliacao: sem segundo evento e com o estado divergente do entregue, a posicao 1 e' re-armada
   // na direcao do estado (o RETORNO que ficou sem aviso), com o snapshot do estado atual (F40).
   TgEventQueue r = tgEventPush(TgEventQueue{}, false, fallTs, fallPower);
   r = tgEventPop(r, false, true, retPower);
   EXPECT(r.pending);
   EXPECT(r.pendingRede);
   EXPECT(r.pendingPowerValid);
   EXPECT_STATE(r.pendingPower, true, true, false, false);
   EXPECT(!r.second);

   // Regressao do achado F40 (medido em 25/12/2026 12:28): a FALTA e' confirmada com a rede em 0 e
   // o RETORNO entra na fila ANTES de o texto da FALTA sair. A faixa do aviso da FALTA tem de
   // continuar sendo o snapshot dela (rede=0), nunca o estado atual (rede=1) - era isso que
   // pintava o "FALTOU LUZ!" com a faixa verde/azul da rede ja' restaurada.
   TgEventQueue late = tgEventPush(TgEventQueue{}, false, fallTs, fallPower);
   late = tgEventPush(late, true, retTs, retPower);
   EXPECT(!late.pendingRede);
   EXPECT(late.pendingPowerValid);
   EXPECT_STATE(late.pendingPower, false, false, true, false); // a faixa da FALTA: rede=0
   EXPECT(late.secondPowerValid);
   EXPECT_STATE(late.secondPower, true, true, false, false); // a do RETORNO: rede=1
}

// ---------------------------------------------------------------------------------------------
// Espaco para REESCREVER pending.bin (include/tb_copy_budget.h). A reescrita grava um temporario AO LADO
// do original e so' depois o promove: a particao precisa comportar as DUAS copias. Com o orcamento antigo
// (512 KiB numa particao de 896 KiB) um arquivo grande nao cabia junto do temporario, a escrita falhava
// no meio e o rename promovia um arquivo truncado.
// ---------------------------------------------------------------------------------------------
void testTbCopyBudget() {
   constexpr size_t kTotal = 896U * 1024U; // particao LittleFS aprovada (partitions.csv)

   // Arquivo pequeno: cabe com folga.
   EXPECT(tb_copy_budget::fits(kTotal, 40U * 1024U, 30U * 1024U));

   // Caso antigo, que truncava: orcamento de 512 KiB e a particao quase cheia.
   EXPECT(!tb_copy_budget::fits(kTotal, 500U * 1024U, 430U * 1024U));

   // Orcamento novo (384 KiB): o pior caso, com a particao no teto, ainda cabe.
   EXPECT(tb_copy_budget::fits(kTotal, (384U * 1024U) + 8192U, 384U * 1024U));

   // Borda exata: livre == copia + margem ainda cabe; um byte menos nao cabe.
   const size_t source = 100U * 1024U;
   const size_t usedAtBoundary = kTotal - source - tb_copy_budget::kMarginBytes;
   EXPECT(tb_copy_budget::fits(kTotal, usedAtBoundary, source));
   EXPECT(!tb_copy_budget::fits(kTotal, usedAtBoundary + 1U, source));

   // Entradas invalidas nunca autorizam a reescrita (particao ausente, contabilidade impossivel, cheia).
   EXPECT(!tb_copy_budget::fits(0, 0, 0));
   EXPECT(!tb_copy_budget::fits(kTotal, kTotal + 1U, 0));
   EXPECT(!tb_copy_budget::fits(kTotal, kTotal, 0));
}

// ---------------------------------------------------------------------------------------------
// Etapa 11 (residuo da Etapa 4): listas preservadas e rotacao do Telegram SEM repeticao no ciclo.
// ---------------------------------------------------------------------------------------------
void testTgRotation() {
   EXPECT(TG_ADJECTIVE_COUNT == 94);
   EXPECT(TG_FAILURE_VERB_COUNT == 17);
   EXPECT(TG_RETURN_VERB_COUNT == 17);

   // Nenhuma entrada nula ou vazia nas tres listas.
   bool noEmpty = true;

   for (size_t i = 0; i < TG_ADJECTIVE_COUNT; ++i) {
      if (TG_ADJECTIVES[i] == nullptr || TG_ADJECTIVES[i][0] == '\0') {
         noEmpty = false;
      }
   }

   for (size_t i = 0; i < TG_FAILURE_VERB_COUNT; ++i) {
      if (TG_FAILURE_VERBS[i] == nullptr || TG_FAILURE_VERBS[i][0] == '\0') {
         noEmpty = false;
      }
   }

   for (size_t i = 0; i < TG_RETURN_VERB_COUNT; ++i) {
      if (TG_RETURN_VERBS[i] == nullptr || TG_RETURN_VERBS[i][0] == '\0') {
         noEmpty = false;
      }
   }

   EXPECT(noEmpty);

   // RNG deterministico (LCG): o teste tem de ser reproduzivel.
   uint32_t seed = 12345u;
   auto rng = [&seed](long n) -> long {
      seed = seed * 1664525u + 1013904223u;
      return static_cast<long>((seed >> 16) % static_cast<uint32_t>(n));
   };

   int order[TG_ADJECTIVE_COUNT];

   for (size_t i = 0; i < TG_ADJECTIVE_COUNT; ++i) {
      order[i] = static_cast<int>(i);
   }

   size_t position = TG_ADJECTIVE_COUNT; // forca o primeiro embaralhamento
   bool covered = true;

   for (int cycle = 0; cycle < 8; ++cycle) {
      bool seen[TG_ADJECTIVE_COUNT] = {false};

      for (size_t k = 0; k < TG_ADJECTIVE_COUNT; ++k) {
         const int idx = tgNextCycleIndex(order, TG_ADJECTIVE_COUNT, position, rng);

         if (idx < 0 || idx >= static_cast<int>(TG_ADJECTIVE_COUNT) || seen[idx]) {
            covered = false;
         } else {
            seen[idx] = true;
         }
      }
   }

   EXPECT(covered);

   // Uma sequencia longa nunca sai do intervalo valido.
   bool inRange = true;

   for (int i = 0; i < 500; ++i) {
      const int idx = tgNextCycleIndex(order, TG_ADJECTIVE_COUNT, position, rng);

      if (idx < 0 || idx >= static_cast<int>(TG_ADJECTIVE_COUNT)) {
         inRange = false;
      }
   }

   EXPECT(inRange);
}

// ---------------------------------------------------------------------------------------------
// Contradiction diagnostics: which combinations are flagged (never changed or dropped).
// ---------------------------------------------------------------------------------------------
void testContradictions() {
   EXPECT(!powerStateContradictory(makeState(true, true, false, false)));   // healthy: grid feeds
   EXPECT(!powerStateContradictory(makeState(false, false, true, false)));  // healthy: offgrid feeds
   EXPECT(!powerStateContradictory(makeState(false, false, false, true)));  // healthy: generator feeds
   EXPECT(!powerStateContradictory(makeState(false, false, false, false))); // transfer dead time
   EXPECT(!powerStateContradictory(makeState(true, false, false, false)));  // grid present, load elsewhere
   EXPECT(!powerStateContradictory(makeState(true, false, true, false)));   // grid present + offgrid feeds

   EXPECT(powerStateContradictory(makeState(false, true, false, false))); // fed by the grid with no grid
   EXPECT(powerStateContradictory(makeState(true, true, true, false)));   // grid + grid feed + offgrid feed
   EXPECT(powerStateContradictory(makeState(false, true, true, false)));  // grid feed + offgrid feed, no grid
}

// ---------------------------------------------------------------------------------------------
// Duracao da queda (FALTA -> RETORNO) publicada no aviso e no texto simplificado.
// ---------------------------------------------------------------------------------------------
void testEventDuration() {
   Timestamp fall;
   fall.kind = TsKind::Epoch;
   fall.value = 1796800000;
   fall.subsecond = 500;

   Timestamp back = fall;
   back.value += 3600; // +1 h
   back.subsecond = 900;

   uint32_t elapsedMs = 0;
   EXPECT(eventElapsedMs(fall, back, elapsedMs));
   EXPECT(elapsedMs == 3600400u);

   char text[32];
   EXPECT(formatEventElapsed(fall, back, text, sizeof(text)));
   EXPECT(strcmp(text, "1h 0m 0s") == 0);

   // O formato do requisito: 3 dias, 20 h, 36 m e 59 s.
   Timestamp longAgo = fall;
   Timestamp now = fall;
   now.value += (3u * 86400u) + (20u * 3600u) + (36u * 60u) + 59u;
   now.subsecond = 500;
   EXPECT(formatEventElapsed(longAgo, now, text, sizeof(text)));
   EXPECT(strcmp(text, "3d 20h 36m 59s") == 0);

   // Mesma sessao, sem NTP: millis() dos dois lados.
   Timestamp sessionA;
   sessionA.kind = TsKind::SessionMillis;
   sessionA.value = 1000;
   Timestamp sessionB = sessionA;
   sessionB.value = 1000 + 90000;
   EXPECT(formatEventElapsed(sessionA, sessionB, text, sizeof(text)));
   EXPECT(strcmp(text, "1m 30s") == 0);

   // Instantes NAO comparaveis: sessao perdida, epoch com millis, ou o retorno antes da queda.
   Timestamp lost = sessionA;
   lost.kind = TsKind::LostSession;
   EXPECT(!eventElapsedMs(lost, back, elapsedMs));
   EXPECT(!eventElapsedMs(sessionA, back, elapsedMs));
   EXPECT(!eventElapsedMs(back, fall, elapsedMs));
   EXPECT(!eventElapsedMs(sessionB, sessionA, elapsedMs));

   // Teto de ~49 dias (formatUptime recebe uint32_t).
   Timestamp ancient = fall;
   ancient.value = 0;
   Timestamp farFuture = fall;
   farFuture.value = 2000000000u;
   EXPECT(eventElapsedMs(ancient, farFuture, elapsedMs));
   EXPECT(elapsedMs == static_cast<uint32_t>(EVENT_DURATION_MAX_MS));
}

// ---------------------------------------------------------------------------------------------
// Armazenamento do texto simplificado COM a duracao (nao cabe em StickerEvent::shortText).
// ---------------------------------------------------------------------------------------------
void testStickerLongText() {
   StickerLongTextStore store;
   store.clear();
   EXPECT(store.count == 0);
   EXPECT(store.find(10) == nullptr);

   // Texto do requisito, com o emoji em bytes (o fonte e' ASCII puro).
   const char *retText = "\xF0\x9F\x92\xA1"
                         "Energia voltou em 09/12/2026 10:08, ap\xC3\xB3s 3d 20h 36m 59s";

   EXPECT(store.put(10, retText));
   EXPECT(store.put(20, "curto"));
   EXPECT(store.count == 2);
   EXPECT(strcmp(store.find(10), retText) == 0); // preservado inteiro
   EXPECT(strcmp(store.find(20), "curto") == 0);
   EXPECT(store.find(30) == nullptr);

   // Substituir o mesmo textId nao cria duplicata.
   EXPECT(store.put(10, "novo"));
   EXPECT(store.count == 2);
   EXPECT(strcmp(store.find(10), "novo") == 0);

   // Overflow: os MAIS ANTIGOS saem e o contador registra (nunca silencioso).
   store.clear();
   for (int32_t id = 1; id <= static_cast<int32_t>(STICKER_LONG_TEXT_CAP) + 2; ++id) {
      store.put(id, "texto");
   }
   EXPECT(store.count == STICKER_LONG_TEXT_CAP);
   EXPECT(store.dropped == 2);
   EXPECT(store.find(1) == nullptr);
   EXPECT(store.find(2) == nullptr);
   EXPECT(store.find(3) != nullptr);

   // Remove libera a vaga e limpa a entrada.
   const int32_t removed = 3 + STICKER_LONG_TEXT_CAP - 1;
   store.remove(removed);
   EXPECT(store.count == STICKER_LONG_TEXT_CAP - 1);
   EXPECT(store.find(removed) == nullptr);

   // Texto maior que o campo: trunca em STICKER_LONG_TEXT_MAX-1 sem estourar.
   char huge[STICKER_LONG_TEXT_MAX + 40];
   memset(huge, 'A', sizeof(huge) - 1);
   huge[sizeof(huge) - 1] = '\0';

   store.clear();
   EXPECT(store.put(99, huge));
   EXPECT(strlen(store.find(99)) == STICKER_LONG_TEXT_MAX - 1);
}

// ---------------------------------------------------------------------------------------------
// Visual snapshot queue (ETAPA 1): a rapid FALTA -> RETORNO keeps BOTH snapshots, in order; the
// overflow coalesces the oldest and reports it (never silently).
// ---------------------------------------------------------------------------------------------
void testVisualQueue() {
   VisualQueue q;
   q.clear();
   EXPECT(q.empty());

   const PowerState fall = makeState(false, false, true, false); // FALTA: fed by the offgrid
   const PowerState back = makeState(true, true, false, false);  // RETORNO: fed by the grid

   // Rapid FALTA -> RETORNO: both preserved, in chronological order.
   EXPECT(q.push(fall));
   EXPECT(q.push(back));
   EXPECT(q.count == 2);
   EXPECT_STATE(*q.front(), false, false, true, false);
   EXPECT_STATE(*q.back(), true, true, false, false); // o MAIS NOVO (a faixa publica este - achado F35)
   q.pop();
   EXPECT_STATE(*q.front(), true, true, false, false);
   EXPECT_STATE(*q.back(), true, true, false, false);
   q.pop();
   EXPECT(q.empty());
   EXPECT(q.back() == nullptr);

   // Overflow: the OLDEST is coalesced and reported.
   for (uint8_t i = 0; i < VISUAL_QUEUE_CAP; ++i) {
      EXPECT(q.push(makeState((i & 1) != 0, false, false, false)));
   }
   EXPECT(q.count == VISUAL_QUEUE_CAP);
   EXPECT(!q.push(makeState(true, false, false, true))); // full -> false (logged by the caller)
   EXPECT(q.count == VISUAL_QUEUE_CAP);
   EXPECT(q.dropped == 1);

   // -------------------------------------------------------------------------------------------
   // Back-dated snapshot: the FALTA snapshot is captured at the fall instant but only confirmed
   // REDE_FAIL_GRACE_MS later, when the states the ATS settled in between are already queued. It must
   // be pushed at the FRONT, otherwise the chat's LAST line shows the fall state instead of the
   // CURRENT one (measured 09/12/2026: the last line said alim_rede=1 while only the offgrid LED was
   // on, because the fall snapshot was appended after the newer states).
   // -------------------------------------------------------------------------------------------
   q.clear();

   const PowerState fallSnapshot = makeState(false, true, false, false); // fall instant: grid gone, still on the grid feed
   const PowerState settled      = makeState(false, false, false, false); // ATS transferred, nothing settled yet
   const PowerState currentState = makeState(false, false, true, false);  // CURRENT: only the offgrid LED on

   EXPECT(q.push(settled)); // confirmed between the fall and the FALTA confirmation
   EXPECT(q.push(currentState));
   EXPECT(q.pushFront(fallSnapshot));

   EXPECT(q.count == 3);
   EXPECT_STATE(*q.front(), false, true, false, false); // fall snapshot first: chronological order
   q.pop();
   EXPECT_STATE(*q.front(), false, false, false, false);
   q.pop();
   EXPECT_STATE(*q.front(), false, false, true, false); // the CURRENT state is the LAST line sent
   q.pop();
   EXPECT(q.empty());

   // A saturated queue REFUSES the back-dated snapshot instead of sacrificing the CURRENT state.
   for (uint8_t i = 0; i < VISUAL_QUEUE_CAP; ++i) {
      EXPECT(q.push(currentState));
   }
   EXPECT(q.dropped == 0);

   EXPECT(!q.pushFront(fallSnapshot)); // full -> false (logged by the caller)
   EXPECT(q.count == VISUAL_QUEUE_CAP);
   EXPECT(q.dropped == 1);
   EXPECT_STATE(*q.front(), false, false, true, false); // the queue was left untouched
}

// ---------------------------------------------------------------------------------------------
// ETAPA 1 visual decision: only a queued confirmed transition produces a line.
// ---------------------------------------------------------------------------------------------
void testVisualSendDecision() {
   EXPECT(visualNextSend(false) == VisualSendKind::RealChange); // queue non-empty
   EXPECT(visualNextSend(true) == VisualSendKind::None);        // queue empty

   // Achado F33 (09/12/2026 18:58): a fila VAZIA NAO significa "o chat ja mostra o estado atual". Nada e'
   // enviado durante a carencia (F16) e a transicao que ABRE a janela nao entra na fila, entao com a fila
   // vazia o snapshot da queda e' a UNICA linha faltando: ele entra (Append), senao o chat nunca mostra o
   // apagao e o RETORNO seguinte e' suprimido como duplicata do espelho velho.
   EXPECT(visualEnqueuePlan(true, true, false, true, false) == VisualEnqueuePlan::Append);
   // Sem nenhuma linha enviada nesta sessao (boot): tambem entra.
   EXPECT(visualEnqueuePlan(true, false, false, true, false) == VisualEnqueuePlan::Append);
   // Com um estado MAIS NOVO ja' na fila (o ATS comutou durante a janela), o snapshot entra na FRENTE:
   // ordem cronologica e ultima linha = estado atual (medido 09/12/2026 11:39).
   EXPECT(visualEnqueuePlan(false, true, false, true, true) == VisualEnqueuePlan::Prepend);
   // Sobras ANTERIORES a queda (uma linha que ainda nao saiu): o snapshot entra no fim delas.
   EXPECT(visualEnqueuePlan(false, true, false, true, false) == VisualEnqueuePlan::Append);
   // Nada a fazer quando o chat ja mostra exatamente este estado e nada esta' pendente.
   EXPECT(visualEnqueuePlan(true, true, true, true, false) == VisualEnqueuePlan::Skip);
   EXPECT(visualEnqueuePlan(true, true, true, false, false) == VisualEnqueuePlan::Skip);
   // Transicao confirmada (backDated falso) entra sempre no fim, mesmo repetindo o que ja' esta' pendente.
   EXPECT(visualEnqueuePlan(false, true, true, false, false) == VisualEnqueuePlan::Append);

   // Achado F16 (09/12/2026 13:27): o espelho de estado espera a carencia da queda e a sequencia
   // FALTA/RETORNO. Sem isso o "⚪ ⚪ 🟡 ⚪" entrou no chat ~20 s antes do "FALTOU LUZ!".
   EXPECT(visualHoldPending(true, false));  // carencia correndo: a queda pode ser confirmada
   EXPECT(visualHoldPending(false, true));  // sequencia em voo: o chat esta' sendo escrito
   EXPECT(visualHoldPending(true, true));   // os dois
   EXPECT(!visualHoldPending(false, false)); // chat livre: a linha sai na hora
}

// ---------------------------------------------------------------------------------------------
// Achado F34 (09/12/2026 19:31): veredito de TRANSPORTE do Telegram e publicacao IDEMPOTENTE da faixa de
// LEDs. A faixa apareceu DUAS vezes no chat porque o sendMessage saiu inteiro (write_ret=240), a resposta
// se perdeu (NO_DATA_TIMEOUT) e a retentativa criou outra mensagem - o id da primeira nunca foi lido e a
// primeira faixa ficou orfa. Separar "nao saiu" de "saiu sem resposta" e editar a mensagem-ancora em vez
// de criar outra sao as duas metades da correcao.
// ---------------------------------------------------------------------------------------------
void testTgTransport() {
   // Resposta HTTP completa: o veredito da API e' lido no corpo.
   EXPECT(classifyTgRequest(240, 240, true) == TgTransport::Confirmed);

   // Escrita integral e ZERO bytes de resposta (o caso medido): a acao PODE ter sido executada.
   EXPECT(classifyTgRequest(240, 240, false) == TgTransport::Ambiguous);

   // Escrita parcial: o HTTP/1.1 nao executa uma requisicao incompleta -> nada foi executado.
   EXPECT(classifyTgRequest(0, 240, false) == TgTransport::NotSent);
   EXPECT(classifyTgRequest(239, 240, false) == TgTransport::NotSent);

   // Requisicao vazia nunca conta como enviada.
   EXPECT(classifyTgRequest(0, 0, false) == TgTransport::NotSent);

   // Uma resposta completa nunca e' ambigua.
   EXPECT(classifyTgRequest(120, 240, true) == TgTransport::Confirmed);

   EXPECT(strcmp(tgTransportName(TgTransport::Confirmed), "CONFIRMADO") == 0);
   EXPECT(strcmp(tgTransportName(TgTransport::Ambiguous), "AMBIGUO") == 0);
   EXPECT(strcmp(tgTransportName(TgTransport::NotSent), "NAO_ENVIADO") == 0);

   // Retrocesso de 11/12/2026: a faixa NAO e' mais uma edicao da mensagem-ancora (uma edicao nao notifica o
   // grupo). Cada transicao publica uma mensagem nova, e o que decide o destino da fila e' o veredito do
   // transporte: publicada, ambigua (conta como publicada, para nao duplicar), transitoria (repete) ou fatal.
   EXPECT(visualBandOutcome(true, TgTransport::Confirmed, false) == VisualBandOutcome::Published);
   EXPECT(visualBandOutcome(true, TgTransport::Ambiguous, false) == VisualBandOutcome::Published);
   EXPECT(visualBandOutcome(false, TgTransport::Ambiguous, false) == VisualBandOutcome::Ambiguous);
   EXPECT(visualBandOutcome(false, TgTransport::NotSent, false) == VisualBandOutcome::Retry);
   EXPECT(visualBandOutcome(false, TgTransport::Confirmed, false) == VisualBandOutcome::Retry);
   EXPECT(visualBandOutcome(false, TgTransport::NotSent, true) == VisualBandOutcome::Abandon);
   EXPECT(visualBandOutcome(false, TgTransport::Confirmed, true) == VisualBandOutcome::Abandon);
}

// ---------------------------------------------------------------------------------------------
// Achado F35 (10/12/2026) + retrocesso de 11/12/2026: a faixa de estado viaja no FIM do texto do aviso
// FALTA/RETORNO (uma mensagem so', com o estado do INSTANTE da composicao) e, fora do aviso, e' uma mensagem
// propria por transicao. Nao existe mais mensagem-ancora a reeditar.
// ---------------------------------------------------------------------------------------------
void testVisualBand() {
   char band[VISUAL_BAND_MAX];

   visualLine(makeState(true, true, false, false), band, sizeof(band));
   // 🟢 🔵 ⚪ ⚪ + U+2063 (fecho invisivel)
   EXPECT(strcmp(band, "\xF0\x9F\x9F\xA2 \xF0\x9F\x94\xB5 \xE2\x9A\xAA \xE2\x9A\xAA\xE2\x81\xA3") == 0);

   visualLine(makeState(false, false, true, false), band, sizeof(band));
   // ⚪ ⚪ 🟡 ⚪ + U+2063 (fecho invisivel)
   EXPECT(strcmp(band, "\xE2\x9A\xAA \xE2\x9A\xAA \xF0\x9F\x9F\xA1 \xE2\x9A\xAA\xE2\x81\xA3") == 0);
   EXPECT(strlen(band) < VISUAL_BAND_MAX);

   // O fecho invisivel (U+2063, "\xE2\x81\xA3") fecha TODA faixa: e' ele que da' a bolha a largura normal de
   // uma mensagem. Nao e' espaco - nao pode haver espaco ASCII no fim, senao o Telegram apara a linha.
   EXPECT(strcmp(band + strlen(band) - strlen(LED_BAND_TAIL), LED_BAND_TAIL) == 0);
   EXPECT(band[strlen(band) - 1] != ' ');
   EXPECT(strlen(band) == strlen("\xE2\x9A\xAA \xE2\x9A\xAA \xF0\x9F\x9F\xA1 \xE2\x9A\xAA") + strlen(LED_BAND_TAIL));

   // Pior caso de largura: os quatro LEDs ACESOS (4 bytes cada) + 3 espacos + o fecho invisivel = 22 bytes,
   // que ainda cabem em VISUAL_BAND_MAX (23 com o NUL).
   visualLine(makeState(true, true, true, true), band, sizeof(band));
   EXPECT(strlen(band) == 22);
   EXPECT(strlen(band) + 1 <= VISUAL_BAND_MAX);
   EXPECT(strcmp(band + strlen(band) - strlen(LED_BAND_TAIL), LED_BAND_TAIL) == 0);

   // Duas linhas: o texto do aviso e, no FIM, a faixa (ordem F16 dentro da mesma mensagem).
   char text[VISUAL_CARRIER_BASE_MAX + VISUAL_BAND_MAX + 2];
   composeVisualText("FALTOU LUZ!", band, text, sizeof(text));
   EXPECT(strncmp(text, "FALTOU LUZ!\n", 12) == 0);
   EXPECT(strstr(text, band) == (text + 12)); // a faixa e' exatamente o resto da mensagem

   // Sem texto-base: a mensagem e' so' a faixa (mensagem propria da transicao).
   composeVisualText("", band, text, sizeof(text));
   EXPECT(strcmp(text, band) == 0);
   composeVisualText(nullptr, band, text, sizeof(text));
   EXPECT(strcmp(text, band) == 0);

   // O texto-base do banner de bancada tem de caber em VISUAL_CARRIER_BASE_MAX sem truncar a composicao
   // (base + '\n' + faixa): o aviso de boot tambem leva a faixa no fim.
   char bootBase[VISUAL_CARRIER_BASE_MAX];
   memset(bootBase, 'B', sizeof(bootBase) - 1);
   bootBase[sizeof(bootBase) - 1] = '\0';

   visualLine(makeState(true, false, false, true), band, sizeof(band));
   composeVisualText(bootBase, band, text, sizeof(text));
   EXPECT(strlen(text) == (VISUAL_CARRIER_BASE_MAX - 1) + 1 + strlen(band));
   EXPECT(strcmp(text + VISUAL_CARRIER_BASE_MAX, band) == 0); // a faixa fecha a mensagem do aviso

   // O espelho do chat (RAM) precisa acompanhar a faixa publicada DENTRO do aviso: depois do aviso o espelho
   // e' o estado daquela faixa. Se ele ficasse no estado de uma faixa anterior, uma transicao que voltasse
   // exatamente aquele estado seria descartada como duplicata e a faixa do aviso ficaria velha - o defeito
   // medido no ultimo RETORNO do ensaio de 10/12/2026.
   EXPECT(visualEnqueuePlan(true, true, false, false, false) == VisualEnqueuePlan::Append); // espelho atualizado
   EXPECT(visualEnqueuePlan(true, true, true, false, false) == VisualEnqueuePlan::Skip);    // espelho velho: descartaria

   // -------------------------------------------------------------------------------------------
   // Janela de coalescencia (requisito 2 do retrocesso): "offgrid desliga no segundo 0" e "gerador entra no
   // segundo 2" produzem UMA faixa, com o estado final. Enquanto a ultima transicao for recente, a faixa
   // espera; depois da janela ela sai. Overflow-safe (a conta e' feita em int32).
   // -------------------------------------------------------------------------------------------
   const uint32_t window = 2000;

   EXPECT(!visualBandQuietElapsed(0, 0, window));      // a transicao acabou de entrar
   EXPECT(!visualBandQuietElapsed(1999, 0, window));   // ainda dentro da janela
   EXPECT(visualBandQuietElapsed(2000, 0, window));    // janela vencida: publica
   EXPECT(visualBandQuietElapsed(5000, 0, window));
   EXPECT(!visualBandQuietElapsed(3000, 2000, window)); // uma segunda transicao reinicia a janela
   EXPECT(visualBandQuietElapsed(4000, 2000, window));
   EXPECT(visualBandQuietElapsed(10, 0, 0));            // janela 0: publica na hora
   // Perto do rollover de millis(): a subtracao em int32 continua respondendo certo.
   // lastQueuedAt = 0xFFFFFF00 + 2000 ms cai em 0x6D0 (depois de zerar).
   EXPECT(!visualBandQuietElapsed(0xFFFFFF00UL, 0xFFFFFE00UL, window));
   EXPECT(!visualBandQuietElapsed(0x00000100UL, 0xFFFFFF00UL, window)); // antes do prazo 0x6D0
   EXPECT(visualBandQuietElapsed(0x00001000UL, 0xFFFFFF00UL, window));   // depois do prazo
}

// ---------------------------------------------------------------------------------------------
// state.bin migration: an older image is an exact byte-prefix of the current layout (fields were
// only ever appended). The historical layouts 60/68/76/84/120 bytes are REAL fixtures: the byte
// prefix of a fully populated PersistedState IS the old on-flash layout. Each fixture is adopted
// into the current layout and every field that existed before it is preserved, while the fields
// introduced later start at their safe defaults. An unknown size is rejected.
// ---------------------------------------------------------------------------------------------
void testStateMigration() {
   const size_t sizes[13] = {60, 68, 76, 84, 120, 636, 764, 776, 1244, 1248, 1636, 1644, 1656};

   // 1636 (1.7.9/1.8.0) + o instante da mudanca do estado atual (Timestamp, 8 B) = 1644 (2.0.x..2.1.2).
   // Achado F38 (2.1.3): + o offset do Telegram em 64 bits no fim = 1644 + 4 de pad de alinhamento
   // do int64 + 8 = 1656.
   // Achado F40 (2.1.6): + os snapshots por evento da fila de avisos (2 x (bool + PowerState), um
   // par por posicao da fila) = 1672 no host e no alvo (medido: 1672 B nos dois).
   // Achado F41 (2.2.0): tgLastBootInAdmin ocupa o byte de PADDING apos tgPending2Power - o tamanho
   // continua 1672 B (medido), logo 1672 nao entra em kLegacySizes (ver state_store.h).
   EXPECT(sizeof(PersistedState) == 1672);

   for (size_t s = 0; s < 13; ++s) {
      const size_t size = sizes[s];
      const int fixtureFailures = failures;

      // Populate a full current-state image; the first `size` bytes are the historical layout.
      PersistedState full{};
      full.validReliable = true;
      full.power = makeState(true, false, false, true);
      full.alive.timestamp.kind = TsKind::Epoch;
      full.alive.timestamp.value = 111;
      full.alive.redeDisponivel = true;
      full.lastFallStickerId = 222;
      full.lastReturnStickerId = 333;
      // Exclusao adiada do sticker de RETORNO (achado F34): o campo so' existe a partir de 1248 B.
      full.retDeletePendingId = 4242;
      // Ancora da faixa de estado (achado F35): existe a partir de 1249 B.
      full.visualCarrierKind = static_cast<uint8_t>(VISUAL_CARRIER_ALERT);
      snprintf(full.visualCarrierBase, sizeof(full.visualCarrierBase), "%s", "FALTOU LUZ!");
      full.tgNotifiedRede = true;
      full.tgPending = true;
      full.tgForceNotify = true;
      full.tgTimestamp.kind = TsKind::Epoch;
      full.tgTimestamp.value = 444;
      full.tgPhase = TG_PHASE_TEXT_RET;
      full.tgAdjectiveIndex = 5;
      full.tgVerbIndex = 6;
      full.redeFailGraceActive = true;
      full.redeFailStarted.value = 555;
      full.tbLogHead = 0x0102;
      full.tbGapCount = 3;
      full.tgUpdateOffset = 999;
      // Offset de 64 bits (achado F38): so' existe na imagem atual; os prefixos historicos nao o tem.
      full.tgUpdateOffset64 = 3000000001LL;
      full.pendingBootReason = BOOT_REASON_OTA;
      full.otaRequested = true;
      full.lastVisualMessageId = 777;
      full.visualDeletePendingId = 888;
      full.lastBootMessageId = 999;
      full.bootDeletePendingId = 1010;
      // Dono do aviso de boot (achado F41): so' existe na imagem atual; os prefixos nascem false.
      full.tgLastBootInAdmin = true;
      full.powerSince.kind = TsKind::Epoch;
      full.powerSince.value = 660;
      // Fill the visual queue so its preservation (>= 120 bytes) can be checked below.
      full.visualQueue.push(makeState(false, false, true, false));
      full.visualQueue.push(makeState(true, true, false, false));

      uint8_t fixture[sizeof(PersistedState)];
      memcpy(fixture, &full, size);

      EXPECT(StateMigration::isLegacySize(size));

      // Poison the whole destination to prove the adoption reinitialises it.
      PersistedState m{};
      memset(reinterpret_cast<uint8_t *>(&m), 0xAA, sizeof(m));

      EXPECT(StateMigration::adopt(fixture, size, m));

      // Fields present in EVERY historical layout (< 60 bytes): always preserved.
      EXPECT(m.validReliable);
      EXPECT_STATE(m.power, true, false, false, true);
      EXPECT(m.alive.redeDisponivel);
      EXPECT(m.alive.timestamp.value == 111);
      EXPECT(m.lastFallStickerId == 222);
      EXPECT(m.lastReturnStickerId == 333);
      EXPECT(m.tgNotifiedRede);
      EXPECT(m.tgPending);
      EXPECT(m.tgForceNotify);
      EXPECT(m.tgPhase == TG_PHASE_TEXT_RET);
      EXPECT(m.tgAdjectiveIndex == 5);
      EXPECT(m.tgVerbIndex == 6);
      EXPECT(m.redeFailGraceActive);
      EXPECT(m.tbLogHead == 0x0102);
      EXPECT(m.tbGapCount == 3);

      // tgUpdateOffset / pendingBootReason / otaRequested exist from 68 bytes on.
      if (size >= 68) {
         EXPECT(m.tgUpdateOffset == 999);
         EXPECT(m.pendingBootReason == BOOT_REASON_OTA);
         EXPECT(m.otaRequested);
      } else {
         EXPECT(m.tgUpdateOffset == 0);
         EXPECT(m.pendingBootReason == BOOT_REASON_NONE);
         EXPECT(!m.otaRequested);
      }

      // Offset de 64 bits (achado F38, apendice depois de 1644): os prefixos ate' 1644 nao tem o
      // campo e a PONTE do adopt() copia o legado int32 quando ele existe (>= 68 B); a partir de
      // 1656 B (2.1.3+) o campo de 64 bits JA' existe e nunca e' sobrescrito pela ponte.
      if (size >= 1656) {
         EXPECT(m.tgUpdateOffset64 == 3000000001LL);
      } else if (size >= 68) {
         EXPECT(m.tgUpdateOffset64 == 999);
      } else {
         EXPECT(m.tgUpdateOffset64 == 0);
      }

      // The visual-line ids exist from 76 bytes on.
      if (size >= 76) {
         EXPECT(m.lastVisualMessageId == 777);
         EXPECT(m.visualDeletePendingId == 888);
      } else {
         EXPECT(m.lastVisualMessageId == 0);
         EXPECT(m.visualDeletePendingId == 0);
      }

      // The reboot-notice ids exist from 84 bytes on.
      if (size >= 84) {
         EXPECT(m.lastBootMessageId == 999);
         EXPECT(m.bootDeletePendingId == 1010);
      } else {
         EXPECT(m.lastBootMessageId == 0);
         EXPECT(m.bootDeletePendingId == 0);
      }

      // The visual queue exists from 120 bytes on.
      if (size >= 120) {
         EXPECT(m.visualQueue.count == 2);
         EXPECT_STATE(*m.visualQueue.front(), false, false, true, false);
      } else {
         EXPECT(m.visualQueue.empty());
         EXPECT(m.visualQueue.count == 0);
      }
      EXPECT(m.visualQueue.dropped == 0);

      // The sticker-maintenance fields (appended after 120) always start at their safe defaults:
      // no artificial deletion and no artificial edit for events created before the upgrade.
      EXPECT(m.fallMaint.stickerId == 0);
      EXPECT(m.fallMaint.textId == 0);
      EXPECT(m.fallMaint.state == 0);
      EXPECT(m.returnMaint.stickerId == 0);
      EXPECT(m.returnMaint.state == 0);
      EXPECT(m.editQueue.empty());
      EXPECT(m.editQueue.count == 0);

      // The asset URL (appended after 636) always starts EMPTY: an upgraded image never carries a
      // stale download endpoint, and the OTA boot aborts explicitly when it is missing.
      EXPECT(m.otaAssetUrl[0] == 0);

      // A fila de avisos FALTA/RETORNO (achado F11, apendice depois de 764) herda o caso normal de uma
      // FALTA pendente: direcao rede=0 e nenhum segundo evento (o adopt zera o struct, entao o carimbo
      // novo fica zerado e nunca e' usado enquanto nao houver um segundo evento).
      EXPECT(!m.tgPendingRede);
      EXPECT(!m.tgPending2);
      EXPECT(m.tgPending2Ts.value == 0);

      // Duracao da queda e textos longos (apendice depois de 776): comecam zerados e sem entradas.
      EXPECT(m.lastFallTs.value == 0);
      EXPECT(m.longTexts.count == 0);
      EXPECT(m.longTexts.find(1) == nullptr);

      // Exclusao adiada do sticker de RETORNO (achado F34, apendice depois de 1244): um state.bin de
      // 1.7.5..1.7.7 nao tem o campo e ele precisa nascer zerado (nada a apagar).
      if (size >= 1248) {
         EXPECT(m.retDeletePendingId == 4242);
      } else {
         EXPECT(m.retDeletePendingId == 0);
      }

      // Ancora da faixa de estado (achado F35, apendice depois de 1248): um state.bin de 1.7.8 nao tem os
      // campos e eles precisam nascer "sem ancora" - a primeira faixa da sessao e' publicada do zero.
      if (size >= 1249) {
         EXPECT(m.visualCarrierKind == static_cast<uint8_t>(VISUAL_CARRIER_ALERT));
         EXPECT(strcmp(m.visualCarrierBase, "FALTOU LUZ!") == 0);
      } else {
         EXPECT(m.visualCarrierKind == 0);
         EXPECT(m.visualCarrierBase[0] == 0);
      }

      // Instante da mudanca do estado atual (rodada final, apendice depois de 1636): um state.bin de
      // 1.7.9 ou anterior nao tem o campo, entao ele nasce "desconhecido" (value 0) - o /s diz
      // "duracao desconhecida" ate' a proxima transicao. A partir de 1644 (2.0.x+) ele e' preservado.
      if (size >= 1644) {
         EXPECT(m.powerSince.value == 660);
      } else {
         EXPECT(m.powerSince.value == 0);
      }

      // Snapshots por evento da fila de avisos (achado F40, apendice depois de 1656): nenhum prefixo
      // historico tem os campos, entao nascem INVALIDOS - um evento pendente herdado cai para o
      // estado atual (comportamento pre-F40) em vez de publicar um snapshot zerado/inventado.
      EXPECT(!m.tgPendingPowerValid);
      EXPECT(!m.tgPending2PowerValid);
      EXPECT(!m.tgPending2);

      // Dono do aviso de boot (achado F41, byte de padding no fim): todo prefixo historico nasce
      // no PRINCIPAL (false) - a verdade historica (chat unico). A imagem actual (1672 B) preserva.
      EXPECT(!m.tgLastBootInAdmin);

      printf("  migracao %3u B -> %u B: %s\n", static_cast<unsigned>(size), static_cast<unsigned>(sizeof(PersistedState)),
             (failures == fixtureFailures) ? "OK" : "FALHOU");
   }

   // The current size is accepted. 156 (an abandoned format that was never installed) and any
   // other size are rejected: the image is never partially interpreted.
   EXPECT(StateMigration::isKnownSize(sizeof(PersistedState)));
   EXPECT(!StateMigration::isKnownSize(156));
   EXPECT(!StateMigration::isKnownSize(85));
   EXPECT(!StateMigration::isKnownSize(sizeof(PersistedState) + 1));

   // Imagem ATUAL (1656 B, achado F38): o campo de 64 bits vem preenchido e a PONTE do adopt() nao
   // pode sobrescreve-lo com o legado int32.
   {
      PersistedState full{};
      full.tgUpdateOffset = 999;
      full.tgUpdateOffset64 = 3000000001LL;

      PersistedState m{};
      EXPECT(StateMigration::adopt(reinterpret_cast<const uint8_t *>(&full), sizeof(PersistedState), m));
      EXPECT(m.tgUpdateOffset64 == 3000000001LL);
      EXPECT(StateMigration::effectiveUpdateOffset(m) == 3000000001LL);
   }

   // Imagem ATUAL (1672 B, achado F40): os snapshots por evento sao preservados quando validos.
   {
      PersistedState full{};
      full.tgPending = true;
      full.tgPendingPowerValid = true;
      full.tgPendingPower = makeState(false, false, true, false);
      full.tgPending2 = true;
      full.tgPending2PowerValid = true;
      full.tgPending2Power = makeState(true, true, false, false);

      PersistedState m{};
      EXPECT(StateMigration::adopt(reinterpret_cast<const uint8_t *>(&full), sizeof(PersistedState), m));
      EXPECT(m.tgPendingPowerValid);
      EXPECT_STATE(m.tgPendingPower, false, false, true, false);
      EXPECT(m.tgPending2PowerValid);
      EXPECT_STATE(m.tgPending2Power, true, true, false, false);
   }

   // Imagem ATUAL (1672 B, achado F41): o dono do aviso de boot e' preservado nos dois sentidos.
   {
      PersistedState full{};
      full.tgLastBootInAdmin = true;

      PersistedState m{};
      EXPECT(StateMigration::adopt(reinterpret_cast<const uint8_t *>(&full), sizeof(PersistedState), m));
      EXPECT(m.tgLastBootInAdmin);

      full.tgLastBootInAdmin = false;
      EXPECT(StateMigration::adopt(reinterpret_cast<const uint8_t *>(&full), sizeof(PersistedState), m));
      EXPECT(!m.tgLastBootInAdmin);
   }

   // effectiveUpdateOffset: 64 bits vence quando avancou; senao o legado; zero quando nada foi visto.
   {
      PersistedState s{};
      EXPECT(StateMigration::effectiveUpdateOffset(s) == 0);
      s.tgUpdateOffset = 999;
      EXPECT(StateMigration::effectiveUpdateOffset(s) == 999);
      s.tgUpdateOffset64 = 3000000001LL;
      EXPECT(StateMigration::effectiveUpdateOffset(s) == 3000000001LL);
   }

   uint8_t junk[120] = {0};
   PersistedState untouched{};

   EXPECT(!StateMigration::adopt(junk, 156, untouched));
   EXPECT(!StateMigration::adopt(junk, 85, untouched));
   EXPECT(!StateMigration::adopt(junk, 60 + 1, untouched));
}

// ---------------------------------------------------------------------------------------------
// Sticker maintenance policy (absolute-time windows): keep before 36 h, delete from 36 h to 48 h,
// retry every 15 min (or the API retry_after), give up past 48 h; the text edit is independent of
// the 48 h limit.
// ---------------------------------------------------------------------------------------------
void testStickerPolicy() {
   const uint32_t sent = 1000000u;
   const uint32_t start = sent + STICKER_DELETE_START_S; // 36 h
   const uint32_t ttl = sent + STICKER_TTL_S;            // 48 h

   EXPECT(STICKER_DELETE_START_S == 129600u);
   EXPECT(STICKER_TTL_S == 172800u);
   EXPECT(STICKER_RETRY_S == 900u);

   const StickerMaintState waiting = StickerMaintState::Waiting;
   const StickerMaintState deleting = StickerMaintState::DeletePending;
   const StickerMaintState editing = StickerMaintState::EditPending;

   // 1. before 36 h: nothing to do.
   EXPECT(stickerDecide(waiting, sent, 0, start - 1) == StickerAction::None);
   EXPECT(stickerDecide(deleting, sent, 0, start - 1) == StickerAction::None);

   // 2. at 36 h: start deleting.
   EXPECT(stickerDecide(waiting, sent, 0, start) == StickerAction::Delete);

   // 3. a failed attempt gates the next one for 15 min.
   EXPECT(stickerDecide(deleting, sent, start + STICKER_RETRY_S, start) == StickerAction::None);
   EXPECT(stickerDecide(deleting, sent, start + STICKER_RETRY_S, start + STICKER_RETRY_S) == StickerAction::Delete);

   // 4. a 429 retry_after longer than 15 min is honoured (gate far in the future).
   EXPECT(stickerDecide(deleting, sent, start + 3000, start + 2900) == StickerAction::None);

   // 11. 48 h passed without success: give up (never schedules past the limit).
   EXPECT(stickerDecide(deleting, sent, 0, ttl) == StickerAction::GiveUp);

   // 5/12. EditPending ignores the 48 h limit and only honours its own gate.
   EXPECT(stickerDecide(editing, sent, 0, ttl + 100000) == StickerAction::Edit);
   EXPECT(stickerDecide(editing, sent, ttl + 100001, ttl + 100000) == StickerAction::None);

   // Done / Expired / None: nothing, ever.
   EXPECT(stickerDecide(StickerMaintState::Done, sent, 0, start) == StickerAction::None);
   EXPECT(stickerDecide(StickerMaintState::Expired, sent, 0, start) == StickerAction::None);
   EXPECT(stickerDecide(StickerMaintState::None, sent, 0, start) == StickerAction::None);

   // An unknown send instant cannot be scheduled.
   EXPECT(stickerDecide(waiting, 0, 0, ttl) == StickerAction::None);
}

// ---------------------------------------------------------------------------------------------
// Persisted edit queue: FALTA and RETORNO are independent entries, order is preserved and the
// overflow coalesces the oldest (reported, never silent).
// ---------------------------------------------------------------------------------------------
void testStickerQueue() {
   StickerEditQueue q;
   EXPECT(q.empty());
   EXPECT(q.front() == nullptr);

   StickerEvent a{};
   a.textId = 11;
   a.state = static_cast<uint8_t>(StickerMaintState::EditPending);
   StickerEvent b{};
   b.textId = 22;
   b.state = static_cast<uint8_t>(StickerMaintState::EditPending);

   EXPECT(q.push(a));
   EXPECT(q.push(b));
   EXPECT(q.count == 2);
   EXPECT(q.front()->textId == 11);
   q.pop();
   EXPECT(q.front()->textId == 22);
   q.pop();
   EXPECT(q.empty());

   // Overflow: the OLDEST is coalesced and counted.
   for (uint8_t i = 0; i < STICKER_EDIT_QUEUE_CAP; ++i) {
      StickerEvent e{};
      e.textId = 100 + i;
      EXPECT(q.push(e));
   }
   EXPECT(q.count == STICKER_EDIT_QUEUE_CAP);

   StickerEvent extra{};
   extra.textId = 999;
   EXPECT(!q.push(extra));
   EXPECT(q.count == STICKER_EDIT_QUEUE_CAP);
   EXPECT(q.dropped == 1);
   EXPECT(q.front()->textId == 101); // 100 was coalesced away
}

// ---------------------------------------------------------------------------------------------
// The intended runtime flow, exercised through the pure decisions. The runtime in main.cpp makes
// exactly these state transitions.
// ---------------------------------------------------------------------------------------------
void testStickerFlow() {
   const uint32_t sent = 1000000u;
   const uint32_t start = sent + STICKER_DELETE_START_S;

   EXPECT(stickerDecide(StickerMaintState::Waiting, sent, 0, start - 1) == StickerAction::None); // 1
   EXPECT(stickerDecide(StickerMaintState::Waiting, sent, 0, start) == StickerAction::Delete);   // 2

   // 3. transient failure -> next attempt 15 min later.
   const uint32_t next = start + STICKER_RETRY_S;
   EXPECT(stickerDecide(StickerMaintState::DeletePending, sent, next, start + 1) == StickerAction::None);
   EXPECT(stickerDecide(StickerMaintState::DeletePending, sent, next, next) == StickerAction::Delete);

   // 5/6. deletion confirmed -> EditPending -> edit -> Done.
   EXPECT(stickerDecide(StickerMaintState::EditPending, sent, 0, next) == StickerAction::Edit);
   EXPECT(stickerDecide(StickerMaintState::Done, sent, 0, next) == StickerAction::None);

   // 7. a failed edit keeps EditPending and retries 15 min later.
   EXPECT(stickerDecide(StickerMaintState::EditPending, sent, next + STICKER_RETRY_S, next) == StickerAction::None);
   EXPECT(stickerDecide(StickerMaintState::EditPending, sent, next + STICKER_RETRY_S, next + STICKER_RETRY_S) == StickerAction::Edit);

   // 8/9/13. the decisions are pure absolute-time functions: a reboot (re-loading the persisted
   // state) or a reconnection inside the window yields exactly the same answer.
   EXPECT(stickerDecide(StickerMaintState::DeletePending, sent, 0, start) == StickerAction::Delete);
   EXPECT(stickerDecide(StickerMaintState::EditPending, sent, 0, start) == StickerAction::Edit);
   EXPECT(stickerDecide(StickerMaintState::DeletePending, sent, start - 5000, start + 1000) == StickerAction::Delete);

   // 10. FALTA and RETORNO are independent absolute-time timers (different send instants).
   const uint32_t sentRet = sent + 17;
   EXPECT(stickerDecide(StickerMaintState::Waiting, sent, 0, sentRet + STICKER_DELETE_START_S) == StickerAction::Delete);
   EXPECT(stickerDecide(StickerMaintState::Waiting, sentRet, 0, sentRet + STICKER_DELETE_START_S) == StickerAction::Delete);
   EXPECT(stickerDecide(StickerMaintState::Waiting, sentRet, 0, sent + STICKER_DELETE_START_S) == StickerAction::None);
}

// ---------------------------------------------------------------------------------------------
// Telegram command recognition (/s, /reboot, /ota). The caller normalises the text (trim +
// lowercase) before calling classifyTgCommand(), exactly as Telegram::processUpdates() does.
// ---------------------------------------------------------------------------------------------
void testTgCommandParsing() {
   EXPECT(classifyTgCommand("/s") == TgCommand::Status);
   EXPECT(classifyTgCommand("/reboot") == TgCommand::Reboot);
   EXPECT(classifyTgCommand("/ota") == TgCommand::Ota);

   // 1.7.7: /help | /h (o mesmo par do MoniRes_ESP32).
   EXPECT(classifyTgCommand("/help") == TgCommand::Help);
   EXPECT(classifyTgCommand("/h") == TgCommand::Help);

   // 1.7.7: /ota force - o UNICO argumento aceito pelo /ota. Espacos repetidos sao separadores.
   EXPECT(classifyTgCommand("/ota force") == TgCommand::OtaForce);
   EXPECT(classifyTgCommand("/ota  force") == TgCommand::OtaForce);

   // 1.8.0 (achado F37): /ota force em DOIS PASSOS - "force ok" confirma o pedido armado.
   EXPECT(classifyTgCommand("/ota force ok") == TgCommand::OtaForceConfirm);
   EXPECT(classifyTgCommand("/ota  force   ok") == TgCommand::OtaForceConfirm);

   // Qualquer outro argumento INVALIDA o comando (nada e' instalado por engano).
   EXPECT(classifyTgCommand("/ota now") == TgCommand::None);
   EXPECT(classifyTgCommand("/ota force now") == TgCommand::None);
   EXPECT(classifyTgCommand("/ota ok") == TgCommand::None);
   EXPECT(classifyTgCommand("/ota force okay") == TgCommand::None);
   EXPECT(classifyTgCommand("/ota force ok now") == TgCommand::None);
   EXPECT(classifyTgCommand("/otaforce") == TgCommand::None);
   EXPECT(classifyTgCommand("/otaf") == TgCommand::None);
   EXPECT(classifyTgCommand("/help me") == TgCommand::None);
   EXPECT(classifyTgCommand("/h now") == TgCommand::None);
   EXPECT(classifyTgCommand("/reboot now") == TgCommand::None);

   // Anything that is not one of the exact commands is ignored.
   EXPECT(classifyTgCommand("/sstatus") == TgCommand::None);
   EXPECT(classifyTgCommand("/sx") == TgCommand::None);
   EXPECT(classifyTgCommand("/hx") == TgCommand::None);
   EXPECT(classifyTgCommand("/") == TgCommand::None);
   EXPECT(classifyTgCommand("") == TgCommand::None);
   EXPECT(classifyTgCommand("/s now") == TgCommand::None);
   // Enderecamento a bot nao existe (mesma regra do MoniRes_ESP32).
   EXPECT(classifyTgCommand("/s@MonitoraBot") == TgCommand::None);
   EXPECT(classifyTgCommand("/ota@MonitoraBot force") == TgCommand::None);
   EXPECT(classifyTgCommand(nullptr) == TgCommand::None);
}

// ---------------------------------------------------------------------------------------------
// Achado F41: roteamento principal/ADMIN (um bot, dois chats) + leitura tolerante a "@bot" SO'
// para a recusa no principal. A execucao continua estrita; o parse de chat_id e' estrito.
// ---------------------------------------------------------------------------------------------
void testTgAdminRouting() {
   const long long kMain = -1001234567890LL;
   const long long kAdmin = 123456789LL;

   // Parse estrito de chat_id.
   EXPECT(tgChatIdFromText("-1001234567890") == kMain);
   EXPECT(tgChatIdFromText("123456789") == kAdmin);
   EXPECT(tgChatIdFromText("0") == 0);
   EXPECT(tgChatIdFromText("") == 0);
   EXPECT(tgChatIdFromText(nullptr) == 0);
   EXPECT(tgChatIdFromText("-") == 0);
   EXPECT(tgChatIdFromText("abc") == 0);
   EXPECT(tgChatIdFromText("12a") == 0);
   EXPECT(tgChatIdFromText(" 123") == 0);
   EXPECT(tgChatIdFromText("123 ") == 0);
   EXPECT(tgChatIdFromText("+123") == 0);
   EXPECT(tgChatIdFromText("COLOQUE_O_CHAT_ID") == 0);

   // Split configurado: so' com ambos validos e distintos.
   EXPECT(tgAdminSplitConfigured(kMain, kAdmin));
   EXPECT(!tgAdminSplitConfigured(kMain, kMain)); // legado (ADMIN == principal)
   EXPECT(!tgAdminSplitConfigured(kMain, 0));
   EXPECT(!tgAdminSplitConfigured(0, kAdmin));
   EXPECT(!tgAdminSplitConfigured(0, 0));

   // Origem por chat.
   EXPECT(tgChatOriginOf(kMain, kMain, kAdmin) == TgChatOrigin::Main);
   EXPECT(tgChatOriginOf(kAdmin, kMain, kAdmin) == TgChatOrigin::Admin);
   EXPECT(tgChatOriginOf(-999, kMain, kAdmin) == TgChatOrigin::Other);
   EXPECT(tgChatOriginOf(0, kMain, kAdmin) == TgChatOrigin::Other);
   EXPECT(tgChatOriginOf(kMain, kMain, kMain) == TgChatOrigin::Main); // legado: tudo e' Main
   EXPECT(tgChatOriginOf(kMain, kMain, 0) == TgChatOrigin::Main);     // ADMIN invalido: legado

   // Roteamento: split + ADMIN sao -> principal recusa, ADMIN executa.
   EXPECT(tgCommandRoute(TgChatOrigin::Main, true, false) == TgCommandRoute::RefuseInMain);
   EXPECT(tgCommandRoute(TgChatOrigin::Admin, true, false) == TgCommandRoute::Execute);
   EXPECT(tgCommandRoute(TgChatOrigin::Other, true, false) == TgCommandRoute::Ignore);
   // Legado (sem split): principal executa como antes do F41.
   EXPECT(tgCommandRoute(TgChatOrigin::Main, false, false) == TgCommandRoute::Execute);
   // Latch de fallback: principal volta a executar; ADMIN continua a executar.
   EXPECT(tgCommandRoute(TgChatOrigin::Main, true, true) == TgCommandRoute::Execute);
   EXPECT(tgCommandRoute(TgChatOrigin::Admin, true, true) == TgCommandRoute::Execute);
   EXPECT(tgCommandRoute(TgChatOrigin::Other, true, true) == TgCommandRoute::Ignore);
   EXPECT(tgCommandRoute(TgChatOrigin::Admin, false, false) == TgCommandRoute::Ignore);

   // Erro fatal DE DESTINO (arma o latch do fallback): so' 403 e 400 chat not found/id empty.
   EXPECT(tgErrorIsAdminDestinationFatal(403, "Forbidden: bot was blocked by the user"));
   EXPECT(tgErrorIsAdminDestinationFatal(403, "Forbidden: bot was kicked from the supergroup chat"));
   EXPECT(tgErrorIsAdminDestinationFatal(400, "Bad Request: chat not found"));
   EXPECT(tgErrorIsAdminDestinationFatal(400, "Bad Request: chat_id is empty"));
   EXPECT(!tgErrorIsAdminDestinationFatal(401, "Unauthorized"));
   EXPECT(!tgErrorIsAdminDestinationFatal(409, "Conflict: terminated by other getUpdates request"));
   EXPECT(!tgErrorIsAdminDestinationFatal(429, "Too Many Requests: retry after 30"));
   EXPECT(!tgErrorIsAdminDestinationFatal(500, "Internal Server Error"));
   EXPECT(!tgErrorIsAdminDestinationFatal(400, "Bad Request: message text is empty"));
   EXPECT(!tgErrorIsAdminDestinationFatal(400, "Bad Request: wrong file identifier/HTTP url specified"));
   EXPECT(!tgErrorIsAdminDestinationFatal(0, ""));
   EXPECT(tgErrorIsAdminDestinationFatal(403, nullptr)); // 403 dispensa a descricao

   // Leitura tolerante SO' para a recusa: "/s@Bot" em grupo classifica; a execucao estrita nao.
   EXPECT(classifyTgCommandForRefusal("/s@MoniDGBot") == TgCommand::Status);
   EXPECT(classifyTgCommand("/s@MoniDGBot") == TgCommand::None);
   EXPECT(classifyTgCommandForRefusal("/reboot@MoniDGBot") == TgCommand::Reboot);
   EXPECT(classifyTgCommandForRefusal("/ota@MoniDGBot force") == TgCommand::OtaForce);
   EXPECT(classifyTgCommandForRefusal("/ota@MoniDGBot force ok") == TgCommand::OtaForceConfirm);
   EXPECT(classifyTgCommandForRefusal("/help@MoniDGBot") == TgCommand::Help);
   EXPECT(classifyTgCommandForRefusal("/h@MoniDGBot") == TgCommand::Help);
   EXPECT(classifyTgCommandForRefusal("/s") == TgCommand::Status); // sem '@': igual ao estrito
   EXPECT(classifyTgCommandForRefusal("/ota force ok") == TgCommand::OtaForceConfirm);

   // Invalidos continuam invalidos tambem para a recusa (nao e' comando: nem recusa).
   EXPECT(classifyTgCommandForRefusal("/s@") == TgCommand::None);
   EXPECT(classifyTgCommandForRefusal("/s @MoniDGBot") == TgCommand::None);
   EXPECT(classifyTgCommandForRefusal("/ota force@MoniDGBot") == TgCommand::None);
   EXPECT(classifyTgCommandForRefusal("/s@MoniDGBot@outro") == TgCommand::None);
   EXPECT(classifyTgCommandForRefusal("/sx@MoniDGBot") == TgCommand::None);
   EXPECT(classifyTgCommandForRefusal("/s now@MoniDGBot") == TgCommand::None);
   EXPECT(classifyTgCommandForRefusal("/ota@MoniDGBot now") == TgCommand::None);
   EXPECT(classifyTgCommandForRefusal("") == TgCommand::None);
   EXPECT(classifyTgCommandForRefusal(nullptr) == TgCommand::None);
   EXPECT(classifyTgCommandForRefusal("@MoniDGBot") == TgCommand::None);
}

// ---------------------------------------------------------------------------------------------
// /ota force em dois passos (achado F37): a confirmacao so' vale para um pedido ARMADO e dentro da
// janela. O chamador consome o pedido sempre, portanto um "/ota force ok" solto nunca instala nada.
// ---------------------------------------------------------------------------------------------
void testOtaForceConfirmation() {
   constexpr uint32_t window = 30000UL; // TELEGRAM_OTA_FORCE_CONFIRM_MS (30 s)

   EXPECT(!otaForceConfirmValid(false, 0, window));         // nada armado
   EXPECT(!otaForceConfirmValid(false, 1000, window));      // nada armado, com tempo decorrido
   EXPECT(otaForceConfirmValid(true, 0, window));           // confirmacao imediata
   EXPECT(otaForceConfirmValid(true, 15000, window));       // no meio da janela
   EXPECT(otaForceConfirmValid(true, window, window));      // limite, inclusive
   EXPECT(!otaForceConfirmValid(true, window + 1, window)); // 1 ms depois: expirou

   // Janela 0: apenas a confirmacao instantanea vale (e o pedido continua sendo de uso unico).
   EXPECT(otaForceConfirmValid(true, 0, 0));
   EXPECT(!otaForceConfirmValid(true, 1, 0));
}

// ---------------------------------------------------------------------------------------------
// /s status message: uptime formatting (d/h/m/s, no leading zeros, units omitted by magnitude), the
// version (passed in, never hard-coded) and the four energy indicators.
// ---------------------------------------------------------------------------------------------
void testStatusMessage() {
   char buf[64];

   // Uptime: units are omitted by MAGNITUDE, never by a zero value; seconds are always shown.
   formatUptime(0, buf, sizeof(buf));
   EXPECT(strcmp(buf, "0m 0s") == 0);
   formatUptime(25UL * 1000UL, buf, sizeof(buf));
   EXPECT(strcmp(buf, "0m 25s") == 0);
   formatUptime((42UL * 60UL + 25UL) * 1000UL, buf, sizeof(buf));
   EXPECT(strcmp(buf, "42m 25s") == 0);
   formatUptime((59UL * 60UL + 59UL) * 1000UL, buf, sizeof(buf));
   EXPECT(strcmp(buf, "59m 59s") == 0);
   formatUptime(60UL * 60UL * 1000UL, buf, sizeof(buf));
   EXPECT(strcmp(buf, "1h 0m 0s") == 0);
   formatUptime(((7UL * 60UL + 42UL) * 60UL + 25UL) * 1000UL, buf, sizeof(buf));
   EXPECT(strcmp(buf, "7h 42m 25s") == 0);
   formatUptime(24UL * 60UL * 60UL * 1000UL - 1000UL, buf, sizeof(buf)); // 23h 59m 59s
   EXPECT(strcmp(buf, "23h 59m 59s") == 0);
   formatUptime(24UL * 60UL * 60UL * 1000UL, buf, sizeof(buf));
   EXPECT(strcmp(buf, "1d 0h 0m 0s") == 0);
   formatUptime(((3UL * 24UL * 60UL + 7UL * 60UL + 42UL) * 60UL + 25UL) * 1000UL, buf, sizeof(buf));
   EXPECT(strcmp(buf, "3d 7h 42m 25s") == 0); // the requested example

   // The "Energia" line has only FOUR indicators, in the fixed order, each one its OWN channel.
   energyIndicators(makeState(true, false, false, false), buf, sizeof(buf));
   EXPECT(strcmp(buf, "\xF0\x9F\x9F\xA2 \xE2\x9A\xAA \xE2\x9A\xAA \xE2\x9A\xAA") == 0); // rede on
   energyIndicators(makeState(false, true, false, false), buf, sizeof(buf));
   EXPECT(strcmp(buf, "\xE2\x9A\xAA \xF0\x9F\x94\xB5 \xE2\x9A\xAA \xE2\x9A\xAA") == 0); // rede de alimentacao on
   energyIndicators(makeState(false, false, true, false), buf, sizeof(buf));
   EXPECT(strcmp(buf, "\xE2\x9A\xAA \xE2\x9A\xAA \xF0\x9F\x9F\xA1 \xE2\x9A\xAA") == 0); // offgrid on
   energyIndicators(makeState(false, false, false, true), buf, sizeof(buf));
   EXPECT(strcmp(buf, "\xE2\x9A\xAA \xE2\x9A\xAA \xE2\x9A\xAA \xF0\x9F\x94\xB4") == 0); // gerador on
   energyIndicators(makeState(true, true, true, true), buf, sizeof(buf));
   EXPECT(strcmp(buf, "\xF0\x9F\x9F\xA2 \xF0\x9F\x94\xB5 \xF0\x9F\x9F\xA1 \xF0\x9F\x94\xB4") == 0); // all on
   energyIndicators(makeState(false, false, false, false), buf, sizeof(buf));
   EXPECT(strcmp(buf, "\xE2\x9A\xAA \xE2\x9A\xAA \xE2\x9A\xAA \xE2\x9A\xAA") == 0); // all off

   // Whole message (1.7.7): the boot diagnostics that the production boot notice stopped publishing,
   // on demand, plus the version, the uptime and the Energia line.
   const uint32_t uptime = ((3UL * 24UL * 60UL + 7UL * 60UL + 42UL) * 60UL + 25UL) * 1000UL; // 3d 7h 42m 25s
   const PowerState s = makeState(true, true, false, false);

   StatusInfo info;
   info.deviceId = "DG-01";
   info.version = "1.6.0";
   info.bootCount = 43;
   info.bootReason = "Energização";
   info.uptimeMs = uptime;
   info.wifiUp = true;
   info.ip = "192.168.68.61";
   info.rssi = -64;
   info.freeHeap = 234352;
   info.minFreeHeap = 227656;

   char msg[768];
   buildStatusMessage(s, info, msg, sizeof(msg));

   EXPECT(strstr(msg, "MoniDG DG-01 | boot #43") != nullptr);
   EXPECT(strstr(msg, "\nFirmware: 1.6.0") != nullptr);
   EXPECT(strstr(msg, "\nMotivo: Energização") != nullptr);
   EXPECT(strstr(msg, "\nUptime: 3d 7h 42m 25s") != nullptr);
   EXPECT(strstr(msg, "\nRede: 192.168.68.61 (-64 dBm)") != nullptr);
   EXPECT(strstr(msg, "\nHeap: 228k livre, min 222k") != nullptr);
   // Pedido de produto (12/12/2026): "Rodou antes:" e "Hora:" sairam do /s (e do aviso de boot).
   EXPECT(strstr(msg, "Rodou antes") == nullptr);
   EXPECT(strstr(msg, "\nHora:") == nullptr);
   EXPECT(strstr(msg, "sem NTP") == nullptr);
   EXPECT(strstr(msg, "\nHora: 13:30") != nullptr);
   EXPECT(strstr(msg, "\nEnergia: \xF0\x9F\x9F\xA2 \xF0\x9F\x94\xB5 \xE2\x9A\xAA \xE2\x9A\xAA") != nullptr);
   // A listagem "Estado: rede=.. alim=.." saiu (repetia a linha Energia); o que ficou foi a duracao do
   // estado atual. Sem um valor comparavel a linha diz que e' desconhecida - nunca um numero inventado.
   EXPECT(strstr(msg, "\nEstado: rede=") == nullptr);
   EXPECT(strstr(msg, "\nEstado inalterado: duração desconhecida") != nullptr);
   EXPECT(strstr(msg, "Estados atuais") == nullptr); // the textual listing is gone

   // Com a duracao fornecida pelo chamador (event_duration.h), a linha publica o valor.
   info.stateSinceText = "1d 2h 5m 7s";
   buildStatusMessage(s, info, msg, sizeof(msg));
   EXPECT(strstr(msg, "\nEstado inalterado por 1d 2h 5m 7s") != nullptr);
   EXPECT(strstr(msg, "desconhecida") == nullptr);
   info.stateSinceText = "";

   // Without Wi-Fi the network line says so instead of printing "0.0.0.0 (0 dBm)".
   info.wifiUp = false;
   info.ip = "";
   info.rssi = 0;
   buildStatusMessage(s, info, msg, sizeof(msg));
   EXPECT(strstr(msg, "\nRede: sem conexao") != nullptr);
   info.wifiUp = true;
   info.ip = "192.168.68.61";
   info.rssi = -64;

   // A different state flips exactly the matching indicators (the numeric flags no longer travel: the
   // last line is the state duration).
   buildStatusMessage(makeState(false, false, true, true), info, msg, sizeof(msg));
   EXPECT(strstr(msg, "Energia: \xE2\x9A\xAA \xE2\x9A\xAA \xF0\x9F\x9F\xA1 \xF0\x9F\x94\xB4") != nullptr);
   EXPECT(strstr(msg, "\nEstado: rede=") == nullptr);

   // The version is a parameter of the builder (the firmware passes FIRMWARE_VERSION).
   info.version = "9.9.9";
   buildStatusMessage(s, info, msg, sizeof(msg));
   EXPECT(strstr(msg, "Firmware: 9.9.9") != nullptr);
}

// ---------------------------------------------------------------------------------------------
// Uptime do /s em SEGUNDOS (achado F37f): o formato tem de ser IDENTICO ao formatUptime(ms) copiado,
// mas sem o limite de 49,7 dias do uint32 de milissegundos.
// ---------------------------------------------------------------------------------------------
void testStatusUptimeSeconds() {
   char ms[32];
   char sec[32];

   // Mesmo resultado dos dois lados enquanto o valor em ms cabe em uint32 (ate' 49,7 dias).
   const uint32_t samples[] = {0, 25, 42UL * 60UL + 25UL, 60UL * 60UL, 7UL * 3600UL + 42UL * 60UL + 25UL, 24UL * 60UL * 60UL,
                               3UL * 86400UL + 7UL * 3600UL + 42UL * 60UL + 25UL};

   for (size_t i = 0; i < sizeof(samples) / sizeof(samples[0]); ++i) {
      formatUptime(samples[i] * 1000UL, ms, sizeof(ms));
      formatUptimeSeconds(samples[i], sec, sizeof(sec));
      EXPECT(strcmp(ms, sec) == 0);
   }

   // Alem do limite do ms de 32 bits: o valor continua correto (o formatUptime(ms) nao representa isso).
   formatUptimeSeconds(60UL * 86400UL, sec, sizeof(sec));
   EXPECT(strcmp(sec, "60d 0h 0m 0s") == 0);

   formatUptimeSeconds(50UL * 86400UL + 3UL * 3600UL + 4UL * 60UL + 5UL, sec, sizeof(sec));
   EXPECT(strcmp(sec, "50d 3h 4m 5s") == 0);
}

// ---------------------------------------------------------------------------------------------
// 1.7.7: /help | /h. The reply has to list EVERY command the parser accepts (include/tg_commands.h),
// in the MoniRes_ESP32 mould: bold title, underlined group titles and " - " before the description.
// ---------------------------------------------------------------------------------------------
void testHelpMessage() {
   char msg[640];
   buildHelpMessage(msg, sizeof(msg));

   EXPECT(strstr(msg, "<b>Comandos disponíveis</b>") != nullptr);
   EXPECT(strstr(msg, "<u>Operacionais:</u>") != nullptr);
   EXPECT(strstr(msg, "<u>Administrativos:</u>") != nullptr);

   // Every accepted command is documented - the list cannot drift from the parser.
   EXPECT(strstr(msg, "/help | /h - ") != nullptr);
   EXPECT(strstr(msg, "\n/s - ") != nullptr);
   EXPECT(strstr(msg, "\n/reboot - ") != nullptr);
   EXPECT(strstr(msg, "\n/ota - ") != nullptr);
   EXPECT(strstr(msg, "\n/ota force - ") != nullptr);
   EXPECT(strstr(msg, "\n/ota force ok - ") != nullptr);

   // The command written in the list is recognised with EXACTLY that text (no drift either way).
   EXPECT(classifyTgCommand("/help") == TgCommand::Help);
   EXPECT(classifyTgCommand("/s") == TgCommand::Status);
   EXPECT(classifyTgCommand("/reboot") == TgCommand::Reboot);
   EXPECT(classifyTgCommand("/ota") == TgCommand::Ota);
   EXPECT(classifyTgCommand("/ota force") == TgCommand::OtaForce);
   EXPECT(classifyTgCommand("/ota force ok") == TgCommand::OtaForceConfirm);

   // Nothing else is advertised.
   EXPECT(strstr(msg, "/status") == nullptr);
   EXPECT(strstr(msg, "/reset") == nullptr);
}

// ---------------------------------------------------------------------------------------------
// Reboot reason: the persisted OTA marker must WIN over the ESP reset-reason string (an OTA flash
// reboots as a generic "Software/System restart", exactly the /reboot string), and the two reasons
// the task distinguishes must map to their own code and text.
// ---------------------------------------------------------------------------------------------
void testBootReason() {
   // The OTA marker wins regardless of the platform reason, even the very same "/reboot" string.
   EXPECT(classifyBootReason(true, "Software/System restart") == REBOOT_REASON_OTA);
   EXPECT(classifyBootReason(true, "Power On") == REBOOT_REASON_OTA);
   EXPECT(classifyBootReason(true, nullptr) == REBOOT_REASON_OTA);

   // /reboot: a generic software restart WITHOUT the OTA marker.
   EXPECT(classifyBootReason(false, "Software/System restart") == REBOOT_REASON_SOFTWARE_RESTART);

   // Every other platform reason keeps its own code.
   EXPECT(classifyBootReason(false, "Power On") == REBOOT_REASON_POWER_ON);
   EXPECT(classifyBootReason(false, "Hardware Watchdog") == REBOOT_REASON_HARDWARE_WATCHDOG);
   EXPECT(classifyBootReason(false, "Exception") == REBOOT_REASON_EXCEPTION);
   EXPECT(classifyBootReason(false, "Software Watchdog") == REBOOT_REASON_SOFTWARE_WATCHDOG);
   EXPECT(classifyBootReason(false, "Deep-Sleep Wake") == REBOOT_REASON_DEEP_SLEEP);
   EXPECT(classifyBootReason(false, "External System") == REBOOT_REASON_EXTERNAL_SYSTEM);
   EXPECT(classifyBootReason(false, "algum outro texto") == REBOOT_REASON_UNKNOWN);
   EXPECT(classifyBootReason(false, "") == REBOOT_REASON_UNKNOWN);
   EXPECT(classifyBootReason(false, nullptr) == REBOOT_REASON_UNKNOWN);

   // The Telegram/Serial text of the two reasons (ASCII anchors only, so the check is encoding-safe).
   EXPECT(strstr(rebootReasonDescription(REBOOT_REASON_SOFTWARE_RESTART), "/reboot") != nullptr);
   EXPECT(strstr(rebootReasonDescription(REBOOT_REASON_OTA), "OTA") != nullptr);
   EXPECT(strstr(rebootReasonDescription(REBOOT_REASON_OTA), "/ota") != nullptr);
}

// ---------------------------------------------------------------------------------------------
// OTA asset selection: /ota must pick EXCLUSIVELY the asset named Monitora_DG.bin, once only and by
// exact match. Missing, ambiguous, empty-URL or oversized-URL cases are all rejected so the caller
// aborts the update instead of downloading the wrong asset.
// ---------------------------------------------------------------------------------------------
void testAssetSelection() {
   const char *names[] = {"readme.txt", "Monitora_DG.bin", "extra.bin"};
   const char *urls[] = {"https://example/readme", "https://api.github.com/repos/o/r/releases/assets/7", "https://example/extra"};
   char out[OTA_ASSET_URL_MAX];

   // Exactly one match -> its URL is copied verbatim.
   EXPECT(selectAssetUrl(names, urls, 3, "Monitora_DG.bin", out, sizeof(out)));
   EXPECT(strcmp(out, "https://api.github.com/repos/o/r/releases/assets/7") == 0);

   // A different wanted name is absent -> false.
   EXPECT(!selectAssetUrl(names, urls, 3, "other.bin", out, sizeof(out)));

   // Ambiguous: two assets share the wanted name -> false (never pick one arbitrarily).
   const char *dupNames[] = {"Monitora_DG.bin", "Monitora_DG.bin"};
   const char *dupUrls[] = {"https://a", "https://b"};
   EXPECT(!selectAssetUrl(dupNames, dupUrls, 2, "Monitora_DG.bin", out, sizeof(out)));

   // The match carries an empty URL -> treated as absent.
   const char *emptyNames[] = {"Monitora_DG.bin"};
   const char *emptyUrls[] = {""};
   EXPECT(!selectAssetUrl(emptyNames, emptyUrls, 1, "Monitora_DG.bin", out, sizeof(out)));

   // Exact match only: a superstring name is NOT accepted.
   const char *nearNames[] = {"Monitora_DG.bin.gz"};
   const char *nearUrls[] = {"https://example/x"};
   EXPECT(!selectAssetUrl(nearNames, nearUrls, 1, "Monitora_DG.bin", out, sizeof(out)));

   // The URL must fit (outSize includes the terminating NUL).
   char tiny[8];
   EXPECT(!selectAssetUrl(names, urls, 3, "Monitora_DG.bin", tiny, sizeof(tiny)));

   // No assets at all (null arrays) -> false.
   EXPECT(!selectAssetUrl(nullptr, nullptr, 0, "Monitora_DG.bin", out, sizeof(out)));
}

// ---------------------------------------------------------------------------------------------
// Test/production routing: the single TEST_MODE switch must select EXCLUSIVELY one environment,
// and the environment tag must fence cross-environment data (while never discarding a store that
// has no tag yet, so the upgrade is safe).
// ---------------------------------------------------------------------------------------------
void testEnvironmentSelection() {
   // selectCredential(): TEST_MODE=false -> production, true -> test, never both at once.
   EXPECT(strcmp(selectCredential(false, "PROD", "TEST"), "PROD") == 0);
   EXPECT(strcmp(selectCredential(true, "PROD", "TEST"), "TEST") == 0);

   // The environment tag follows the same single switch and the two environments never collide.
   EXPECT(envTagForMode(false) == ENV_TAG_PROD);
   EXPECT(envTagForMode(true) == ENV_TAG_TEST);
   EXPECT(envTagForMode(false) != envTagForMode(true));

   // A store written under the other environment conflicts; the same one does not; an untagged
   // (legacy / fresh) store is adopted without a conflict, so migration never discards data.
   EXPECT(envTagConflicts(ENV_TAG_PROD, ENV_TAG_TEST));
   EXPECT(envTagConflicts(ENV_TAG_TEST, ENV_TAG_PROD));
   EXPECT(!envTagConflicts(ENV_TAG_PROD, ENV_TAG_PROD));
   EXPECT(!envTagConflicts(ENV_TAG_TEST, ENV_TAG_TEST));
   EXPECT(!envTagConflicts(ENV_TAG_NONE, ENV_TAG_PROD));
   EXPECT(!envTagConflicts(ENV_TAG_NONE, ENV_TAG_TEST));
}

// ---------------------------------------------------------------------------------------------
// OTA version read: the effective byte cap and the decision table that turns the raw read/parse
// signals into ONE outcome. This is the logic that replaced the single-block getString().
// ---------------------------------------------------------------------------------------------
void testOtaBodyPolicy() {
   constexpr size_t kLimit = 16384; // OTA_VERSION_BODY_MAX

   // Effective cap: never above the limit, and never above a known Content-Length.
   EXPECT(OtaBody::effectiveCap(kLimit, -1) == kLimit);  // no Content-Length
   EXPECT(OtaBody::effectiveCap(kLimit, 0) == kLimit);   // zero means unknown
   EXPECT(OtaBody::effectiveCap(kLimit, 3296) == 3296);  // the observed reply
   EXPECT(OtaBody::effectiveCap(kLimit, 20000) == kLimit);

   // classify(): every outcome the read site can produce.
   // A) complete, valid, within the limit.
   EXPECT(OtaBody::classify(3296, false, true, false, false, true) == OtaBody::Outcome::Ok);
   // B) zero body bytes (empty reply or an immediate read failure).
   EXPECT(OtaBody::classify(0, false, false, false, false, false) == OtaBody::Outcome::Empty);
   EXPECT(OtaBody::classify(0, false, true, false, false, true) == OtaBody::Outcome::Empty);
   // C) the byte cap was reached while reading.
   EXPECT(OtaBody::classify(kLimit, true, false, false, true, false) == OtaBody::Outcome::TooLarge);
   // D) the parse document could not hold the filtered fields.
   EXPECT(OtaBody::classify(512, false, false, true, false, false) == OtaBody::Outcome::NoMemory);
   // E) malformed JSON.
   EXPECT(OtaBody::classify(100, false, false, false, false, false) == OtaBody::Outcome::InvalidJson);
   // F) the value was cut before it completed (truncation/timeout) -> never a success.
   EXPECT(OtaBody::classify(100, false, false, false, true, false) == OtaBody::Outcome::Incomplete);
   // G) a complete value that did not end where the body should have -> not a success either.
   EXPECT(OtaBody::classify(100, false, true, false, false, false) == OtaBody::Outcome::Incomplete);

   // Every outcome has a distinct name (used verbatim by the diagnostic log).
   EXPECT(strcmp(OtaBody::name(OtaBody::Outcome::Ok), "ok") == 0);
   EXPECT(strcmp(OtaBody::name(OtaBody::Outcome::TooLarge), "too_large") == 0);
   EXPECT(strcmp(OtaBody::name(OtaBody::Outcome::InvalidJson), "invalid_json") == 0);
   EXPECT(strcmp(OtaBody::name(OtaBody::Outcome::Incomplete), "incomplete") == 0);
   EXPECT(strcmp(OtaBody::name(OtaBody::Outcome::NoMemory), "no_memory") == 0);
   EXPECT(strcmp(OtaBody::name(OtaBody::Outcome::StreamError), "stream_error") == 0);
   EXPECT(strcmp(OtaBody::name(OtaBody::Outcome::Empty), "empty") == 0);
}

#ifdef HAVE_TG_UPDATES_TESTS
// ---------------------------------------------------------------------------------------------
// getUpdates() JSON parsing. These tests use the SAME document capacity and the SAME
// DeserializationOption::Filter the firmware uses (tg_updates.h), so a sizing or filter change
// that breaks the real parser also breaks these tests.
// ---------------------------------------------------------------------------------------------
struct UpdView {
   int64_t updateId;
   bool hasMessage;
   long long chatId;
   const char *text;
};

// Mirrors exactly what Telegram::processUpdates() reads from a reply. Returns the number of
// updates, or UINT32_MAX when the JSON could not be parsed.
uint32_t parseUpdates(const char *json, UpdView *out, uint32_t outCap, bool &overflowed) {
   static StaticJsonDocument<TG_UPD_FILTER_CAPACITY> filter;
   filter.clear();
   buildGetUpdatesFilter(filter.to<JsonObject>());

   DynamicJsonDocument doc(TG_UPD_DOC_CAPACITY);
   const DeserializationError err = deserializeJson(doc, json, DeserializationOption::Filter(filter));

   overflowed = doc.overflowed();

   if (err) {
      return 0xFFFFFFFFu;
   }

   uint32_t n = 0;

   for (JsonObject update : doc["result"].as<JsonArray>()) {
      if (n >= outCap) {
         break;
      }

      out[n].updateId = update["update_id"].as<int64_t>();
      out[n].hasMessage = !update["message"].isNull();
      out[n].chatId = update["message"]["chat"]["id"] | 0LL;
      out[n].text = update["message"]["text"] | "";
      ++n;
   }

   return n;
}

void testGetUpdatesParsing() {
   constexpr long long kActiveChat = -1001234567890LL; // supergroup-shaped test chat (not a secret)

   // The document must stay far below the old 8192 that could not be allocated.
   EXPECT(TG_UPD_DOC_CAPACITY < 2048);

   // 1) Valid reply without updates.
   {
      bool ov = true;
      UpdView v[8];
      EXPECT(parseUpdates("{\"ok\":true,\"result\":[]}", v, 8, ov) == 0);
      EXPECT(!ov);
   }

   // 2) One update carrying a text message from the active chat.
   {
      bool ov = true;
      UpdView v[8];
      const char *json =
         "{\"ok\":true,\"result\":[{\"update_id\":101,\"message\":{\"message_id\":9,\"from\":{\"id\":42},\"date\":1700000000,"
         "\"text\":\"/reboot\",\"chat\":{\"id\":-1001234567890,\"type\":\"supergroup\"}}}]}";
      EXPECT(parseUpdates(json, v, 8, ov) == 1);
      EXPECT(!ov);
      EXPECT(v[0].updateId == 101);
      EXPECT(v[0].hasMessage);
      EXPECT(v[0].chatId == kActiveChat);
      EXPECT(strcmp(v[0].text, "/reboot") == 0);
      EXPECT(classifyTgCommand(v[0].text) == TgCommand::Reboot);
   }

   // 3) Several updates in one reply.
   {
      bool ov = true;
      UpdView v[8];
      const char *json =
         "{\"ok\":true,\"result\":[{\"update_id\":201,\"message\":{\"text\":\"/ota\",\"chat\":{\"id\":-1001234567890}}},"
         "{\"update_id\":202,\"message\":{\"text\":\"/s\",\"chat\":{\"id\":-1001234567890}}},"
         "{\"update_id\":203,\"message\":{\"text\":\"ola\",\"chat\":{\"id\":-1001234567890}}}]}";
      EXPECT(parseUpdates(json, v, 8, ov) == 3);
      EXPECT(!ov);
      EXPECT(v[0].updateId == 201 && v[1].updateId == 202 && v[2].updateId == 203);
      EXPECT(classifyTgCommand(v[0].text) == TgCommand::Ota);
      EXPECT(classifyTgCommand(v[1].text) == TgCommand::Status);
      EXPECT(classifyTgCommand(v[2].text) == TgCommand::None);
   }

   // 4) A message from ANOTHER chat keeps its own id (the caller's filter drops it).
   {
      bool ov = true;
      UpdView v[8];
      const char *json = "{\"ok\":true,\"result\":[{\"update_id\":301,\"message\":{\"text\":\"/reboot\",\"chat\":{\"id\":-999}}}]}";
      EXPECT(parseUpdates(json, v, 8, ov) == 1);
      EXPECT(v[0].chatId != kActiveChat); // MISMATCH -> the caller would skip it
   }

   // 5) Invalid JSON is reported as a parse failure (never as "no updates").
   {
      bool ov = false;
      UpdView v[8];
      EXPECT(parseUpdates("{\"ok\":true, \"result\": [ ", v, 8, ov) == 0xFFFFFFFFu);
   }

   // 6) Extra unused fields are dropped without disturbing the kept ones.
   {
      bool ov = true;
      UpdView v[8];
      const char *json =
         "{\"ok\":true,\"result\":[{\"update_id\":401,\"message\":{\"message_id\":1,\"from\":{\"id\":7,\"first_name\":\"X\","
         "\"language_code\":\"pt\"},\"date\":1700000001,\"text\":\"/s\",\"entities\":[{\"type\":\"bot_command\",\"offset\":0,\"length\":2}],"
         "\"reply_to_message\":{\"text\":\"muito\"},\"chat\":{\"id\":-1001234567890,\"type\":\"supergroup\",\"title\":\"G\"}}}]}";
      EXPECT(parseUpdates(json, v, 8, ov) == 1);
      EXPECT(!ov);
      EXPECT(v[0].updateId == 401);
      EXPECT(v[0].chatId == kActiveChat);
      EXPECT(strcmp(v[0].text, "/s") == 0);
   }

   // 7) An update_id above INT32_MAX: desde o achado F38 (2.1.3) a leitura FUNCIONAL tambem e' de
   //    64 bits (antes este valor era ignorado pelo avanco e o lote voltava para sempre).
   {
      bool ov = true;
      UpdView v[8];
      const char *json = "{\"ok\":true,\"result\":[{\"update_id\":3000000000,\"message\":{\"text\":\"/s\",\"chat\":{\"id\":-1001234567890}}}]}";
      EXPECT(parseUpdates(json, v, 8, ov) == 1);
      EXPECT(v[0].updateId == 3000000000LL);
   }
}
// ---------------------------------------------------------------------------------------------
// Achado F26: contingencia do getUpdates() quando o lote NAO cabe no documento de parse. Sem ela o
// offset nao avanca, o mesmo lote volta em todo poll e /s, /reboot, /ota e /help ficam inalcancaveis
// ate' o Telegram expirar o update (~24 h). A contingencia rele o corpo com um filtro minimo (apenas
// result[i].update_id) e devolve o maior id do lote.
// ---------------------------------------------------------------------------------------------
void testOffsetSkipContingency() {
   // Lote de 5 mensagens com texto longo: o documento COMPLETO nao comporta (o "poison pill").
   char longText[220];
   memset(longText, 'x', sizeof(longText) - 1);
   longText[sizeof(longText) - 1] = '\0';

   char json[4096] = "{\"ok\":true,\"result\":[";
   size_t used = strlen(json);

   for (int i = 0; i < 5; ++i) {
      char item[320];
      const int written = snprintf(item, sizeof(item),
                                   "%s{\"update_id\":%d,\"message\":{\"text\":\"%s\",\"chat\":{\"id\":-1001234567890}}}", (i > 0) ? "," : "",
                                   600 + i, longText);

      EXPECT(written > 0 && static_cast<size_t>(written) < sizeof(item));

      if (used + static_cast<size_t>(written) + 3 > sizeof(json)) {
         break;
      }

      memcpy(json + used, item, static_cast<size_t>(written));
      used += static_cast<size_t>(written);
      json[used] = '\0';
   }

   strcat(json, "]}");

   // 1) Documento COMPLETO: ou transborda (textos descartados, comandos perdidos em silencio) ou falha
   //    por memoria - os dois casos deixariam o lote preso se o offset nao avancasse.
   {
      bool ov = false;
      UpdView v[8];
      const uint32_t n = parseUpdates(json, v, 8, ov);
      EXPECT(ov || n == 0xFFFFFFFFu);
   }

   // 2) Contingencia: filtro minimo, avanco alem do lote (maior id + 1).
   {
      StaticJsonDocument<TG_OFFSET_SKIP_FILTER_CAPACITY> filter;
      buildOffsetOnlyFilter(filter.to<JsonObject>());

      DynamicJsonDocument doc(TG_OFFSET_SKIP_DOC_CAPACITY);
      EXPECT(deserializeJson(doc, json, DeserializationOption::Filter(filter)) == DeserializationError::Ok);
      EXPECT(maxUpdateOffset(doc["result"].as<JsonArray>()) == 605);
   }

   // 3) Ids fora de ordem: vale o MAIOR (o offset e' monotonico, nunca volta).
   {
      StaticJsonDocument<TG_OFFSET_SKIP_FILTER_CAPACITY> filter;
      buildOffsetOnlyFilter(filter.to<JsonObject>());

      DynamicJsonDocument doc(TG_OFFSET_SKIP_DOC_CAPACITY);
      const char *unordered = "{\"ok\":true,\"result\":[{\"update_id\":710},{\"update_id\":703},{\"update_id\":709}]}";
      EXPECT(deserializeJson(doc, unordered, DeserializationOption::Filter(filter)) == DeserializationError::Ok);
      EXPECT(maxUpdateOffset(doc["result"].as<JsonArray>()) == 711);
   }

   // 4) Achado F38: id acima de INT32_MAX NAO e' mais inutilizavel - o offset e' int64_t e o lote
   //    avanca para 3000000001. Antes a contingencia devolvia 0 e o lote ficava preso para sempre.
   //    Id zero continua ignorado, e lote vazio devolve 0.
   {
      StaticJsonDocument<TG_OFFSET_SKIP_FILTER_CAPACITY> filter;
      buildOffsetOnlyFilter(filter.to<JsonObject>());

      DynamicJsonDocument doc(TG_OFFSET_SKIP_DOC_CAPACITY);
      const char *big = "{\"ok\":true,\"result\":[{\"update_id\":0},{\"update_id\":3000000000}]}";
      EXPECT(deserializeJson(doc, big, DeserializationOption::Filter(filter)) == DeserializationError::Ok);
      EXPECT(maxUpdateOffset(doc["result"].as<JsonArray>()) == 3000000001LL);

      JsonArray none;
      EXPECT(maxUpdateOffset(none) == 0);
   }
}

// ---------------------------------------------------------------------------------------------
// Achado F38 (22/12/2026): o offset era int32_t e so' era persistido nos caminhos que reiniciam.
// Um update_id acima de INT32_MAX nunca avancava o cursor, e o mesmo lote (/s + /ota) era
// reexecutado a cada poll (~22 s) para sempre. As regras puras abaixo sao a correcao: avanco
// monotono em 64 bits, anti-replay por lote e a ponte de migracao do offset persistido.
// ---------------------------------------------------------------------------------------------
void testUpdateOffsetRules() {
   // updateOffsetAdvance: avanco normal.
   EXPECT(updateOffsetAdvance(0, 41) == 42);
   EXPECT(updateOffsetAdvance(42, 42) == 43);

   // Monotono: lote fora de ordem ou reentrega nao regride o cursor.
   EXPECT(updateOffsetAdvance(100, 50) == 100);
   EXPECT(updateOffsetAdvance(100, 99) == 100);
   EXPECT(updateOffsetAdvance(100, 100) == 101);

   // Ids invalidos nao movem o cursor.
   EXPECT(updateOffsetAdvance(100, 0) == 100);
   EXPECT(updateOffsetAdvance(100, -5) == 100);
   EXPECT(updateOffsetAdvance(0, INT64_MAX) == 0);

   // Acima de INT32_MAX: era exatamente o descarte que travava o lote em 22/12/2026.
   EXPECT(updateOffsetAdvance(0, 2147483647LL) == 2147483648LL);
   EXPECT(updateOffsetAdvance(2147483648LL, 3000000000LL) == 3000000001LL);
   EXPECT(updateOffsetAdvance(3000000001LL, 3000000000LL) == 3000000001LL);

   // updateIsNew: semantica "offset N = proximos updates com id >= N".
   EXPECT(updateIsNew(0, 1));                  // nada confirmado ainda: tudo e' novo
   EXPECT(updateIsNew(100, 100));              // fronteira: ainda nao confirmado
   EXPECT(updateIsNew(100, 101));
   EXPECT(!updateIsNew(100, 99));              // replay: ja' confirmado
   EXPECT(!updateIsNew(100, 1));               // replay antigo
   EXPECT(!updateIsNew(0, 0));                 // id invalido nunca e' novo
   EXPECT(!updateIsNew(100, -1));
   EXPECT(updateIsNew(3000000001LL, 3000000001LL));
   EXPECT(!updateIsNew(3000000001LL, 3000000000LL));

   // Sequencia do episodio real: /s e /ota executam uma vez; o lote reentregue nao executa de novo,
   // e o avanco em 64 bits faz o poll seguinte pedir alem do lote.
   int64_t offset = updateOffsetAdvance(0, 3000000000LL);
   offset = updateOffsetAdvance(offset, 3000000001LL);
   EXPECT(offset == 3000000002LL);
   EXPECT(!updateIsNew(offset, 3000000000LL));
   EXPECT(!updateIsNew(offset, 3000000001LL));
   EXPECT(updateIsNew(offset, 3000000002LL));

   // offsetRealignCandidate (achado F39): offset restaurado a frente do stream (outro bot) realinha.
   EXPECT(offsetRealignCandidate(406423264LL, 254443135LL) == 254443136LL); // caso medido na bancada
   EXPECT(offsetRealignCandidate(1000, 999) == 0);   // replay normal do mesmo bot: max+1 == restaurado
   EXPECT(offsetRealignCandidate(1000, 1000) == 0);
   EXPECT(offsetRealignCandidate(1000, 1500) == 0);
   EXPECT(offsetRealignCandidate(0, 100) == 0);      // nada restaurado: nada a realinhar
   EXPECT(offsetRealignCandidate(1000, 0) == 0);
   EXPECT(offsetRealignCandidate(1000, INT64_MAX) == 0);

   // Sequencia F39 (como o firmware usa): o offsetBefore do lote e' capturado DEPOIS do
   // realinhamento para max+1; o comando do lote entao executa uma vez e o cursor fica em max+1.
   const int64_t realigned = offsetRealignCandidate(406423264LL, 254443135LL);
   EXPECT(realigned == 254443136LL);
   EXPECT(updateIsNew(realigned, 254443136LL));
   EXPECT(updateOffsetAdvance(realigned, 254443135LL) == realigned);
   EXPECT(!updateIsNew(updateOffsetAdvance(realigned, 254443135LL), 254443135LL));
}
#endif

} // namespace

int main() {
   testLayout();
   testDebounceTiming();
   testInputPolarity();
   testLedIndicators();
   testGroupSettled();
   testStaggeredTransferRegression();
   testLongOverlapIsReported();
   testTimestamps();
   testSessionLifecycle();
   testLastFallSentinel();
   testResetCauseMapping();
   testTgRotation();
   testTbCopyBudget();
   testOtaVersion();
   testMqttBackoff();
   testTelegramPollBackoff();
   testTelegramRetryBackoff();
   testTgEventQueue();
   testEventDuration();
   testStickerLongText();
   testContradictions();
   testVisualQueue();
   testVisualSendDecision();
   testTgTransport();
   testVisualBand();
   testStateMigration();
   testStickerPolicy();
   testStickerQueue();
   testStickerFlow();
   testTgCommandParsing();
   testTgAdminRouting();
   testOtaForceConfirmation();
   testStatusMessage();
   testStatusUptimeSeconds();
   testHelpMessage();
   testBootReason();
   testAssetSelection();
   testEnvironmentSelection();
   testOtaBodyPolicy();

#ifdef HAVE_TG_UPDATES_TESTS
   testGetUpdatesParsing();
   testOffsetSkipContingency();
   testUpdateOffsetRules();
#endif

   printf("\n%d verificacoes, %d falha(s)\n", checks, failures);

   if (failures == 0) {
      printf("OK: toda a logica pura passou.\n");
      return 0;
   }

   return (failures > 100) ? 100 : failures;
}
