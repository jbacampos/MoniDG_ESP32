#include <Arduino.h>
#include <LittleFS.h>
#include <esp_arduino_version.h>
#include <esp_ota_ops.h>
#include <esp_system.h>
#include <stdio.h>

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

   // Identify the running image before anything else: the sketch MD5 changes with any byte of the
   // firmware, so a bench log can be tied to the exact binary that produced it.
   printBootBanner();

   timeSource.begin();
   Serial.printf("RELOGIO: %s\n", timeSource.synced() ? "sincronizado (epoch)" : "sem NTP - timestamps em millis desta sessao");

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
