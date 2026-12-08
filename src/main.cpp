#include <Arduino.h>
#include <LittleFS.h>
#include <esp_arduino_version.h>
#include <esp_ota_ops.h>
#include <esp_system.h>
#include <stdio.h>
#include <sys/time.h>

#include "boot_reason.h"
#include "config.h"
#include "credentials.h"
#include "env_tag.h"
#include "input_monitor.h"
#include "session_lifecycle.h"
#include "state_store.h"
#include "status_msg.h"
#include "tb_queue.h"
#include "telegram.h"
#include "telemetry.h"
#include "time_source.h"
#include "types.h"
#include "wifi_manager.h"

// Etapa 9 still has no Telegram: the ThingsBoard history and the boot snapshot are complete, and the
// Telegram visual/notice parts of the same routines are marked "Etapa 11" where they belong.

// The reset-cause codes replicated in include/boot_reason.h must match the platform, or the published
// reboot_reason would silently change meaning.
static_assert(static_cast<int>(ESP_RST_UNKNOWN) == RESET_CAUSE_UNKNOWN, "esp_reset_reason mudou (UNKNOWN)");
static_assert(static_cast<int>(ESP_RST_POWERON) == RESET_CAUSE_POWERON, "esp_reset_reason mudou (POWERON)");
static_assert(static_cast<int>(ESP_RST_EXT) == RESET_CAUSE_EXT, "esp_reset_reason mudou (EXT)");
static_assert(static_cast<int>(ESP_RST_SW) == RESET_CAUSE_SW, "esp_reset_reason mudou (SW)");
static_assert(static_cast<int>(ESP_RST_PANIC) == RESET_CAUSE_PANIC, "esp_reset_reason mudou (PANIC)");
static_assert(static_cast<int>(ESP_RST_INT_WDT) == RESET_CAUSE_INT_WDT, "esp_reset_reason mudou (INT_WDT)");
static_assert(static_cast<int>(ESP_RST_TASK_WDT) == RESET_CAUSE_TASK_WDT, "esp_reset_reason mudou (TASK_WDT)");
static_assert(static_cast<int>(ESP_RST_WDT) == RESET_CAUSE_WDT, "esp_reset_reason mudou (WDT)");
static_assert(static_cast<int>(ESP_RST_DEEPSLEEP) == RESET_CAUSE_DEEPSLEEP, "esp_reset_reason mudou (DEEPSLEEP)");
static_assert(static_cast<int>(ESP_RST_BROWNOUT) == RESET_CAUSE_BROWNOUT, "esp_reset_reason mudou (BROWNOUT)");
static_assert(static_cast<int>(ESP_RST_SDIO) == RESET_CAUSE_SDIO, "esp_reset_reason mudou (SDIO)");

// Etapa 8: Wi-Fi nao bloqueante sobre o relogio (Etapa 7) e a persistencia (Etapa 6).
//
// This is still a bench target - there is no MQTT or Telegram - but it already honours the rules the
// clock, storage and connectivity layers exist for:
//   1. millis() is NEVER used as a Unix epoch: before a reference clock exists a timestamp is
//      tagged SessionMillis, and a record written by a PREVIOUS session is demoted to LostSession
//      at boot (a reboot restarts millis(), so resolving it against this session's reference would
//      invent an epoch that never existed - see include/session_lifecycle.h);
//   2. the first valid reference clock resolves what can be resolved, exactly once, and never
//      fabricates an absolute time for what cannot (the queue and the persisted stamps);
//   3. a confirmed GPIO change is written to flash BEFORE anything network-related, and a
//      storage/clock/network failure never stops the acquisition: WiFiManager::update() is called
//      every loop and never waits for a connection.
//
// The filesystem is never formatted automatically. On a new board (or after changing the
// partition table) send the filesystem image once: pio run -t uploadfs.

