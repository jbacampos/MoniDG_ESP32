#include <Arduino.h>
#include <LittleFS.h>
#include <esp_arduino_version.h>
#include <esp_ota_ops.h>
#include <esp_system.h>
#include <stdio.h>
#include <sys/time.h>

#include "config.h"
#include "credentials.h"
#include "input_monitor.h"
#include "session_lifecycle.h"
#include "state_store.h"
#include "tb_queue.h"
#include "time_source.h"
#include "types.h"
#include "wifi_manager.h"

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

PersistedState persisted{};

uint32_t lastSample = 0;
uint32_t lastDiag = 0;
bool fsMounted = false;
// Last observed Wi-Fi state, only to log the connect/disconnect EDGE once (no polling spam).
bool wifiWasConnected = false;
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
   // session and is demoted BEFORE anything can try to resolve it. This must run before
   // adoptBaseline(), which writes a fresh stamp of THIS session and must stay SessionMillis.
   const bool demoted = haveState && demotePersistedSessionTimestamps(persisted);

   if (demoted) {
      Serial.println("STATE: timestamps persistidos rebaixados para LostSession.");
   }

   // Connectivity starts only after the state image is loaded (a future OTA boot depends on that
   // order) and before the acquisition: from here on update() is called on every loop.
   wifi.begin();

   inputs.begin();

   const PowerState &initial = inputs.state();
   printPower("Entradas iniciais", initial);

   if (!persisted.validReliable) {
      adoptBaseline(initial, timeSource.now());
   } else {
      printPower("Estado persistido", persisted.power);

      const uint32_t queued = tbQueue.count();

      if (persisted.tbLogHead > queued) {
         // head past the end of the file can only come from a truncated/erased queue: never walk
         // off the records that exist.
         persisted.tbLogHead = queued;
      }

      Serial.printf("STATE: head=%u gaps=%u\n", static_cast<unsigned>(persisted.tbLogHead), static_cast<unsigned>(persisted.tbGapCount));

      if (demoted) {
         // Persist the demotion once, so a second reboot does not re-read a resolvable SessionMillis.
         saveState();
      }
   }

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
      printWifi("diagnostico");
      printStorage("diagnostico");
   }
}