namespace {
InputMonitor inputs;
TimeSource timeSource;
StateStore stateStore;
TbQueue tbQueue;
WiFiManager wifi;
Telemetry telemetry;
Telegram telegram;

PersistedState persisted{};

uint32_t lastSample = 0;
uint32_t lastDiag = 0;
bool fsMounted = false;
// Last observed Wi-Fi state, only to log the connect/disconnect EDGE once (no polling spam).
bool wifiWasConnected = false;

// Etapa 9 - ThingsBoard, motivo do boot e a janela de graca da rede.
uint8_t bootReasonCode = REBOOT_REASON_NONE;
uint32_t lastAlive = 0;
uint32_t lastSavedHead = 0;
uint32_t redeFailGraceMillis = 0;
PowerState redeFailState{};
// Diagnostic evidence for the "network never stops the acquisition" acceptance: the largest interval
// ever observed between two samples of the 100 ms loop.
uint32_t maxSampleGap = 0;

// RAM only: the Telegram phase being watched and the instant it was first seen, used by
// handleTelegramCommands() to keep a wedged phase from blocking getUpdates() forever.
uint8_t tgWatchedPhase = TG_PHASE_NONE;
uint32_t tgWatchedSince = 0;
bool tgStuckReported = false;
bool tgPhaseStuck = false; // diagnostic mirror of the last evaluation

// Diagnostic-only: defined below, used by the command gate.
const char *phaseName(uint8_t phase);

// Telegram retry gate shared by the boot notice and (later, Etapa 11) the visual line. A failed send
// must not be repeated on every loop pass: each attempt is a TLS round-trip and a group chat accepts
// only 20 messages per minute, so a burst only adds 429 (message flood) to the original problem.
// Curve: 3 s doubling up to 60 s, plus Telegram's retry_after.
bool tgRetryPending = false;
uint32_t tgRetryNextMillis = 0;
uint16_t tgRetryAttempts = 0;

// Boot notice state (RAM only): sent once per boot; abandoned when the failure is permanent.
bool bootTextSent = false;
bool bootNoticeAbandoned = false;
// True when state.bin was loaded, i.e. the persisted stamps belong to a PREVIOUS session and must
// be demoted before anything can try to resolve them.
bool haveState = false;

// Bench clock seed bookkeeping (BENCH_EPOCH_SEED_* in config.h).
uint32_t benchClockDeadline = 0;
bool benchClockSeeded = false;

// Bench diagnostic only. The production interval constant arrives with the telemetry stage.
constexpr uint32_t STORAGE_DIAG_MS = 60000UL;

// Cap on the records printed per history dump. The ordering check always covers the WHOLE file;
// only the listing is capped, so a 512 KiB queue cannot flood the serial at boot.
constexpr uint32_t HISTORY_DIAG_MAX = 16;

// -----------------------------------------------------------------------------
// Banner de boot (identificacao da imagem em execucao)
//
// Um log de bancada sem identidade nao diz QUAL binario produziu o comportamento observado. O banner
// responde isso com dados do proprio chip (modelo, revisao, MAC, slot de OTA, MD5 do sketch) e com a
// configuracao que altera o comportamento dos GPIOs. Nada aqui participa da decisao de estado: e
// diagnostico puro, sem rede e sem escrita em flash.
// -----------------------------------------------------------------------------

const char *resetReasonText(esp_reset_reason_t reason) {
   switch (reason) {
   case ESP_RST_POWERON:
      return "POWERON";
   case ESP_RST_EXT:
      return "EXTERNAL_PIN";
   case ESP_RST_SW:
      return "SOFTWARE";
   case ESP_RST_PANIC:
      return "PANIC";
   case ESP_RST_INT_WDT:
      return "INT_WATCHDOG";
   case ESP_RST_TASK_WDT:
      return "TASK_WATCHDOG";
   case ESP_RST_WDT:
      return "WATCHDOG";
   case ESP_RST_DEEPSLEEP:
      return "DEEPSLEEP";
   case ESP_RST_BROWNOUT:
      return "BROWNOUT";
   case ESP_RST_SDIO:
      return "SDIO";
   default:
      return "UNKNOWN";
   }
}

// Efuse MAC. The ESP32 stores the 48-bit MAC little-endian in the efuse, so the bytes must be
// emitted from the least significant one; this is the order esptool and WiFi.macAddress() report
// (24:62:AB:F0:71:B4), the opposite of reading the 64-bit value from the top.
void formatMac(char *buffer, size_t length) {
   const uint64_t mac = ESP.getEfuseMac();

   snprintf(buffer, length, "%02X:%02X:%02X:%02X:%02X:%02X", static_cast<unsigned>(mac & 0xFFU),
            static_cast<unsigned>((mac >> 8) & 0xFFU), static_cast<unsigned>((mac >> 16) & 0xFFU),
            static_cast<unsigned>((mac >> 24) & 0xFFU), static_cast<unsigned>((mac >> 32) & 0xFFU),
            static_cast<unsigned>((mac >> 40) & 0xFFU));
}

void printBootBanner() {
   char mac[18];
   formatMac(mac, sizeof(mac));

   const esp_reset_reason_t reason = esp_reset_reason();
   const esp_partition_t *slot = esp_ota_get_running_partition();

   Serial.println();
   Serial.println("==================================================================");
   Serial.printf(" MoniDG_ESP32 - %s\n", FIRMWARE_STAGE);
   Serial.printf(" fw=%s dev=%s plataforma=ESP32 build=%s %s\n", FIRMWARE_VERSION, DEVICE_ID, __DATE__, __TIME__);
   Serial.println("==================================================================");
   Serial.printf("CHIP  : %s rev %u | %u nucleos @ %u MHz\n", ESP.getChipModel(), static_cast<unsigned>(ESP.getChipRevision()),
                 static_cast<unsigned>(ESP.getChipCores()), static_cast<unsigned>(ESP.getCpuFreqMHz()));
   Serial.printf("FLASH : %u KiB | sketch %u B\n", static_cast<unsigned>(ESP.getFlashChipSize() / 1024U),
                 static_cast<unsigned>(ESP.getSketchSize()));

   if (slot != nullptr) {
      const uint32_t slotFree = (slot->size > ESP.getSketchSize()) ? slot->size - ESP.getSketchSize() : 0;

      Serial.printf("SLOT  : %s @0x%06X (%u KiB, subtipo 0x%02X) | livre no slot %u B\n", slot->label,
                    static_cast<unsigned>(slot->address), static_cast<unsigned>(slot->size / 1024U),
                    static_cast<unsigned>(slot->subtype), static_cast<unsigned>(slotFree));
   } else {
      Serial.println("SLOT  : desconhecido (esp_ota_get_running_partition falhou)");
   }

   Serial.printf("MD5   : %s\n", ESP.getSketchMD5().c_str());
   Serial.printf("CORE  : Arduino %u.%u.%u | ESP-IDF %s\n", static_cast<unsigned>(ESP_ARDUINO_VERSION_MAJOR),
                 static_cast<unsigned>(ESP_ARDUINO_VERSION_MINOR), static_cast<unsigned>(ESP_ARDUINO_VERSION_PATCH), ESP.getSdkVersion());
   Serial.printf("MAC   : %s\n", mac);
   Serial.printf("BOOT  : %s (%d)\n", resetReasonText(reason), static_cast<int>(reason));
   Serial.printf("HEAP  : livre %u B | min %u B | total %u B\n", static_cast<unsigned>(ESP.getFreeHeap()),
                 static_cast<unsigned>(ESP.getMinFreeHeap()), static_cast<unsigned>(ESP.getHeapSize()));
   Serial.printf("GPIO  : redeDisp=%u alimRede=%u offgrid=%u gerador=%u | active-high | inv=%u%u%u%u\n", static_cast<unsigned>(PIN_REDE_DISP),
                 static_cast<unsigned>(PIN_ALIM_REDE), static_cast<unsigned>(PIN_ALIM_OFFGRID), static_cast<unsigned>(PIN_ALIM_GERADOR),
                 INPUT_REDE_DISPONIVEL_INVERTED ? 1U : 0U, INPUT_ALIMENTACAO_REDE_INVERTED ? 1U : 0U,
                 INPUT_ALIMENTACAO_OFFGRID_INVERTED ? 1U : 0U, INPUT_ALIMENTACAO_GERADOR_INVERTED ? 1U : 0U);
   Serial.printf("TEMPO : amostra %u ms | debounce %u ms | estabilizacao %u..%u ms\n", static_cast<unsigned>(INPUT_SAMPLE_MS),
                 static_cast<unsigned>(INPUT_DEBOUNCE_MS), static_cast<unsigned>(INPUT_STABILIZE_MS),
                 static_cast<unsigned>(INPUT_STABILIZE_MAX_MS));
   // Which network the single TEST_MODE switch selected, and whether secrets.h is still a template.
   // The password is NEVER printed.
   Serial.printf("REDE  : STA | ambiente=%s | ssid=\"%s\" | credencial=%s\n", TEST_MODE ? "TESTE" : "PRODUCAO", ACTIVE_WIFI_SSID,
                 wifiCredentialsPending() ? "PENDENTE" : "ok");

   if (BENCH_EPOCH_SEED_S > 0) {
      // Loud on purpose: a seeded clock is bench evidence and must never be read as a real NTP sync.
      Serial.printf("BENCH : relogio semeado em epoch=%u (BENCH_EPOCH_SEED_S) - NAO e sincronizacao NTP\n",
                    static_cast<unsigned>(BENCH_EPOCH_SEED_S));
   }

   Serial.println("==================================================================");
}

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

// Bytes actually stored in pending.bin (4 B header + 16 B per record).
//
// Why this line exists: usedBytes() alone cannot answer "did the append reach flash?", because
// LittleFS allocates storage in 4 KiB blocks and appending a 16-byte record usually leaves used()
// unchanged. The real file size does change, and it is what a bench log must show. After
// TbQueue::begin() the file always exists (it is created with its header), so this probe does not
// produce the ESP32 VFS "does not exist" log line on a normal boot.
uint32_t pendingFileBytes() {
   if (!fsMounted) {
      return 0;
   }

   File file = LittleFS.open(PENDING_FILE, "r");

   if (!file) {
      return 0;
   }

   const uint32_t bytes = static_cast<uint32_t>(file.size());
   file.close();
   return bytes;
}

void printStorage(const char *tag) {
   if (!fsMounted) {
      Serial.printf("[%lu] %s: LittleFS indisponivel (sem persistencia)\n", static_cast<unsigned long>(millis()), tag);
      return;
   }

   const size_t total = LittleFS.totalBytes();
   const size_t used = LittleFS.usedBytes();

   Serial.printf("[%lu] %s: FS total=%u used=%u livre=%u | pending.bin=%u B (%u reg) | head=%u | gaps=%u\n",
                 static_cast<unsigned long>(millis()), tag, static_cast<unsigned>(total), static_cast<unsigned>(used),
                 static_cast<unsigned>(total > used ? total - used : 0), static_cast<unsigned>(pendingFileBytes()),
                 static_cast<unsigned>(tbQueue.count()), static_cast<unsigned>(persisted.tbLogHead),
                 static_cast<unsigned>(persisted.tbGapCount));
}

// Wi-Fi diagnostic: status, IP and RSSI. Never prints the password.
void printWifi(const char *tag) {
   Serial.printf("[%lu] %s: wifi=%s ip=%s rssi=%d dBm | ntp=%d | credencial=%s\n", static_cast<unsigned long>(millis()), tag, wifi.statusText(),
                 wifi.localIp().c_str(), static_cast<int>(wifi.rssi()), timeSource.synced() ? 1 : 0,
                 wifi.credentialsPending() ? "PENDENTE" : "ok");
}

void printPower(const char *tag, const PowerState &state) {
   Serial.printf("[%lu] %s: rede=%d alim_rede=%d offgrid=%d gerador=%d\n", static_cast<unsigned long>(millis()), tag, state.redeDisponivel ? 1 : 0,
                 state.alimentacaoRede ? 1 : 0, state.alimentacaoOffgrid ? 1 : 0, state.alimentacaoGerador ? 1 : 0);
}

// -----------------------------------------------------------------------------
// Relogio e timestamps (Etapa 7)
//
// The whole point of this block is to keep the three TsKind states honest:
//   SessionMillis -> resolvable inside THIS session only;
//   LostSession   -> a previous session's millis(), never resolvable, never an epoch;
//   Epoch         -> an absolute instant, never shifted again.
// Diagnostics mirror the payload decision of the origin's telemetry.cpp (Epoch publishes
// ts = value * 1000 + subsecond; anything else publishes ts_unknown), so the Etapa 7 acceptance -
// timestamp and ORDERING - can be checked from a bench log without any network.
// -----------------------------------------------------------------------------

const char *tsKindText(TsKind kind) {
   switch (kind) {
   case TsKind::Epoch:
      return "Epoch";
   case TsKind::SessionMillis:
      return "SessionMillis";
   case TsKind::LostSession:
   default:
      return "LostSession";
   }
}

// One line describing the reference clock, in the same words the acceptance criterion uses.
void printClock(const char *tag) {
   if (!timeSource.synced()) {
      Serial.printf("[%lu] %s: RELOGIO sem referencia - timestamps em millis desta sessao (TsKind=SessionMillis)\n",
                    static_cast<unsigned long>(millis()), tag);
      return;
   }

   const Timestamp ts = timeSource.now();
   char when[24];
   TimeSource::formatBrasilia(ts.value, when, sizeof(when));

   Serial.printf("[%lu] %s: RELOGIO sincronizado - %s (epoch=%u.%03u, TsKind=%s)\n", static_cast<unsigned long>(millis()), tag, when,
                 static_cast<unsigned>(ts.value), static_cast<unsigned>(ts.subsecond), tsKindText(ts.kind));
}


// Dumps the history with the instant that will be published for each record and verifies that the
// absolute instants never go backwards. A LostSession/SessionMillis record cannot be ordered
// against an epoch, so it is reported as such instead of being forced into an epoch.
void printHistory(const char *tag) {
   if (!fsMounted) {
      Serial.printf("[%lu] %s: historico indisponivel (LittleFS nao montado)\n", static_cast<unsigned long>(millis()), tag);
      return;
   }

   const uint32_t total = tbQueue.count();
   uint32_t printed = 0;
   uint32_t outOfOrder = 0;
   unsigned long long lastMs = 0;
   bool haveLast = false;

   for (uint32_t index = 0; index < total; ++index) {
      PendingRecord record;

      if (!tbQueue.readAt(index, record)) {
         Serial.printf("[%lu] %s: hist[%u] leitura falhou\n", static_cast<unsigned long>(millis()), tag, static_cast<unsigned>(index));
         break;
      }

      const bool isEpoch = record.timestamp.kind == TsKind::Epoch;
      const unsigned long long epochMs = timestampEpochMilliseconds(record.timestamp);
      bool ordered = true;

      if (isEpoch) {
         ordered = !haveLast || epochMs >= lastMs;
         lastMs = epochMs;
         haveLast = true;

         if (!ordered) {
            ++outOfOrder;
         }
      }

      if (printed >= HISTORY_DIAG_MAX) {
         continue;
      }

      char instant[40];

      if (isEpoch) {
         snprintf(instant, sizeof(instant), "%llu", epochMs);
      } else {
         snprintf(instant, sizeof(instant), "sem-epoch(millis=%u)", static_cast<unsigned>(record.timestamp.value));
      }

      Serial.printf("[%lu] %s: hist[%u]%s kind=%s ts=%s rede=%d alimRede=%d offgrid=%d gerador=%d reboot=%u ordem=%s\n",
                    static_cast<unsigned long>(millis()), tag, static_cast<unsigned>(index), (index < persisted.tbLogHead) ? "(publicado)" : "",
                    tsKindText(record.timestamp.kind), instant, record.power.redeDisponivel ? 1 : 0, record.power.alimentacaoRede ? 1 : 0,
                    record.power.alimentacaoOffgrid ? 1 : 0, record.power.alimentacaoGerador ? 1 : 0, static_cast<unsigned>(record.rebootReason),
                    isEpoch ? (ordered ? "ok" : "FORA-DE-ORDEM") : "n/a");
      ++printed;
   }

   Serial.printf("[%lu] %s: hist total=%u | head=%u | impressos=%u | fora-de-ordem=%u\n", static_cast<unsigned long>(millis()), tag,
                 static_cast<unsigned>(total), static_cast<unsigned>(persisted.tbLogHead), static_cast<unsigned>(printed),
                 static_cast<unsigned>(outOfOrder));
}


// Bench-only clock seed (see BENCH_EPOCH_SEED_S in config.h). It does NOT touch TimeSource: it only
// makes time() valid, so update() takes the very same path a real SNTP sync takes.
void seedBenchClock() {
   timeval seeded{};
   seeded.tv_sec = static_cast<time_t>(BENCH_EPOCH_SEED_S);
   seeded.tv_usec = 0;

   const bool ok = settimeofday(&seeded, nullptr) == 0;

   char when[24];
   TimeSource::formatBrasilia(BENCH_EPOCH_SEED_S, when, sizeof(when));

   Serial.printf("[%lu] BENCH: relogio semeado em %s (epoch=%u) ok=%d - NAO e sincronizacao NTP\n", static_cast<unsigned long>(millis()), when,
                 static_cast<unsigned>(BENCH_EPOCH_SEED_S), ok ? 1 : 0);
}

// Runs exactly once per session, on the first instant a reference clock exists (NTP, or the bench
// seed). Everything that can be resolved is resolved here, in this order:
//   1. the history from head onwards (records already published are left alone);
//   2. the persisted stamps that belong to this session.
// Records from a previous session were already demoted to LostSession at boot, so they are not
// touched - which is exactly what prevents an invented epoch.
void onTimeSynced(const char *source) {
   const Timestamp at = timeSource.now();
   char when[24];
   TimeSource::formatBrasilia(at.value, when, sizeof(when));

   Serial.printf("[%lu] RELOGIO: sincronizado via %s - %s (epoch=%u.%03u)\n", static_cast<unsigned long>(millis()), source, when,
                 static_cast<unsigned>(at.value), static_cast<unsigned>(at.subsecond));

   if (fsMounted && tbQueue.resolveSessionTimestamps(timeSource, persisted.tbLogHead)) {
      Serial.printf("[%lu] HISTORICO: timestamps de sessao convertidos para Epoch (head=%u)\n", static_cast<unsigned long>(millis()),
                    static_cast<unsigned>(persisted.tbLogHead));
   }

   bool changed = false;

   if (timeSource.resolve(persisted.alive.timestamp)) {
      changed = true;
   }

   if (timeSource.resolve(persisted.tgTimestamp)) {
      changed = true;
   }

   if (changed) {
      saveState();
   }

   // Evidence that the SAME-session stamp was resolved (and that a previous session's one was not).
   Serial.printf("[%lu] ESTADO: alive.timestamp kind=%s value=%u.%03u | tg.timestamp kind=%s value=%u.%03u\n",
                 static_cast<unsigned long>(millis()), tsKindText(persisted.alive.timestamp.kind), static_cast<unsigned>(persisted.alive.timestamp.value),
                 static_cast<unsigned>(persisted.alive.timestamp.subsecond), tsKindText(persisted.tgTimestamp.kind),
                 static_cast<unsigned>(persisted.tgTimestamp.value), static_cast<unsigned>(persisted.tgTimestamp.subsecond));

   printHistory("pos-sincronizacao");
}

// Appends one record to the ThingsBoard history (pending.bin). The record is always written BEFORE
// any network use, so a reboot in between still replays it.
void enqueue(const PowerState &power, const Timestamp &ts, uint8_t rebootReason = REBOOT_REASON_NONE) {
   PendingRecord record;
   record.timestamp = ts;
   record.power = power;
   record.rebootReason = rebootReason;

   if (record.timestamp.kind == TsKind::Epoch) {
      Serial.printf("[%lu] evento ts=epoch %u.%03u reboot=%u\n", static_cast<unsigned long>(millis()), static_cast<unsigned>(record.timestamp.value),
                    static_cast<unsigned>(record.timestamp.subsecond), static_cast<unsigned>(rebootReason));
   } else {
      Serial.printf("[%lu] evento ts=%s value=%u reboot=%u\n", static_cast<unsigned long>(millis()), tsKindText(record.timestamp.kind),
                    static_cast<unsigned>(record.timestamp.value), static_cast<unsigned>(rebootReason));
   }

   if (!tbQueue.append(record)) {
      persisted.tbGapCount++;
      Serial.println("AVISO: pending.bin sem espaco; evento nao registrado (diagnostico).");
   }
}

// Has the redeDisponivel failure grace window elapsed?
//
// Preferred reference: the wall clock. When the fall instant was captured as a real Epoch (NTP was
// available) and NTP is back, the elapsed time is measured from the ORIGINAL fall, so a reboot does
// not restart the window: a 15 s grace with the fall at 14:00:00 and a reboot at 14:00:05 still
// confirms at ~14:00:15.
//
// Conservative fallback: when there is no usable wall clock (never synced, a lost session, or a
// clock behind the fall) the elapsed time is measured from this session's re-armed monotonic timer.
// That can only confirm LATER than the true deadline, never earlier.
bool redeFailGraceElapsed() {
   if (persisted.redeFailStarted.kind == TsKind::Epoch && timeSource.synced()) {
      // Millisecond comparison: the fall instant carries a fraction now, and using whole seconds
      // could confirm the FALTA up to ~1 s before the window really elapsed.
      const unsigned long long startMs = timestampEpochMilliseconds(persisted.redeFailStarted);
      const unsigned long long nowMs = timestampEpochMilliseconds(timeSource.now());

      if (nowMs >= startMs) {
         return (nowMs - startMs) >= static_cast<unsigned long long>(REDE_FAIL_GRACE_MS);
      }
   }

   return static_cast<uint32_t>(millis() - redeFailGraceMillis) >= REDE_FAIL_GRACE_MS;
}

// Confirms a pending FALTA once the grace window has elapsed. The history event keeps the ORIGINAL
// fall instant. The Telegram notification of the same event arrives with Etapa 11.
void serviceRedeFailGrace() {
   if (!persisted.redeFailGraceActive || persisted.power.redeDisponivel) {
      return;
   }

   if (!redeFailGraceElapsed()) {
      return;
   }

   persisted.redeFailGraceActive = false;

   Serial.printf("[%lu] REDE: FALTA confirmada (graca vencida) ts kind=%s value=%u\n", static_cast<unsigned long>(millis()),
                 tsKindText(persisted.redeFailStarted.kind), static_cast<unsigned>(persisted.redeFailStarted.value));

   // redeFailState is the snapshot of the fall instant, taken before the ATS transferred the load;
   // redeFailStarted is that same instant. The two always describe the same moment.
   enqueue(redeFailState, persisted.redeFailStarted);
   saveState();
}

// Handles one CONFIRMED composite change (all four channels settled). The ThingsBoard history record
// is written here; the Telegram visual line/notification of the same instant arrives with Etapa 11.
void handleTransition(const PowerState &current, const Timestamp &ts) {
   const bool redeChanged = current.redeDisponivel != persisted.power.redeDisponivel;

   // Diagnostic only: the firmware never rewrites, drops or postpones a contradictory state. A
   // combination that survived the debounce of all four channels is a real measurement (auxiliary
   // contact skew, contactor or wiring fault); the Serial line is what tells it apart from history.
   if (powerStateContradictory(current)) {
      Serial.printf("[%lu] AVISO: estado eletrico contraditorio rede=%d alim_rede=%d offgrid=%d gerador=%d\n", static_cast<unsigned long>(millis()),
                    current.redeDisponivel ? 1 : 0, current.alimentacaoRede ? 1 : 0, current.alimentacaoOffgrid ? 1 : 0,
                    current.alimentacaoGerador ? 1 : 0);
   }

   // A redeDisponivel 1 -> 0 is not a FALTA yet: it opens a grace window. Until it elapses there is no
   // ThingsBoard event and no Telegram notification.
   if (redeChanged && !current.redeDisponivel) {
      if (!persisted.redeFailGraceActive) {
         persisted.redeFailGraceActive = true;
         persisted.redeFailStarted = ts;
         redeFailGraceMillis = millis();
         redeFailState = current; // state of the fall instant (the FALTA is back-dated to it)

         Serial.printf("[%lu] REDE: queda detectada (graca %lums) ts kind=%s value=%u\n", static_cast<unsigned long>(millis()),
                       static_cast<unsigned long>(REDE_FAIL_GRACE_MS), tsKindText(ts.kind), static_cast<unsigned>(ts.value));
      }

      persisted.power = current;
      saveState();
      return;
   }

   // The mains came back inside the grace window: the fall was transient.
   if (redeChanged && current.redeDisponivel && persisted.redeFailGraceActive) {
      persisted.redeFailGraceActive = false;
      redeFailState = {};

      Serial.printf("[%lu] REDE: queda transitoria descartada (graca cancelada)\n", static_cast<unsigned long>(millis()));

      persisted.power = current;
      saveState();
      return;
   }

   enqueue(current, ts);
   persisted.power = current;
   saveState();
   printStorage("pos-transicao");
}

// Local "alive" marker: while the mains is present, refresh the instant of the last confirmed live
// reading every ALIVE_INTERVAL_MS. Persisted so the heartbeat/notice can report it after a reboot.
void updateAlive(uint32_t now) {
   if (!persisted.power.redeDisponivel) {
      return;
   }

   if ((now - lastAlive) < ALIVE_INTERVAL_MS) {
      return;
   }

   lastAlive = now;
   persisted.alive.timestamp = timeSource.now();
   persisted.alive.redeDisponivel = true;
   saveState();
}
// Empties the history and immediately recreates the queue WITH its header.
//
// Why this is not a bare tbQueue.reset(): leaving pending.bin absent makes every later count()/
// readAt() probe fail the open and the ESP32 VFS prints "[E][vfs_api.cpp] open(): ... does not exist,
// no permits for creation" for EACH probe (that log line cannot be muted). With the file recreated
// empty-with-header, count() is 0 and no probe ever misses (same decision as the boot path).
void resetQueueKeepingHeader() {
   tbQueue.reset();

   if (!tbQueue.begin()) {
      Serial.println("AVISO: pending.bin nao pode ser recriado; historico indisponivel.");
   }

   persisted.tbLogHead = 0;
   lastSavedHead = 0;
}

// Publishes ONE history record per call, strictly in order, from tbLogHead. Returns after a single
// attempt so the GPIO acquisition is never held: the caller runs this every loop and the queue drains
// across iterations. A record whose absolute time is unknown (SessionMillis) is NOT published yet -
// it waits for the NTP conversion (onTimeSynced) instead of being sent with a fabricated epoch.
void publishPendingTb() {
   if (!telemetry.connected()) {
      return;
   }

   const uint32_t count = tbQueue.count();

   if (persisted.tbLogHead >= count) {
      if (count > 0) {
         // Fully drained: the file is only truncated here, never while records are pending, and it is
         // recreated empty-with-header so the probes never miss.
         resetQueueKeepingHeader();
         saveState();
      }
      return;
   }

   PendingRecord record;

   if (!tbQueue.readAt(persisted.tbLogHead, record)) {
      return;
   }

   if (record.timestamp.kind == TsKind::SessionMillis) {
      return;
   }

   const uint32_t tbStart = millis();

   const bool published = telemetry.publishEvent(record);

   // Network call duration is an explicit acceptance item: a publication that blocks would endanger
   // the 100 ms acquisition, so it is always measured and printed.
   Serial.printf("[%lu] TB: publishPending fim head=%u ok=%d duracao=%lums\n", static_cast<unsigned long>(millis()),
                 static_cast<unsigned>(persisted.tbLogHead), published ? 1 : 0, static_cast<unsigned long>(millis() - tbStart));

   if (!published) {
      Serial.printf("[%lu] TB: falha de publicacao\n", static_cast<unsigned long>(millis()));
      return;
   }

   persisted.tbLogHead++;

   // At-least-once: the head is persisted when the queue drains or every TB_HEAD_SAVE_EVERY events.
   if (persisted.tbLogHead >= tbQueue.count() || (persisted.tbLogHead - lastSavedHead) >= TB_HEAD_SAVE_EVERY) {
      lastSavedHead = persisted.tbLogHead;
      saveState();
   }
}

// Compact code of THIS boot's reason, stored in the mandatory boot snapshot. The persisted OTA marker
// wins (an update reboots like a /reboot); everything else comes from esp_reset_reason() through the
// pure classifier in include/boot_reason.h.
uint8_t currentBootReasonCode() {
   return classifyResetCause(static_cast<uint8_t>(esp_reset_reason()), persisted.pendingBootReason == BOOT_REASON_OTA);
}


// Boot rule of the original, reduced to what Etapa 9 owns (ThingsBoard history). The Telegram parts of
// the same routine - boot notice, return reconstruction, visual line - arrive with Etapa 11 and are
// marked below.
void reconcileBoot() {
   const PowerState actual = inputs.state();

   if (!persisted.validReliable) {
      // Image absent/unreadable or not yet reliable: the measured baseline becomes the state and the
      // mandatory boot snapshot is recorded with this boot's reason.
      persisted.power = actual;
      persisted.alive.timestamp = timeSource.now();
      persisted.alive.redeDisponivel = actual.redeDisponivel;
      persisted.tgNotifiedRede = actual.redeDisponivel;
      persisted.tgPending = false;
      persisted.tgForceNotify = false;
      persisted.tgPhase = TG_PHASE_NONE;
      persisted.redeFailGraceActive = false;
      persisted.validReliable = true;

      enqueue(actual, timeSource.now(), bootReasonCode);
      saveState();
      return;
   }

   const bool before = persisted.power.redeDisponivel;
   const bool after = actual.redeDisponivel;

   // A grace window still pending at reboot survives: it is never turned into a FALTA by the reboot.
   if (persisted.redeFailGraceActive) {
      persisted.power = actual;

      if (after) {
         persisted.redeFailGraceActive = false;
         redeFailState = {};
         persisted.alive.timestamp = timeSource.now();
         persisted.alive.redeDisponivel = true;

         Serial.printf("[%lu] REDE: graca descartada apos reboot (rede voltou)\n", static_cast<unsigned long>(millis()));
      } else {
         redeFailState = actual;
         redeFailGraceMillis = millis();

         Serial.printf("[%lu] REDE: graca retomada apos reboot\n", static_cast<unsigned long>(millis()));
      }

      enqueue(actual, timeSource.now(), bootReasonCode);
      saveState();
      return;
   }

   // A fall observed only after the reboot must pass the grace window too.
   if (before && !after) {
      persisted.redeFailGraceActive = true;
      persisted.redeFailStarted = persisted.alive.timestamp; // best estimate of the fall instant
      redeFailGraceMillis = millis();
      redeFailState = actual;
      persisted.power = actual;

      Serial.printf("[%lu] REDE: queda detectada no boot (graca %lums)\n", static_cast<unsigned long>(millis()),
                    static_cast<unsigned long>(REDE_FAIL_GRACE_MS));

      enqueue(actual, timeSource.now(), bootReasonCode);
      saveState();
      return;
   }

   Timestamp reconstructed{};
   bool hasReconstruction = false;

   if (!before && after) {
      // CASE C: the mains came back while the device was off. The return instant is unknown, so it is
      // reconciled at THIS boot's instant (never back-dated into a fabricated past).
      reconstructed = timeSource.now();
      hasReconstruction = true;
   }

   persisted.power = actual;

   if (hasReconstruction) {
      enqueue(actual, reconstructed);
      // Etapa 11: notifier.onBootReturnReconstruction(reconstructed).
   }

   if (actual.redeDisponivel) {
      persisted.alive.timestamp = timeSource.now();
      persisted.alive.redeDisponivel = true;
   }

   enqueue(actual, timeSource.now(), bootReasonCode); // mandatory boot snapshot
   saveState();
}

uint8_t readEnvTag() {
   File file = LittleFS.open(ENV_TAG_FILE, "r");

   if (!file) {
      return ENV_TAG_NONE;
   }

   uint8_t tag = ENV_TAG_NONE;
   const size_t readBytes = file.read(&tag, 1);
   file.close();

   return (readBytes == 1) ? tag : ENV_TAG_NONE;
}

void writeEnvTag(uint8_t tag) {
   File file = LittleFS.open(ENV_TAG_FILE, "w");

   if (!file) {
      return;
   }

   file.write(&tag, 1);
   file.flush();
   file.close();
}

// Clears everything that belongs to the OTHER environment: the ThingsBoard history and every persisted
// Telegram id/offset/queue. Called only when the environment tag changes.
void resetCrossEnvironmentStore() {
   const uint32_t pending = tbQueue.count() - persisted.tbLogHead;

   resetQueueKeepingHeader();
   persisted.tbGapCount = 0;

   persisted.tgUpdateOffset = 0;
   persisted.tgPending = false;
   persisted.tgNotifiedRede = false;
   persisted.tgForceNotify = false;
   persisted.tgPhase = TG_PHASE_NONE;
   persisted.lastVisualMessageId = 0;
   persisted.visualDeletePendingId = 0;
   persisted.lastBootMessageId = 0;
   persisted.bootDeletePendingId = 0;
   persisted.lastFallStickerId = 0;
   persisted.lastReturnStickerId = 0;
   persisted.visualQueue = VisualQueue{};
   persisted.fallMaint = StickerEvent{};
   persisted.returnMaint = StickerEvent{};
   persisted.editQueue = StickerEditQueue{};

   saveState();

   Serial.printf("[%lu] ENV: ambiente mudou; %lu registro(s) TB pendentes e os ids Telegram do ambiente anterior foram "
                 "descartados (log explicito, nao silencioso).\n",
                 static_cast<unsigned long>(millis()), static_cast<unsigned long>(pending));
}

// Fences the stores against the active environment. A store with no tag yet (first boot after this
// feature, or a fresh device) is adopted WITHOUT a reset, so the upgrade never discards existing data;
// the tag is then written for the next boot.
void applyEnvironmentTag() {
   const uint8_t stored = readEnvTag();

   if (envTagConflicts(stored, ACTIVE_ENV_TAG)) {
      resetCrossEnvironmentStore();
   } else if (stored == ENV_TAG_NONE) {
      Serial.printf("[%lu] ENV: tag de ambiente ausente (migracao); adotando tag=%u sem descartar dados.\n",
                    static_cast<unsigned long>(millis()), static_cast<unsigned>(ACTIVE_ENV_TAG));
   }

   writeEnvTag(ACTIVE_ENV_TAG);
}

const char *phaseName(uint8_t phase) {
   switch (phase) {
   case TG_PHASE_NONE:
      return "none";
   case TG_PHASE_DEL_OLD:
      return "del_old";
   case TG_PHASE_SEND_FALL:
      return "send_fall";
   case TG_PHASE_TEXT_FALL:
      return "text_fall";
   case TG_PHASE_SEND_RET:
      return "send_ret";
   case TG_PHASE_TEXT_RET:
      return "text_ret";
   default:
      return "?";
   }
}

// Polls getUpdates() and serves the authorised commands (/reboot, /ota, /s).
//
// The Telegram username/chat authorisation itself lives in Telegram::processUpdates(): any chat that
// is not the configured one is ignored. Nothing here decides authorisation.
void handleTelegramCommands(uint32_t now) {
   // Without a real (non-placeholder) bot token/chat the module never opens a session: refusing
   // explicitly keeps the failure obvious instead of looking like a network problem.
   if (telegramCredentialsPending()) {
      return;
   }

   // While a notification sequence is in flight (tgPending with an active phase), its phases must run
   // back to back: polling getUpdates() here would insert a full HTTPS round-trip between every step.
   // A phase that does not move for TELEGRAM_PHASE_STUCK_MS stops blocking the poll, because a wedged
   // phase used to make /reboot and /ota unreachable while ThingsBoard kept working.
   if (persisted.tgPhase != tgWatchedPhase) {
      tgWatchedPhase = persisted.tgPhase;
      tgWatchedSince = now;
      tgStuckReported = false;
   }

   const bool activePhase = (persisted.tgPhase != TG_PHASE_NONE);
   const uint32_t phaseAge = static_cast<uint32_t>(now - tgWatchedSince);
   const bool stuck = activePhase && phaseAge >= TELEGRAM_PHASE_STUCK_MS;

   tgPhaseStuck = stuck;

   if (stuck && !tgStuckReported) {
      tgStuckReported = true;
      Serial.printf("[%lu] TG: fase %s sem progresso ha %lums; comandos liberados\n", static_cast<unsigned long>(now),
                    phaseName(persisted.tgPhase), static_cast<unsigned long>(phaseAge));
   }

   const bool notifying = persisted.tgPending && activePhase && !stuck;

   if (!notifying) {
      telegram.update(now);
   }

   // Etapa 12 owns the update channel (/ota). Until then the command is answered explicitly and
   // NOTHING is persisted or restarted - a half-implemented OTA would risk the running image.
   if (telegram.commandOtaRequested()) {
      Serial.println("Comando /ota recebido (canal de atualizacao entra na Etapa 12).");
      telegram.sendText("Comando /ota recebido, mas o canal de atualizacao ainda nao foi portado (Etapa 12). Nada foi alterado.");
   }

   if (telegram.commandRebootRequested()) {
      Serial.println("Comando /reboot recebido.");

      // Persist the Telegram offset BEFORE the reboot, otherwise the same update is delivered again on
      // the next boot and the command loops forever.
      persisted.tgUpdateOffset = telegram.updateOffset();
      saveState();

      telegram.sendText("Comando /reboot recebido. Reiniciando.");
      delay(100);
      ESP.restart();
   }

   if (telegram.commandStatusRequested()) {
      Serial.println("Comando /s recebido.");

      // Read-only diagnostic reply. The four states come from the SAME source used by the monitoring
      // (InputGroup::state() -> PowerState), the version from FIRMWARE_VERSION and the uptime from
      // millis() (monotonic). Nothing is persisted, the device is not reset and no external service is
      // needed. Posted silently, like the LED state line.
      char message[512];
      buildStatusMessage(inputs.state(), FIRMWARE_VERSION, millis(), message, sizeof(message));

      int32_t messageId = 0;

      const bool ok = telegram.sendText(String(message), messageId, true);

      Serial.printf("[%lu] TG: status /s enviado resultado=%s id=%ld\n", static_cast<unsigned long>(millis()), ok ? "OK" : "FALHA",
                    static_cast<long>(messageId));
   }
}



bool telegramRetryWaiting() {
   if (!tgRetryPending) {
      return false;
   }

   if (static_cast<int32_t>(millis() - tgRetryNextMillis) < 0) {
      return true;
   }

   tgRetryPending = false;
   return false;
}

// A step succeeded (or was abandoned): the next one runs immediately.
void telegramRetryClear() {
   tgRetryPending = false;
   tgRetryAttempts = 0;
}

void telegramRetrySchedule(const char *label) {
   if (tgRetryAttempts < 0xFFFF) {
      tgRetryAttempts++;
   }

   uint16_t shifts = (tgRetryAttempts > 0) ? static_cast<uint16_t>(tgRetryAttempts - 1) : 0;

   if (shifts > 6) {
      shifts = 6;
   }

   uint32_t delayMs = TELEGRAM_RETRY_BACKOFF_MIN_MS << shifts;

   if (delayMs > TELEGRAM_RETRY_BACKOFF_MAX_MS) {
      delayMs = TELEGRAM_RETRY_BACKOFF_MAX_MS;
   }

   uint32_t retryAfterMs = static_cast<uint32_t>(telegram.lastRetryAfterSeconds()) * 1000UL;

   if (retryAfterMs > (TELEGRAM_RETRY_AFTER_MAX_S * 1000UL)) {
      retryAfterMs = TELEGRAM_RETRY_AFTER_MAX_S * 1000UL;
   }

   if (retryAfterMs > delayMs) {
      delayMs = retryAfterMs;
   }

   tgRetryPending = true;
   tgRetryNextMillis = millis() + delayMs;

   Serial.printf("[%lu] TG: retry %s em=%lums tentativa=%u\n", static_cast<unsigned long>(millis()), label, static_cast<unsigned long>(delayMs),
                 tgRetryAttempts);
}

// Resolves a persisted message id awaiting deletion. Returns true when the id no longer blocks the
// caller, which must then clear it and persist: Telegram confirmed the deletion, the message was
// already gone, or Telegram refused it permanently (older than 48 h / bot without the right).
// false means a transient failure: keep the id and retry later.
bool resolvePendingDelete(int32_t &pendingId, const char *label) {
   const Telegram::DeleteResult result = telegram.deleteMessage(pendingId);

   if (result == Telegram::DeleteResult::Failed) {
      return false;
   }

   if (result == Telegram::DeleteResult::Impossible) {
      Serial.printf("[%lu] TG: %s: exclusao impossivel (mais de 48h ou bot sem direito) id=%ld; id descartado\n",
                    static_cast<unsigned long>(millis()), label, static_cast<long>(pendingId));
   }

   return true;
}


// Boot notice text. The origin sends "reiniciado / versao / motivo"; here the basic diagnostics that
// MoniRes shows are added (device id, network, heap, local time and the four states), all of which are
// already known a few seconds after boot and cost nothing to read.
String buildBootMessage() {
   char line[512];
   char when[40];

   if (timeSource.synced()) {
      char stamp[24];
      TimeSource::formatBrasilia(timeSource.now().value, stamp, sizeof(stamp));
      snprintf(when, sizeof(when), "%s", stamp);
   } else {
      // The notice is sent as soon as Telegram answers (~2 s after boot), usually BEFORE the first NTP
      // sync. Saying so is better than printing a placeholder that looks like a bug.
      snprintf(when, sizeof(when), "sem NTP (sincroniza depois)");
   }

   const PowerState &s = inputs.state();

   snprintf(line, sizeof(line),
            "MoniDG reiniciado (dev %s)\nFirmware: %s\nMotivo: %s\nRede: %s (%d dBm)\nHeap: %uk livre, min %uk\nHora: %s\n"
            "Estado: rede=%d alim=%d offgrid=%d gerador=%d",
            DEVICE_ID, FIRMWARE_VERSION, rebootReasonDescription(bootReasonCode), wifi.localIp().c_str(), static_cast<int>(wifi.rssi()),
            static_cast<unsigned>(ESP.getFreeHeap() / 1024U), static_cast<unsigned>(ESP.getMinFreeHeap() / 1024U), when, s.redeDisponivel ? 1 : 0,
            s.alimentacaoRede ? 1 : 0, s.alimentacaoOffgrid ? 1 : 0, s.alimentacaoGerador ? 1 : 0);

   return String(line);
}

// Sends exactly ONE boot notice per boot, as soon as Telegram is reachable.
//
// Retention (Model B, same as the origin): exactly one reboot notice is kept in the chat.
// lastBootMessageId is the current one and bootDeletePendingId is a previous one whose deletion
// Telegram has not confirmed yet (retried until it succeeds or is permanently refused).
void serviceBootNotice() {
   if (!wifi.connected() || telegramCredentialsPending() || bootNoticeAbandoned) {
      return;
   }

   if (telegramRetryWaiting()) {
      return; // a previous failure is still backing off
   }

   // A previous notice awaiting its deletion is resolved FIRST - on every pass, even after this boot's
   // notice was sent. While it is pending no new notice is created.
   if (persisted.bootDeletePendingId != 0) {
      if (resolvePendingDelete(persisted.bootDeletePendingId, "notificacao de boot anterior")) {
         persisted.bootDeletePendingId = 0;
         saveState();

         Serial.printf("[%lu] TG: notificacao de boot anterior apagada (pendente)\n", static_cast<unsigned long>(millis()));
      } else {
         telegramRetrySchedule("notificacao de boot anterior");
         return;
      }
   }

   if (bootTextSent) {
      return;
   }

   const bool fromUpdate = (persisted.pendingBootReason == BOOT_REASON_OTA);

   int32_t messageId = 0;

   if (telegram.sendText(buildBootMessage(), messageId) && messageId > 0) {
      telegramRetryClear();

      const int32_t previousId = persisted.lastBootMessageId;

      // Persist the new id (and the previous one as pending) BEFORE deleting, so a failure between the
      // two steps can never lose the current reboot notice.
      persisted.lastBootMessageId = messageId;
      persisted.bootDeletePendingId = (previousId > 0 && previousId != messageId) ? previousId : 0;

      // Consume the OTA marker only after the message was actually delivered, in the same save.
      if (fromUpdate) {
         persisted.pendingBootReason = BOOT_REASON_NONE;
      }

      saveState();

      bootTextSent = true;

      Serial.printf("[%lu] TG: notificacao de boot enviada (motivo=%s) id=%ld\n", static_cast<unsigned long>(millis()),
                    rebootReasonDescription(bootReasonCode), static_cast<long>(messageId));

      // Etapa 11: enqueueVisual(inputs.state()) - the visual line follows the boot text.
      if (persisted.bootDeletePendingId != 0) {
         if (resolvePendingDelete(persisted.bootDeletePendingId, "notificacao de boot anterior")) {
            persisted.bootDeletePendingId = 0;
            saveState();

            Serial.printf("[%lu] TG: notificacao de boot anterior apagada\n", static_cast<unsigned long>(millis()));
         } else {
            Serial.printf("[%lu] TG: notificacao de boot anterior: apagar falhou id=%ld\n", static_cast<unsigned long>(millis()),
                          static_cast<long>(persisted.bootDeletePendingId));
            telegramRetrySchedule("notificacao de boot anterior");
         }
      }
   } else if (telegram.lastErrorFatal()) {
      // Nothing can be delivered this boot (token/chat/rights): not retried until the next transition,
      // so the loop is not turned into a request storm.
      bootNoticeAbandoned = true;
      Serial.printf("[%lu] TG: aviso de boot abandonado neste boot (error_code=%d sem recuperacao possivel)\n",
                    static_cast<unsigned long>(millis()), telegram.lastErrorCode());
   } else {
      telegramRetrySchedule("aviso de boot");
   }
}


} // namespace

void setup() {
   Serial.begin(115200);

   // Identify the running image before anything else: the sketch MD5 changes with any byte of the
   // firmware, so a bench log can be tied to the exact binary that produced it.
   printBootBanner();

   // SNTP start, exactly as in the origin: non-blocking, and it owns the reference from now on.
   timeSource.begin();
   benchClockDeadline = millis() + BENCH_EPOCH_SEED_DELAY_MS;

   fsMounted = stateStore.begin();

   haveState = fsMounted && stateStore.load(persisted);

   if (haveState) {
      Serial.println("STATE: state.bin carregado.");
   } else if (fsMounted) {
      Serial.println("STATE: sem state.bin valido; usando defaults.");
   }

   if (fsMounted) {
      if (!tbQueue.begin()) {
         Serial.println("AVISO: pending.bin nao pode ser recuperado; historico indisponivel.");
      } else if (tbQueue.invalidateSessionTimestamps()) {
         // Records written before this boot carry millis() of a session that no longer exists.
         Serial.println("HISTORICO: timestamps de sessao anterior marcados como LostSession.");
      }
   }

   // A reboot restarts millis(), so every persisted stamp of the loaded image belongs to a previous
   // session and is demoted BEFORE anything can try to resolve it. This must run before reconcileBoot(),
   // which writes a fresh stamp of THIS session and must stay SessionMillis.
   const bool demoted = haveState && demotePersistedSessionTimestamps(persisted);

   if (demoted) {
      Serial.println("STATE: timestamps persistidos rebaixados para LostSession.");
   }

   // Environment fence: AFTER the state is loaded and BEFORE any service starts, so a store written
   // under the other environment is never consumed here (env_tag.h / ENV_TAG_FILE).
   if (fsMounted) {
      applyEnvironmentTag();
   }

   // Captured once, before anything can clear the OTA marker: the mandatory boot snapshot publishes it
   // as the numeric reboot_reason.
   bootReasonCode = currentBootReasonCode();

   // Connectivity starts only after the state image is loaded (a future OTA boot depends on that
   // order) and before the acquisition: from here on update() is called on every loop.
   wifi.begin();
   telemetry.begin();

   // Telegram (Etapa 10): the persisted update_id + 1 is restored so a command already processed
   // before a reboot is not executed again. With a placeholder credential the bot is never polled.
   if (telegramCredentialsPending()) {
      Serial.printf("TG: credencial pendente em %s (ambiente %s) - bot nao sera consultado\n", activeSecretsFileName(),
                    TEST_MODE ? "TESTE" : "PRODUCAO");
   } else {
      telegram.begin(persisted.tgUpdateOffset);
   }

   inputs.begin();

   const PowerState &initial = inputs.state();
   printPower("Entradas iniciais", initial);

   if (persisted.validReliable) {
      printPower("Estado persistido", persisted.power);

      const uint32_t queued = tbQueue.count();

      if (persisted.tbLogHead > queued) {
         // head past the end of the file can only come from a truncated/erased queue: never walk
         // off the records that exist.
         persisted.tbLogHead = queued;
      }

      if (demoted) {
         // Persist the demotion once, so a second reboot does not re-read a resolvable SessionMillis.
         saveState();
      }
   }

   // Boot rule: the measured baseline (or the reconciliation of what happened while the device was
   // off) plus the mandatory boot snapshot carrying this boot's reason.
   reconcileBoot();

   Serial.printf("STATE: head=%u gaps=%u | boot_reason=%u (%s)\n", static_cast<unsigned>(persisted.tbLogHead),
                 static_cast<unsigned>(persisted.tbGapCount), static_cast<unsigned>(bootReasonCode), rebootReasonDescription(bootReasonCode));

   printClock("boot");
   printWifi("boot");
   // Seed the edge detector with the state already reached during setup, so the first loop does not
   // log the same connection twice.
   wifiWasConnected = wifi.connected();
   printStorage("boot");
   printHistory("boot");
   lastSample = millis();
   lastDiag = lastSample;
}

void loop() {
   const uint32_t now = millis();

   // Etapa 8: non-blocking connectivity, first in the loop so a connection is noticed as early as
   // possible (the NTP sync then happens on this or the next iteration) and never delays the
   // sampling below.
   wifi.update(now);

   const bool wifiUp = wifi.connected();

   if (wifiUp != wifiWasConnected) {
      wifiWasConnected = wifiUp;

      if (wifiUp) {
         Serial.printf("[%lu] REDE: conectado - ip=%s rssi=%d dBm\n", static_cast<unsigned long>(millis()), wifi.localIp().c_str(), static_cast<int>(wifi.rssi()));
      } else {
         Serial.printf("[%lu] REDE: sem conexao (status=%s) - aquisicao continua, nova tentativa a cada %u ms\n", static_cast<unsigned long>(millis()),
                       wifi.statusText(), static_cast<unsigned>(WIFI_RETRY_MS));
      }
   }

   // Bench-only (BENCH_EPOCH_SEED_* in config.h): seeds the system clock after the configured delay
   // so the interval WITHOUT a reference - the real field condition until Wi-Fi exists - can be
   // reproduced on the bench, including the events recorded inside it.
   if (BENCH_EPOCH_SEED_S > 0 && !benchClockSeeded && static_cast<int32_t>(now - benchClockDeadline) >= 0) {
      benchClockSeeded = true;
      seedBenchClock();
   }

   // Etapa 7: non-blocking (update() only reads time()) and it returns true exactly once per
   // session, on the first instant a reference clock exists.
   if (timeSource.update()) {
      onTimeSynced(BENCH_EPOCH_SEED_S > 0 ? "semeacao de bancada" : "NTP");
   }

   if (static_cast<uint32_t>(now - lastSample) >= INPUT_SAMPLE_MS) {
      // Sample FIRST and measure the interval: the sampling sits before every network call in the
      // loop, so this gap is the objective measure of "the acquisition was never held".
      const uint32_t sampleGap = static_cast<uint32_t>(now - lastSample);
      lastSample = now;

      if (sampleGap > maxSampleGap) {
         maxSampleGap = sampleGap;
      }

      if (sampleGap > (INPUT_SAMPLE_MS + 250UL)) {
         Serial.printf("[%lu] AVISO: amostragem atrasada %lums (bloqueio de rede?)\n", static_cast<unsigned long>(millis()),
                       static_cast<unsigned long>(sampleGap));
      }

      inputs.update(now);

      // Never publish/log a mixed composite while any channel is in debounce.
      if (inputs.changed() && inputs.settled()) {
         const PowerState &state = inputs.state();
         printPower("Transicao confirmada", state);
         // The unchanged-since-boot case still has to be recorded: handleTransition decides.
         if (!samePowerState(state, persisted.power)) {
            handleTransition(state, timeSource.now());
            bootNoticeAbandoned = false; // a new transition is a fresh chance for the Telegram API
         }
         inputs.clearChanged();
      }
   }

   // Confirms a rede failure whose grace window has elapsed. Pure state + millis() logic: the rest of
   // the firmware keeps running during the window.
   serviceRedeFailGrace();

   // Etapa 9: ThingsBoard. update() only reconnects/loops the MQTT client (never blocks on a publish),
   // publishPendingTb() sends ONE record per iteration so the acquisition is never held, and the
   // heartbeat is self-throttled to TB_HEARTBEAT_MS.
   telemetry.update(now);
   publishPendingTb();

   const uint32_t aliveEpoch = timeSource.synced() ? timeSource.now().value : 0;
   telemetry.publishHeartbeat(now, aliveEpoch);
   updateAlive(now);

   // Etapa 10: command polling. Non-blocking and internally rate-limited; it is the LAST thing in the
   // loop so nothing it does can delay the sampling above.
   handleTelegramCommands(now);

   // Etapa 11a: exactly one boot notice per boot, sent as soon as Telegram is reachable.
   serviceBootNotice();

   if (static_cast<uint32_t>(now - lastDiag) >= STORAGE_DIAG_MS) {
      lastDiag = now;
      printWifi("diagnostico");
      printStorage("diagnostico");
      Serial.printf("[%lu] LOOP: maior intervalo entre amostras = %lums (nominal %ums)\n", static_cast<unsigned long>(millis()),
                    static_cast<unsigned long>(maxSampleGap), static_cast<unsigned>(INPUT_SAMPLE_MS));
   }
}
