#include <Arduino.h>
#include <LittleFS.h>
#include <esp_arduino_version.h>
#include <esp_ota_ops.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>
#include <stdio.h>
#include <sys/time.h>

#include "boot_record.h"
#include "boot_reason.h"
#include "config.h"
#include "credentials.h"
#include "env_tag.h"
#include "event_duration.h"
#include "input_monitor.h"
#include "led_indicators.h"
#include "ota.h"
#include "ota_version.h"
#include "session_lifecycle.h"
#include "state_store.h"
#include "status_msg.h"
#include "sticker_maint.h"
#include "tb_queue.h"
#include "telegram.h"
#include "telegram_notifier.h"
#include "telemetry.h"
#include "tg_commands.h"
#include "tg_maint.h"
#include "tg_transport.h"
#include "time_source.h"
#include "types.h"
#include "visual_line.h"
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
LedIndicators indicators;
TimeSource timeSource;
StateStore stateStore;
TbQueue tbQueue;
WiFiManager wifi;
Telemetry telemetry;
Telegram telegram;
TelegramNotifier notifier;
Ota ota;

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
// RAM only: true when a CONFIRMED transition was recorded (ThingsBoard + visual queue) while the grace
// window was open - the ATS transfer that follows a fall, for example. If the mains then returns inside
// the window, that intermediate state is already published and has to be corrected with the current one
// (achado F32); otherwise ThingsBoard and the chat stay stuck in it.
bool redeGraceSubEventRecorded = false;
// Aquisicao paralela (variante A, docs/PLANO_PROCESSAMENTO_PARALELO.md): a aquisicao roda numa task propria no
// nucleo 0 e entrega as transicoes confirmadas ao `loop()` (nucleo 1) por esta fila. O loop continua dono
// unico de `persisted`, do LittleFS, do Telegram e do ThingsBoard - por isso nao ha' mutex.
struct InputEvent {
   PowerState state;
   Timestamp ts;
};

QueueHandle_t inputQueue = nullptr;
TaskHandle_t inputTaskHandle = nullptr;
// Escritos pela task de aquisicao e lidos pelo loop somente para a linha de diagnostico.
volatile uint32_t inputMaxGapMs = 0;     // maior intervalo entre amostras (evidencia de aceite)
volatile uint32_t inputLateSamples = 0;  // amostras que passaram de INPUT_SAMPLE_MS + 250 ms
volatile uint32_t inputQueueDropped = 0; // eventos perdidos por fila cheia (nao deve acontecer)
uint32_t inputLastSample = 0;

// Evidencia de bloqueio de REDE: maior intervalo entre dois passos do loop (a aquisicao tem metrica
// propria, medida na task, e nao depende deste numero).
uint32_t lastLoopMillis = 0;
uint32_t maxLoopGap = 0;

// RAM only: the Telegram phase being watched and the instant it was first seen, used by
// handleTelegramCommands() to keep a wedged phase from blocking getUpdates() forever.
uint8_t tgWatchedPhase = TG_PHASE_NONE;
uint32_t tgWatchedSince = 0;
bool tgStuckReported = false;
bool tgPhaseStuck = false; // diagnostic mirror of the last evaluation

// Diagnostic-only: defined below, used by the command gate.
const char *phaseName(uint8_t phase);

// Gate de retentativa dos envios do Telegram (definido mais abaixo). O poll de comandos o consulta para
// nao inserir um handshake TLS inteiro entre uma falha de envio e a nova tentativa (achado F34).
bool telegramRetryWaiting();
void telegramRetrySchedule(const char *label);
void telegramRetryClear();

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

// Resposta de /s ou /help aguardando REENVIO (RAM only).
//
// O comando ja' foi consumido do getUpdates quando a resposta e' enviada; se o envio falhar por um
// motivo transitorio (handshake TLS, NO_DATA_TIMEOUT), antes o operador simplesmente nao recebia nada
// - foi o que aconteceu em 12/12/2026 com um /s enviado logo depois do aviso de boot. Agora o texto fica
// aqui e e' reenviado pelo mesmo gate de retentativa usado pelos avisos (um slot; uma resposta nova
// substitui a anterior). Um erro FATAL da API (token/chat/direito) descarta, como nos demais envios.
char pendingCommandReply[640];
bool pendingCommandReplyValid = false;

// Diagnostico do poll adiado: sem esta linha, um /s enviado enquanto a sequencia FALTA/RETORNO (ou um
// backoff de envio) segurava o getUpdates nao deixava rastro nenhum no Serial.
uint32_t lastPollDeferredLog = 0;


// Visual line dedup: the LAST line actually sent and whether one was ever sent. RAM only; used only
// to avoid enqueuing a duplicate when nothing happened (never to suppress a queued transition).
bool visualStateKnown = false;
PowerState lastVisualState{};

// RAM only: millis() da ultima transicao ACEITA na fila visual. E' a janela de coalescencia da faixa
// (VISUAL_BAND_COALESCE_MS): transicoes que chegam juntas produzem UMA mensagem com o estado final, em vez
// de duas mensagens quase iguais (o offgrid desliga e, 2 s depois, o gerador entra). Um reboot zera o
// valor, o que so' antecipa a primeira publicacao.
uint32_t visualBandLastChangeMillis = 0;

// Diagnostic-only (achado F16): the hold message is printed once per hold, not on every loop pass.
bool visualHoldLogged = false;

// Achado F34: proxima tentativa da exclusao ADIADA do sticker de RETORNO anterior (RAM only; um reboot
// retoma o id persistido imediatamente, que e' o comportamento desejado).
uint32_t retCleanupNextMillis = 0;

// Defined after saveState(); declared here because the transition/grace/bootstrap paths enqueue
// snapshots of the state at the instant of the event.
void enqueueVisual(const PowerState &s);

// Snapshot of a CONFIRMED FALTA: it describes the fall instant, but is only confirmed after the grace
// window. `newerStateQueued` tells whether a transition confirmed DURING that window already put a NEWER
// state in the queue - only then the snapshot goes to the FRONT (chronological order, and the LAST line
// sent stays the CURRENT state). With nothing newer waiting it is queued like any other transition: it is
// the only line that can publish the fall (achado F33).
void enqueueVisualSnapshot(const PowerState &s, bool newerStateQueued);

// Boot record (NVS, MoniRes pattern): what the PREVIOUS run looked like (uptime/heap/RSSI at the last
// checkpoint) and how many boots the device already had. Written once per boot + one checkpoint every
// BOOT_RECORD_CHECKPOINT_MS, never in the hot path.
LastRun lastRun{};
uint32_t bootCount = 0;
uint32_t lastBootCheckpoint = 0;

// Set when a pending /ota was attempted in THIS boot and the image was NOT installed. It only changes
// the boot notice text: the reboot really was caused by /ota, but the update did not happen.
bool otaFailedThisBoot = false;

// /ota force em DOIS PASSOS (achado F37, molde do /reset do MoniRes_ESP32): o primeiro comando ARMA o
// pedido e o segundo confirma dentro de TELEGRAM_OTA_FORCE_CONFIRM_MS. RAM only: um reboot desarma.
bool otaForceArmed = false;
uint32_t otaForceArmedAt = 0;
// True when state.bin was loaded, i.e. the persisted stamps belong to a PREVIOUS session and must
// be demoted before anything can try to resolve them.
bool haveState = false;

// Bench clock seed bookkeeping (BENCH_EPOCH_SEED_* in config.h).
uint32_t benchClockDeadline = 0;
bool benchClockSeeded = false;

// Bench diagnostic only. The production interval constant arrives with the telemetry stage.
constexpr uint32_t STORAGE_DIAG_MS = 60000UL;

// Cap on the records SCANNED and printed per history dump: a 384 KiB queue cannot flood the serial,
// and the per-record LittleFS open/seek/read/close stays bounded (one-off full scans are opt-in).
constexpr uint32_t HISTORY_DIAG_MAX = 16;
constexpr bool HISTORY_DIAG_FULL_SCAN = false;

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
   Serial.println(" MoniDG_ESP32");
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
   // Espelho fisico: os quatro LEDs do gabinete seguem o estado CONFIRMADO (o mesmo da faixa do chat).
   Serial.printf("LEDS  : redeDisp=%u alimRede=%u offgrid=%u gerador=%u | %s | espelho do estado confirmado\n",
                 static_cast<unsigned>(PIN_LED_REDE_DISP), static_cast<unsigned>(PIN_LED_ALIM_REDE),
                 static_cast<unsigned>(PIN_LED_ALIM_OFFGRID), static_cast<unsigned>(PIN_LED_ALIM_GERADOR),
                 LED_INDICATORS_ACTIVE_HIGH ? "active-high" : "active-low");
   Serial.printf("TEMPO : amostra %u ms | debounce %u ms | estabilizacao %u..%u ms\n", static_cast<unsigned>(INPUT_SAMPLE_MS),
                 static_cast<unsigned>(INPUT_DEBOUNCE_MS), static_cast<unsigned>(INPUT_STABILIZE_MS),
                 static_cast<unsigned>(INPUT_STABILIZE_MAX_MS));
   // Which network the single TEST_MODE switch selected, and whether secrets.h is still a template.
   // The password is NEVER printed.
   Serial.printf("REDE  : STA | ambiente=%s | ssid=\"%s\" | credencial=%s\n", TEST_MODE ? "TESTE" : "PRODUCAO", ACTIVE_WIFI_SSID,
                 wifiCredentialsPending() ? "PENDENTE" : "ok");

   if (BENCH_FEATURES && BENCH_EPOCH_SEED_S > 0) {
      // Loud on purpose: a seeded clock is bench evidence and must never be read as a real NTP sync.
      Serial.printf("BENCH : relogio semeado em epoch=%u (BENCH_EPOCH_SEED_S) - NAO e sincronizacao NTP\n",
                    static_cast<unsigned>(BENCH_EPOCH_SEED_S));
   }

   Serial.println("==================================================================");
}

// Persiste o estado. Devolve false quando nao ha filesystem montado ou quando a gravacao (que ja' inclui
// a verificacao de leitura de volta, ver state_store.cpp) falhou. Quem derruba o aparelho por causa de um
// comando (/reboot, /ota) precisa deste retorno ANTES do restart: reiniciar sem o estado gravado repete
// o comando no boot seguinte ou instala nada depois de prometer a atualizacao.
bool saveState() {
   if (!fsMounted) {
      return false;
   }

   if (!stateStore.save(persisted)) {
      // Diagnostic-only: a failed save silently loses ids/state and is exactly the failure that
      // breaks cross-reboot retention, so it is never hidden.
      Serial.printf("[%lu] AVISO: falha ao gravar state.bin\n", static_cast<unsigned long>(millis()));
      return false;
   }

   return true;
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

// Uptime real, em segundos, do contador MONOTONICO de 64 bits do ESP.
//
// millis() volta a zero em ~49,7 dias e os valores de diagnostico publicados (uptime_s no heartbeat do
// ThingsBoard e o checkpoint em NVS que alimenta o "Rodou ..." do aviso de boot) nao devem seguir esse
// rollover: um uptime que "volta" sugere reboot e falseia a leitura da saude do aparelho. O contador de
// 64 bits do esp_timer so' e' reiniciado num reset de verdade.
uint32_t uptimeSeconds() {
   return static_cast<uint32_t>(esp_timer_get_time() / 1000000ULL);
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
//
// VARREDURA LIMITADA (rodada final, achado F37): a checagem de ordem percorria o arquivo INTEIRO com
// um open/seek/read/close do LittleFS por registro - ate' ~24,5 mil operacoes no pior caso (fila de
// 384 KiB), no boot e de novo no loop em onTimeSynced(), exatamente quando ThingsBoard e Telegram
// precisam do heap e do tempo. Agora a varredura cobre HISTORY_DIAG_MAX registros (o resumo com
// total/head/gaps continua sempre) e o log diz que ela foi limitada. HISTORY_DIAG_FULL_SCAN reativa o
// comportamento antigo para uma investigacao pontual de bancada.
void printHistory(const char *tag) {
   if (!fsMounted) {
      Serial.printf("[%lu] %s: historico indisponivel (LittleFS nao montado)\n", static_cast<unsigned long>(millis()), tag);
      return;
   }

   const uint32_t total = tbQueue.count();
   const uint32_t scanLimit = HISTORY_DIAG_FULL_SCAN ? total : (total < HISTORY_DIAG_MAX ? total : HISTORY_DIAG_MAX);

   uint32_t printed = 0;
   uint32_t outOfOrder = 0;
   unsigned long long lastMs = 0;
   bool haveLast = false;

   for (uint32_t index = 0; index < scanLimit; ++index) {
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

   Serial.printf("[%lu] %s: hist total=%u | head=%u | lidos=%u | fora-de-ordem=%u%s\n", static_cast<unsigned long>(millis()), tag,
                 static_cast<unsigned>(total), static_cast<unsigned>(persisted.tbLogHead), static_cast<unsigned>(printed),
                 static_cast<unsigned>(outOfOrder), (scanLimit < total) ? " (varredura limitada)" : "");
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

   // Segundo evento da fila de avisos (achado F11): mesma resolucao, para o RETORNO enfileirado
   // durante a indisponibilidade sair com a hora certa. So' quando ha um evento na segunda posicao.
   if (persisted.tgPending2 && timeSource.resolve(persisted.tgPending2Ts)) {
      changed = true;
   }

   // Janela de carencia aberta (achado F18): o instante da queda tem de ser resolvido AQUI. A FALTA so'
   // e' confirmada quando a carencia vence, e nesse momento ela entra em pending.bin com o carimbo de
   // redeFailStarted. Se ele ainda fosse SessionMillis, publishPendingTb() pararia nesse registro - a
   // fila e' FIFO - e NENHUM evento posterior chegaria ao ThingsBoard ate' um reboot, porque
   // onTimeSynced() roda uma unica vez por sessao. O aviso de FALTA tambem sairia como "horario
   // desconhecido" e a duracao do RETORNO ficaria impossivel de calcular.
   if (persisted.redeFailGraceActive && timeSource.resolve(persisted.redeFailStarted)) {
      changed = true;
   }

   // Instante da ultima FALTA: sem resolver, a duracao do proximo RETORNO ficaria "desconhecida" mesmo
   // com o relogio ja sincronizado nesta sessao.
   //
   // `value == 0` e' a sentinela de "nunca houve FALTA" (e' assim que o campo nasce num state.bin vazio
   // ou depois de um reset de historico). Sem esta guarda o campo VAZIO era resolvido contra a
   // referencia desta sessao e virava um Epoch no instante do boot - um instante que nunca existiu,
   // capaz de produzir uma "duracao da queda" ficticia num RETORNO sem queda previa. E' o mesmo
   // criterio que include/session_lifecycle.h ja' aplica ao rebaixar o carimbo.
   if (persisted.lastFallTs.value != 0 && timeSource.resolve(persisted.lastFallTs)) {
      changed = true;
   }

   // Instante da mudanca do estado atual (/s "Estado inalterado por ..."): mesma regra, com a mesma
   // sentinela de "desconhecido". Sem resolver, a linha ficaria "desconhecida" a sessao inteira depois
   // de o NTP entrar.
   if (persisted.powerSince.value != 0 && timeSource.resolve(persisted.powerSince)) {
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

   // O dump do historico NAO roda mais aqui (achado F37): onTimeSynced() e' chamado do loop(), e a
   // varredura do pending.bin bloqueava a aquisicao (e o proprio ThingsBoard) justamente quando a
   // referencia de relogio acabou de existir. O dump continua no boot (printHistory("boot")), agora com
   // varredura limitada.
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

   // Um estado mais NOVO ja' foi para a fila do espelho durante a janela (comutacao do ATS, por exemplo)?
   // E' o que decide onde o snapshot retro-datado desta FALTA entra, e tem de ser lido ANTES de a flag ser
   // zerada logo abaixo (achado F33).
   const bool newerVisualQueued = redeGraceSubEventRecorded;

   persisted.redeFailGraceActive = false;

   // A carencia terminou em FALTA confirmada: os sub-eventos publicados durante a janela pertencem a esta
   // queda (que agora e' real), entao nao ha nada a corrigir depois (achado F32).
   redeGraceSubEventRecorded = false;

   // Defensivo: onTimeSynced() roda UMA vez por sessao. Se naquele instante a referencia de relogio
   // ainda nao existia (rede subiu depois do sync, ou o carimbo veio de uma sessao anterior e foi
   // rebaixado), a FALTA entraria em pending.bin como SessionMillis e publishPendingTb() pararia nela:
   // a fila e' FIFO, entao nenhum evento posterior chegaria ao ThingsBoard ate' um reboot. Resolver aqui
   // e' barato quando o carimbo ja' e' Epoch e nao inventa instante nenhum quando falha.
   timeSource.resolve(persisted.redeFailStarted);

   Serial.printf("[%lu] REDE: FALTA confirmada (graca vencida) ts kind=%s value=%u\n", static_cast<unsigned long>(millis()),
                 tsKindText(persisted.redeFailStarted.kind), static_cast<unsigned>(persisted.redeFailStarted.value));

   // redeFailState is the snapshot of the fall instant, taken before the ATS transferred the load;
   // redeFailStarted is that same instant. The two always describe the same moment.
   enqueue(redeFailState, persisted.redeFailStarted);
   // Achado F40: o snapshot que viaja com o evento e' o estado ATUAL (persisted.power, ja' com a
   // transferencia do ATS assentada - e' a composicao que a faixa do aviso vai mostrar), nao o
   // estado do instante da queda, que ainda estava com a carga sem fonte nenhuma.
   notifier.onRedeTransition(persisted.redeFailStarted, persisted.power);

   // Inicio da janela cuja duracao o RETORNO publica ("Queda: 3d 20h 36m 59s"). Fica num campo
   // proprio porque redeFailStarted e' da logica da carencia e muda a cada queda detectada.
   persisted.lastFallTs = persisted.redeFailStarted;
   // A confirmed FALTA is a real transition: its snapshot (the state AT the fall instant) is queued for
   // the visual line. Achado F33: nada e' enviado durante a carencia (visualHoldPending) e a transicao que
   // ABRE a janela nao entra na fila, portanto com a fila vazia este snapshot e' a UNICA linha faltando e
   // precisa entrar (antes ele era descartado e o chat nunca mostrava o apagao). Se uma transicao confirmada
   // DENTRO da janela (o ATS comutou) ja' pos um estado mais novo na fila, ele entra na FRENTE - a ordem
   // cronologica se mantem e a ultima linha continua sendo o estado atual (medido 09/12/2026 11:39).
   enqueueVisualSnapshot(redeFailState, newerVisualQueued);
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
         redeGraceSubEventRecorded = false; // janela nova: nada foi publicado dentro dela ainda

         Serial.printf("[%lu] REDE: queda detectada (graca %lums) ts kind=%s value=%u\n", static_cast<unsigned long>(millis()),
                       static_cast<unsigned long>(REDE_FAIL_GRACE_MS), tsKindText(ts.kind), static_cast<unsigned>(ts.value));
      }

      // Instante do estado atual: a queda abre a janela e o estado composto (rede ja' em 0) comeca aqui.
      persisted.power = current;
      persisted.powerSince = ts;
      saveState();
      return;
   }

   // The mains came back inside the grace window: the fall was transient.
   if (redeChanged && current.redeDisponivel && persisted.redeFailGraceActive) {
      persisted.redeFailGraceActive = false;
      redeFailState = {};

      Serial.printf("[%lu] REDE: queda transitoria descartada (graca cancelada)\n", static_cast<unsigned long>(millis()));

      // Achado F32: se o ATS comutou DURANTE a carencia, o ThingsBoard e a fila visual ja' receberam esse
      // estado intermediario (por exemplo "rede=0 offgrid=1"). Sem registrar o estado ATUAL eles ficariam
      // presos nele depois de a instalacao voltar para a rede. O aviso FALTA/RETORNO continua suprimido (a
      // queda foi transitoria): aqui se corrige HISTORICO e ESPELHO, nao se anuncia evento.
      if (redeGraceSubEventRecorded) {
         enqueue(current, ts);
         enqueueVisual(current);

         Serial.printf("[%lu] REDE: estado atual registrado apos a queda transitoria (corrige historico/espelho)\n",
                       static_cast<unsigned long>(millis()));
      }

      redeGraceSubEventRecorded = false;
      persisted.power = current;
      persisted.powerSince = ts;
      saveState();
      return;
   }

   enqueue(current, ts);
   enqueueVisual(current); // the confirmed transition snapshot (state at this instant)

   // Uma transicao confirmada DURANTE a carencia (o ATS comutou, por exemplo) ja' foi publicada; se a rede
   // voltar antes de a carencia vencer, ela precisa ser corrigida pelo estado atual (bloco acima, F32).
   if (persisted.redeFailGraceActive) {
      redeGraceSubEventRecorded = true;
   }

   persisted.power = current;
   persisted.powerSince = ts;

   if (redeChanged) {
      Serial.printf("[%lu] TG: TRANSICAO rede=%d ts kind=%s value=%u\n", static_cast<unsigned long>(millis()), current.redeDisponivel ? 1 : 0,
                    tsKindText(ts.kind), static_cast<unsigned>(ts.value));

      // Achado F40: o snapshot do RETORNO e' o estado DESTA transicao (congelado na confirmacao).
      notifier.onRedeTransition(ts, current);
   }

   saveState();
   printStorage("pos-transicao");
}

// --- Aquisicao paralela (variante A) --------------------------------------------------------------
//
// Produtor: unico dono do InputMonitor. Amostra a cada INPUT_SAMPLE_MS e publica SOMENTE transicoes
// confirmadas - o mesmo gate de antes (changed() && settled()), para nunca publicar um composto
// misturado. Nao grava estado, nao chama LittleFS e nao fala com a rede: o loop (nucleo 1) continua dono
// de tudo isso.
void inputPublish(const PowerState &state, const Timestamp &ts);

// Consumidor: roda no `loop()`, com a transicao ja' na fila. Mantem a ordem e o instante de cada evento.
void handleInputEvent(const PowerState &state, const Timestamp &ts) {
   printPower("Transicao confirmada", state);

   // The unchanged-since-boot case still has to be recorded: handleTransition decides.
   if (!samePowerState(state, persisted.power)) {
      handleTransition(state, ts);
      bootNoticeAbandoned = false; // a new transition is a fresh chance for the Telegram API
   }
}

void inputPublish(const PowerState &state, const Timestamp &ts) {
   if (inputQueue == nullptr) {
      // Contingencia (fila/task nao criadas): entrega direta, no mesmo passo do loop.
      handleInputEvent(state, ts);
      return;
   }

   InputEvent event;
   event.state = state;
   event.ts = ts;

   // Nunca bloqueia: se a fila encher (impossivel na pratica), o evento e' descartado e CONTADO.
   if (xQueueSend(inputQueue, &event, 0) != pdTRUE) {
      inputQueueDropped = inputQueueDropped + 1;
   }
}

// One sampling step: used by the task (normal path) and by the loop (contingency, no task).
void inputSample(uint32_t now) {
   const uint32_t gap = static_cast<uint32_t>(now - inputLastSample);
   inputLastSample = now;

   if (gap > inputMaxGapMs) {
      inputMaxGapMs = gap;
   }

   if (gap > (INPUT_SAMPLE_MS + 250UL)) {
      inputLateSamples = inputLateSamples + 1;
   }

   inputs.update(now);

   if (inputs.changed() && inputs.settled()) {
      // Instante REAL da confirmacao (a mesma fonte usada antes da variante A): preserva kind/subsecond
      // e nunca inventa epoch - antes do NTP continua SessionMillis, resolvido depois por
      // TimeSource::resolve(). A copia viaja na fila porque o `loop()` pode estar bloqueado na rede.
      inputPublish(inputs.state(), timeSource.now());
      inputs.clearChanged();
   }
}

// Task fixada no nucleo 0: periodo fixo, sem jitter acumulado (vTaskDelayUntil). Nao imprime no Serial
// (a linha de diagnostico e' do loop) e nao chama nada que toque `persisted`.
void inputTask(void *) {
   inputLastSample = millis();

   TickType_t lastWake = xTaskGetTickCount();

   for (;;) {
      vTaskDelayUntil(&lastWake, pdMS_TO_TICKS(INPUT_SAMPLE_MS));
      inputSample(millis());
   }
}

// Drena a fila no INICIO de cada passo do loop, antes de qualquer chamada de rede.
void serviceInputEvents() {
   InputEvent event;

   while (xQueueReceive(inputQueue, &event, 0) == pdTRUE) {
      handleInputEvent(event.state, event.ts);
   }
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
// Empties the history in ONE filesystem operation (truncate + header). The old path was
// tbQueue.reset() followed by tbQueue.begin(): removing pending.bin and recreating it made the VFS
// print two E-level lines per drain (remove of the absent temp and the open of the absent file) - and
// there is always at least the boot record to drain, so it happened on every boot.
void resetQueueKeepingHeader() {
   if (!tbQueue.resetToEmpty()) {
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
      // Sem historico confiavel a duracao do estado comeca a ser contada deste boot.
      persisted.powerSince = timeSource.now();
      persisted.alive.timestamp = timeSource.now();
      persisted.alive.redeDisponivel = actual.redeDisponivel;
      persisted.tgNotifiedRede = actual.redeDisponivel;
      persisted.tgPending = false;
      persisted.tgPendingRede = false;
      persisted.tgPending2 = false;
      persisted.tgForceNotify = false;
      persisted.tgPhase = TG_PHASE_NONE;
      // Sem historico confiavel nao ha janela de queda a medir nem texto longo a preservar.
      persisted.lastFallTs = Timestamp{};
      persisted.longTexts.clear();
      persisted.redeFailGraceActive = false;
      persisted.validReliable = true;
      // Sem historico confiavel nao ha sticker de RETORNO anterior para apagar (achado F34).
      persisted.retDeletePendingId = 0;
      // Nem faixa anterior a preservar: o id apontado pode ser de outro historico. Os campos da antiga
      // "mensagem-ancora" (achados F35/F36) sao legado e nao sao mais gravados.
      persisted.lastVisualMessageId = 0;
      persisted.visualQueue.clear();

      enqueue(actual, timeSource.now(), bootReasonCode);
      saveState();
      return;
   }

   const bool before = persisted.power.redeDisponivel;
   const bool after = actual.redeDisponivel;

   // A grace window still pending at reboot survives: it is never turned into a FALTA by the reboot.
   if (persisted.redeFailGraceActive) {
      // O estado pode ter mudado com o aparelho desligado: nesse caso a duracao do estado comeca neste
      // boot. Se continua o mesmo, o `powerSince` persistido e' mantido (um Epoch atravessa o reboot).
      if (!samePowerState(actual, persisted.power)) {
         persisted.powerSince = timeSource.now();
      }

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
      // Mesma estimativa da queda e' o inicio do estado atual (o ultimo instante em que se sabe que o
      // estado anterior valia).
      persisted.powerSince = persisted.alive.timestamp;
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

   // Estado igual ao persistido (inclusive atravessando o reboot): a contagem continua. Estado diferente
   // sem transicao observada (caso C: a rede voltou com o aparelho desligado): comeca neste boot.
   if (!samePowerState(actual, persisted.power)) {
      persisted.powerSince = hasReconstruction ? reconstructed : timeSource.now();
   }

   persisted.power = actual;

   if (hasReconstruction) {
      enqueue(actual, reconstructed);
      // Achado F40: o snapshot do RETORNO reconstruido e' o estado observado neste boot.
      notifier.onBootReturnReconstruction(reconstructed, actual);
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
   // Subtracao protegida (achado F37): este log roda ANTES do limite de tbLogHead aplicado no setup(), e
   // uma fila truncada pode deixar head > count - o valor impresso era um underflow de ~4 bilhoes.
   const uint32_t queued = tbQueue.count();
   const uint32_t pending = (persisted.tbLogHead < queued) ? (queued - persisted.tbLogHead) : 0;

   resetQueueKeepingHeader();
   persisted.tbGapCount = 0;

   persisted.tgUpdateOffset = 0;
   persisted.tgUpdateOffset64 = 0;
   persisted.tgPending = false;
   persisted.tgPendingRede = false;
   persisted.tgPending2 = false;
   // Achado F40: os snapshots por evento sao do ambiente abandonado, junto com a fila.
   persisted.tgPendingPowerValid = false;
   persisted.tgPendingPower = PowerState{};
   persisted.tgPending2PowerValid = false;
   persisted.tgPending2Power = PowerState{};
   persisted.tgNotifiedRede = false;
   persisted.tgForceNotify = false;
   persisted.tgPhase = TG_PHASE_NONE;
   persisted.lastVisualMessageId = 0;
   persisted.visualDeletePendingId = 0;
   persisted.lastBootMessageId = 0;
   persisted.bootDeletePendingId = 0;
   // Achado F41: o dono do aviso de boot anterior tambem e' do ambiente abandonado.
   persisted.tgLastBootInAdmin = false;
   persisted.lastFallStickerId = 0;
   persisted.lastReturnStickerId = 0;
   // Exclusao adiada do sticker de RETORNO (achado F34): o id e' do ambiente abandonado.
   persisted.retDeletePendingId = 0;
   // A faixa de estado (id, exclusao pendente e fila) e o id do aviso de boot sao mensagens do chat
   // ABANDONADO: no ambiente novo a primeira faixa precisa ser publicada do zero. (Os campos da antiga
   // "mensagem-ancora" sao legado e nao sao mais gravados.)
   persisted.visualQueue = VisualQueue{};
   persisted.fallMaint = StickerEvent{};
   persisted.returnMaint = StickerEvent{};
   persisted.editQueue = StickerEditQueue{};
   // A duracao da queda e os textos longos pertencem ao ambiente que esta sendo abandonado.
   persisted.lastFallTs = Timestamp{};
   persisted.longTexts.clear();
   // A duracao do estado atual tambem e' do ambiente abandonado. O `powerSince` NAO fica zerado: o
   // estado que vale agora neste ambiente comecou a ser contado neste boot (um "desconhecida" aqui so'
   // confundiria, porque a leitura atual e' uma medida real do ambiente novo).
   persisted.powerSince = timeSource.now();

   // A janela de carencia e o espelho da linha visual TAMBEM sao do ambiente abandonado. Sem isso, uma
   // queda detectada no destino anterior seria confirmada AQUI, com o instante e o snapshot de la (o
   // ThingsBoard e o chat do ambiente novo receberiam um evento que nunca mediram). E o espelho, com
   // visualStateKnown verdadeiro, suprimiria por "duplicata" a PRIMEIRA linha do chat novo - que nunca
   // recebeu linha nenhuma.
   persisted.redeFailGraceActive = false;
   persisted.redeFailStarted = Timestamp{};
   redeFailGraceMillis = millis();
   redeFailState = {};
   visualStateKnown = false;
   lastVisualState = PowerState{};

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

// Achado F41: todas as respostas a comandos (incluindo as directas de /ota e /reboot em
// handleTelegramCommands) vao para o chat ADMIN efectivo. Um helper so' para nao repetir o destino
// em ~15 chamadas - e para o destino ser impossivel de esquecer num comando novo.
bool sendAdminText(const String &text) {
   return telegram.sendText(text, Telegram::TgDest::AdminEffective);
}

// Envia a resposta de um comando (/s, /help) e, numa falha TRANSITORIA, guarda o texto para reenvio.
//
// O comando ja' saiu do getUpdates quando chegamos aqui: sem este slot, uma falha de envio (handshake
// TLS, NO_DATA_TIMEOUT) fazia o operador nao receber NADA e nao ter como saber que o pedido foi lido.
// `false` significa "nao entregue agora" (ficou pendente ou foi descartado por erro fatal).
bool sendCommandReply(const char *text, int32_t &messageId) {
   // Achado F41: respostas de comando vao SEMPRE para o chat ADMIN efectivo (ADMIN, ou principal
   // no modo legado / com o latch de fallback armado). O slot de reenvio nao guarda destino: a
   // regra efectiva e' reavaliada a cada tentativa.
   if (telegram.sendText(String(text), messageId, true, Telegram::TgDest::AdminEffective)) {
      pendingCommandReplyValid = false;
      telegramRetryClear();
      return true;
   }

   if (telegram.lastErrorFatal()) {
      pendingCommandReplyValid = false;
      Serial.printf("[%lu] TG: resposta nao entregue (error_code=%d sem recuperacao possivel)\n", static_cast<unsigned long>(millis()),
                    telegram.lastErrorCode());
      return false;
   }

   snprintf(pendingCommandReply, sizeof(pendingCommandReply), "%s", text);
   pendingCommandReplyValid = true;

   Serial.printf("[%lu] TG: resposta nao entregue agora; sera reenviada (transporte=%s)\n", static_cast<unsigned long>(millis()),
                 tgTransportName(telegram.lastTransport()));

   telegramRetrySchedule("resposta do comando");
   return false;
}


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

   // Achado F34: com um envio do Telegram esperando retry, um getUpdates() aqui insere um handshake TLS
   // inteiro (medido: 2,6 s em 09/12/2026 19:31) entre a falha e a nova tentativa, prolongando justamente
   // o aviso que o operador esta' esperando. O poll e' adiado ate' o envio sair ou desistir.
   if (!notifying && !telegramRetryWaiting()) {
      telegram.update(now);

      // Achado F38: o offset NOVO e' persistido DURANTE a sessao, logo apos o poll - nao so' nos
      // caminhos que reiniciam (/ota instala, /reboot). Sem isto, /s, /help e /ota ja'-atualizado
      // eram reexecutados apos qualquer reboot ou queda de energia (e um update_id acima de
      // INT32_MAX nem em RAM avancava). So' grava quando o cursor andou: poll vazio nao toca o flash.
      // Falha de escrita: loga e segue - o anti-replay em RAM ja' impede a repeticao nesta sessao.
      const int64_t polledOffset = telegram.updateOffset();

      // Achado F39: `!=` (e nao `>`) porque o realinhamento pos-boot pode BAIXAR o cursor de proposito
      // (offset restaurado a frente do stream do bot atual); sem gravar a descida, o proximo boot
      // restauraria o offset errado de novo.
      if (polledOffset != persisted.tgUpdateOffset64) {
         const int64_t previousOffset = persisted.tgUpdateOffset64;

         persisted.tgUpdateOffset64 = polledOffset;

         if (saveState()) {
            Serial.printf("[%lu] TG: offset persistido %lld -> %lld\n", static_cast<unsigned long>(now),
                          static_cast<long long>(previousOffset), static_cast<long long>(polledOffset));
         } else {
            persisted.tgUpdateOffset64 = previousOffset;
            Serial.printf("[%lu] TG: offset %lld NAO persistido (state.bin); replay-so-em-RAM ate' a proxima gravacao\n",
                          static_cast<unsigned long>(now), static_cast<long long>(polledOffset));
         }
      }
   } else if (static_cast<uint32_t>(now - lastPollDeferredLog) >= 15000UL) {
      // Diagnostico (12/12/2026): sem esta linha um /s enviado durante uma sequencia em voo ou um
      // backoff de envio nao deixava rastro nenhum no Serial. Uma linha a cada 15 s no maximo.
      lastPollDeferredLog = now;

      Serial.printf("[%lu] TG POLL: adiado (fase=%s notificando=%d retry=%d)\n", static_cast<unsigned long>(now), phaseName(persisted.tgPhase),
                    notifying ? 1 : 0, tgRetryPending ? 1 : 0);
   }

   // Etapa 12: o canal de atualizacao agora e' real. A checagem NAO grava flash nem reinicia: um /ota
   // sem versao nova responde com a verdade e o aparelho continua. So quando ha versao posterior (ou
   // quando o modo de bancada aponta uma URL) o pedido e' persistido e o aparelho reinicia - a
   // instalacao em si roda no boot seguinte, com o heap limpo (runPendingOtaIfRequested()).
   //
   // `/ota force` (1.7.7) dispensa a COMPARACAO de versao: reinstala a release publicada mesmo que ela
   // seja igual ou anterior a instalada (recuperar uma gravacao suspeita ou voltar a uma versao). A tag
   // continua tendo de ser valida e trazer o asset; so' a comparacao e' ignorada.
   //
   // Em DOIS PASSOS: "/ota force" consulta a release, ARMA o pedido (RAM, 30 s) e mostra as duas versoes
   // pedindo a confirmacao; "/ota force ok" executa. Um downgrade/reinstalacao nunca acontece com um unico
   // comando digitado por engano.
   bool otaForce = false;
   bool otaRequested = false;

   // A confirmacao vem PRIMEIRO: se as duas mensagens chegarem no mesmo lote, o pedido armado no lote
   // anterior e' o que o operador esta confirmando. O pedido e' consumido SEMPRE (nao vale para a proxima).
   if (telegram.commandOtaForceConfirmRequested()) {
      const bool valid = otaForceConfirmValid(otaForceArmed, static_cast<uint32_t>(millis() - otaForceArmedAt), TELEGRAM_OTA_FORCE_CONFIRM_MS);

      otaForceArmed = false;

      if (!valid) {
         Serial.println("Comando /ota force ok sem pedido valido (ou fora do prazo); nada foi instalado.");

         sendAdminText("Nenhum /ota force aguardando confirmação (ou o prazo de 30s venceu). Nada foi instalado.");
      } else {
         otaRequested = true;
         otaForce = true;

         Serial.println("Comando /ota force confirmado; verificando versao publicada.");
      }
   }

   if (!otaRequested) {
      bool forceCommand = false;

      if (telegram.commandOtaRequested(forceCommand)) {
         if (forceCommand) {
            // PASSO 1: consulta a release SO' para mostrar as duas versoes e confirmar que ha' algo
            // instalavel antes de armar. Nada e' instalado aqui.
            //
            // A consulta usa force=true para reaproveitar a MESMA regra de aceitacao da instalacao
            // forcada: Newer = da' para instalar; UpToDate = tag invalida/rascunho/pre-lancamento (nao
            // arma); Unknown = sem rede/limite.
            Serial.println("Comando /ota force recebido; consultando a versao publicada antes de armar.");

            telemetry.closeConnection();

            String remoteVersion;
            String assetUrl;

            const Ota::VersionStatus published = ota.checkVersion(remoteVersion, assetUrl, true);

            if (published == Ota::VersionStatus::Unknown) {
               Serial.println("OTA: versao publicada indisponivel; /ota force NAO foi armado.");

               sendAdminText("Não foi possível verificar a versão publicada no GitHub. Nada foi armado nem instalado.");
            } else if (published == Ota::VersionStatus::UpToDate) {
               Serial.printf("OTA: /ota force sem instalacao (tag publicada \"%s\" invalida/rascunho/pre-lancamento)\n", remoteVersion.c_str());

               sendAdminText(String("A versão publicada (") + remoteVersion +
                                 ") não é instalável (rascunho, pré-lançamento ou versão inválida). Nada foi armado.");
            } else {
               otaForceArmed = true;
               otaForceArmedAt = millis();

               Serial.printf("Comando /ota force ARMADO (publicada=%s, instalada=%s).\n", remoteVersion.c_str(), FIRMWARE_VERSION);

               sendAdminText(String("Versão instalada: ") + FIRMWARE_VERSION + "\nVersão publicada no GitHub: " + remoteVersion +
                                 "\nTem certeza? Para confirmar, envie o comando abaixo em até 30s:\n/ota force ok");
            }
         } else {
            otaRequested = true;
         }
      }
   }

   if (otaRequested) {
      Serial.printf("Comando /ota%s recebido. Verificando versao publicada.\n", otaForce ? " force" : "");

      // Libera o contexto TLS do ThingsBoard antes da checagem: dois clientes TLS ao mesmo tempo
      // fragmentam o heap, e a checagem precisa de espaco para o JSON.
      telemetry.closeConnection();

      String remoteVersion;
      String assetUrl;

      const Ota::VersionStatus version = ota.checkVersion(remoteVersion, assetUrl, otaForce);

      if (version == Ota::VersionStatus::Unknown) {
         Serial.println("OTA: versao remota indisponivel; atualizacao nao iniciada.");
         sendAdminText("Não foi possível verificar a versão disponível no GitHub. Atualização não iniciada.");
      } else if (version == Ota::VersionStatus::UpToDate) {
         if (otaForce) {
            // Com force so' chega aqui uma tag INVALIDA (rascunho/pre-lancamento ja' sao recusados antes):
            // nada foi instalado e a mensagem diz por que, em vez de fingir que atualizou.
            Serial.printf("OTA: force sem instalacao (tag remota invalida: \"%s\")\n", remoteVersion.c_str());
            sendAdminText(String("Forçado, mas a versão publicada (") + remoteVersion +
                              ") não é uma versão válida. Nada foi instalado.");
         } else {
            // Mesmo molde do /ota force (duas versoes na resposta), distinguindo IGUAL de INFERIOR
            // - e sem prometer atualizacao quando a publicada e' invalida/rascunho/pre-lancamento.
            ota_version::Semver publishedSemver;
            ota_version::Semver installedSemver;

            if (!ota_version::parse(remoteVersion.c_str(), publishedSemver)) {
               Serial.printf("OTA: publicada nao instalavel (instalada=%s remota=\"%s\")\n", FIRMWARE_VERSION, remoteVersion.c_str());
               sendAdminText(String("A versão publicada (") + remoteVersion +
                                 ") não é instalável (rascunho, pré-lançamento ou versão inválida). Nada foi instalado.\nVersão instalada: " +
                                 FIRMWARE_VERSION);
            } else if (ota_version::parse(FIRMWARE_VERSION, installedSemver) &&
                       ota_version::compare(publishedSemver, installedSemver) < 0) {
               Serial.printf("OTA: publicada anterior (instalada=%s remota=%s)\n", FIRMWARE_VERSION, remoteVersion.c_str());
               sendAdminText(String("MoniDG já está atualizado. A versão publicada é anterior à instalada.\nVersão instalada: ") +
                                 FIRMWARE_VERSION + "\nVersão publicada no GitHub: " + remoteVersion);
            } else {
               Serial.printf("OTA: ja atualizado (instalada=%s remota=%s)\n", FIRMWARE_VERSION, remoteVersion.c_str());
               sendAdminText(String("MoniDG já está atualizado.\nVersão instalada: ") + FIRMWARE_VERSION +
                                 "\nVersão publicada no GitHub: " + remoteVersion);
            }
         }
      } else {
         Serial.printf("OTA: %s %s (instalada %s); pedido a persistir\n", otaForce ? "reinstalando" : "nova versao", remoteVersion.c_str(),
                       FIRMWARE_VERSION);

         // A URL do asset precisa caber em PersistedState::otaAssetUrl (achado F37). O checkVersion() ja'
         // recusa o que nao cabe; esta checagem existe porque o snprintf abaixo TRUNCARIA em silencio e o
         // boot do OTA baixaria um endereco invalido depois desta resposta prometer a atualizacao.
         if (assetUrl.length() >= OTA_ASSET_URL_MAX) {
            Serial.printf("OTA: URL do asset (%u B) excede OTA_ASSET_URL_MAX (%u B); nada foi instalado.\n",
                          static_cast<unsigned>(assetUrl.length()), static_cast<unsigned>(OTA_ASSET_URL_MAX));
            sendAdminText("A URL do asset excede o limite de armazenamento do aparelho. Atualização não iniciada.");
            return;
         }

         // A ORDEM importa: gravar e conferir o pedido ANTES de avisar e reiniciar. Antes o aparelho
         // respondia "Reiniciando para atualizar" e reiniciava mesmo quando state.bin nao podia ser
         // gravado: nada era instalado, a promessa ficava sem cumprimento e o operador nao tinha como
         // saber. O offset e' gravado no MESMO commit (sem ele o /ota voltaria depois do reboot).
         const int64_t previousOffset = persisted.tgUpdateOffset64;

         persisted.tgUpdateOffset64 = telegram.updateOffset();
         persisted.otaRequested = true;
         snprintf(persisted.otaAssetUrl, sizeof(persisted.otaAssetUrl), "%s", assetUrl.c_str());
         persisted.pendingBootReason = BOOT_REASON_OTA;

         if (!saveState()) {
            // Rollback: sem o pedido gravado nada pode ficar marcado para o proximo boot.
            persisted.tgUpdateOffset64 = previousOffset;
            persisted.otaRequested = false;
            persisted.otaAssetUrl[0] = '\0';
            persisted.pendingBootReason = BOOT_REASON_NONE;

            Serial.println("OTA: pedido NAO persistido (state.bin); reinicio cancelado.");
            sendAdminText("Não foi possível gravar o pedido de atualização no armazenamento. Nada foi instalado.");
            return;
         }

         if (otaForce) {
            sendAdminText(String("Reinstalando a versão publicada: ") + remoteVersion + " (instalada: " + FIRMWARE_VERSION +
                              "). Reiniciando para atualizar.");
         } else {
            sendAdminText(String("Nova versão disponível: ") + remoteVersion + " (instalada: " + FIRMWARE_VERSION +
                              "). Reiniciando para atualizar.");
         }

         delay(200);
         ESP.restart();
      }
   }

   if (telegram.commandRebootRequested()) {
      Serial.println("Comando /reboot recebido.");

      // Persist the Telegram offset BEFORE the reboot, otherwise the same update is delivered again on
      // the next boot and the command loops forever. Sem conferir a gravacao, reiniciar criaria
      // exatamente esse laco (o comando voltaria em todo boot): melhor recusar e continuar vivo.
      const int64_t previousOffset = persisted.tgUpdateOffset64;

      persisted.tgUpdateOffset64 = telegram.updateOffset();

      if (!saveState()) {
         persisted.tgUpdateOffset64 = previousOffset;

         Serial.println("TG: /reboot recusado (state.bin nao gravado); nada foi reiniciado.");
         sendAdminText("Não foi possível gravar o estado. O reinício foi cancelado; tente novamente.");
         return;
      }

      sendAdminText("Comando /reboot recebido. Reiniciando.");
      delay(100);
      ESP.restart();
   }

   if (telegram.commandStatusRequested()) {
      Serial.println("Comando /s recebido.");

      // Read-only diagnostic reply. Traz, sob demanda, o diagnostico que o aviso de boot de producao
      // deixou de publicar em toda reinicializacao (motivo, execucao anterior, rede, heap, hora). Os
      // quatro estados vem do estado CONFIRMADO (`persisted.power`) - a mesma fonte do espelho dos LEDs e
      // da faixa do chat, ja' atualizado pela transicao que a task de aquisicao entregou neste passo -,
      // a versao de FIRMWARE_VERSION e o uptime de millis() (monotonico). Nada e' persistido, o aparelho
      // nao reinicia e nenhum servico externo e' necessario. Enviado em silencio, como a linha de LEDs.
      StatusInfo info;
      info.deviceId = DEVICE_ID;
      info.version = FIRMWARE_VERSION;
      info.bootCount = static_cast<unsigned long>(bootCount);
      info.bootReason = rebootReasonDescription(bootReasonCode);
      // Uptime MONOTONICO em SEGUNDOS, do contador de 64 bits do ESP (achado F37f): com millis() - ou
      // com o valor em ms que o formatUptime() da origem recebe - o /s passaria a mostrar um uptime
      // "reiniciado" depois de 49,7 dias, contradizendo o heartbeat do ThingsBoard e o "Rodou ..." do
      // aviso de boot.
      info.uptimeSeconds = uptimeSeconds();

      info.wifiUp = wifi.connected();
      const String ip = info.wifiUp ? wifi.localIp() : String();
      info.ip = ip.c_str();
      info.rssi = static_cast<int>(wifi.rssi());

      info.freeHeap = ESP.getFreeHeap();
      info.minFreeHeap = ESP.getMinFreeHeap();

      // Ha' quanto tempo o estado composto esta' inalterado (a ultima transicao CONFIRMADA). A duracao so'
      // e' publicada quando os dois carimbos sao comparaveis (Epoch com Epoch, ou SessionMillis do mesmo
      // boot) - a MESMA regra do "Queda:" do RETORNO; sem isso a linha diz que e' desconhecida, nunca um
      // valor inventado. `powerSince` e' persistido: um Epoch atravessa o reboot e a contagem continua.
      char stateDuration[24];

      if (persisted.powerSince.value != 0 && formatEventElapsed(persisted.powerSince, timeSource.now(), stateDuration, sizeof(stateDuration))) {
         info.stateSinceText = stateDuration;
      } else {
         info.stateSinceText = "";
      }

      char message[640];
      buildStatusMessage(persisted.power, info, message, sizeof(message));

      int32_t messageId = 0;

      const bool ok = sendCommandReply(message, messageId);

      Serial.printf("[%lu] TG: status /s resultado=%s id=%ld\n", static_cast<unsigned long>(millis()), ok ? "OK" : "PENDENTE/FALHA",
                    static_cast<long>(messageId));
   }

   if (telegram.commandHelpRequested()) {
      Serial.println("Comando /help recebido.");

      // Lista dos comandos, no mesmo molde do MoniRes_ESP32 (include/status_msg.h, puro e coberto pelo
      // harness). Enviada em silencio, como o /s: e' uma resposta a um pedido explicito, nao um aviso.
      char message[512];
      buildHelpMessage(message, sizeof(message));

      int32_t messageId = 0;

      const bool ok = sendCommandReply(message, messageId);

      Serial.printf("[%lu] TG: ajuda /help resultado=%s id=%ld\n", static_cast<unsigned long>(millis()), ok ? "OK" : "PENDENTE/FALHA",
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

   uint32_t retryAfterMs = static_cast<uint32_t>(telegram.lastRetryAfterSeconds()) * 1000UL;

   if (retryAfterMs > (TELEGRAM_RETRY_AFTER_MAX_S * 1000UL)) {
      retryAfterMs = TELEGRAM_RETRY_AFTER_MAX_S * 1000UL;
   }

   // Achado F15: a curva 3/6/12/24 s e' para falha RAPIDA. Uma tentativa que gastou segundos no
   // DNS/handshake (DNS/rota mortos, ~14 s medidos) salta direto ao teto, senao cada retry custa mais 14 s
   // de loop cego - foi assim que uma FALTA levou 121 s para sair em 09/12/2026. Achado F17: a medida e' a
   // fase de CONEXAO, nao a duracao total (uma resposta lenta do servidor nao e' rota morta).
   const uint32_t connectMs = telegram.lastConnectDurationMs();
   const uint32_t delayMs = nextTelegramRetryDelay(tgRetryAttempts, connectMs, retryAfterMs);

   tgRetryPending = true;
   tgRetryNextMillis = millis() + delayMs;

   Serial.printf("[%lu] TG: retry %s em=%lums tentativa=%u conexao=%lums%s\n", static_cast<unsigned long>(millis()), label, static_cast<unsigned long>(delayMs),
                 tgRetryAttempts, static_cast<unsigned long>(connectMs),
                 telegramSlowConnect(connectMs) ? " (falha lenta; DNS/rota)" : "");
}

// Reenvia a resposta de comando que ficou pendente (RAM, um slot). Roda quando o chat esta' livre:
// nenhuma sequencia FALTA/RETORNO em voo e nenhum envio em backoff. O gate e' o MESMO dos avisos, entao
// uma falha aqui entra na curva 3/6/12.../60 s e nunca vira rajada de requisicoes.
void servicePendingReply() {
   if (!pendingCommandReplyValid || telegramRetryWaiting()) {
      return;
   }

   if (persisted.tgPhase != TG_PHASE_NONE) {
      return; // a sequencia FALTA/RETORNO tem prioridade na ordem do chat
   }

   int32_t messageId = 0;

   if (telegram.sendText(String(pendingCommandReply), messageId, true, Telegram::TgDest::AdminEffective)) {
      pendingCommandReplyValid = false;
      telegramRetryClear();

      Serial.printf("[%lu] TG: resposta pendente entregue id=%ld\n", static_cast<unsigned long>(millis()), static_cast<long>(messageId));
      return;
   }

   if (telegram.lastErrorFatal()) {
      pendingCommandReplyValid = false;

      Serial.printf("[%lu] TG: resposta pendente abandonada (error_code=%d)\n", static_cast<unsigned long>(millis()), telegram.lastErrorCode());
      return;
   }

   telegramRetrySchedule("resposta do comando");
}

// Achado F41: UMA recusa por lote no chat principal ("Este grupo nao aceita comandos
// administrativos"), best-effort e SEM fila de retry: cada recusa e' um HTTPS bloqueante e o
// aviso de FALTA/RETORNO tem prioridade absoluta - so' sai com a sequencia terminada e sem envio
// em backoff. Se falhar, perde-se a recusa (log no Serial); o comando ja' foi recusado na origem.
// O latch e' RAM only: um reboot perde a recusa pendente (um comando novo gera outra).
bool refusalPendingLocal = false;

void serviceMainRefusal() {
   if (telegram.consumeMainRefusal()) {
      refusalPendingLocal = true;
   }

   if (!refusalPendingLocal) {
      return;
   }

   if (persisted.tgPhase != TG_PHASE_NONE || telegramRetryWaiting()) {
      return; // espera o chat libertar; o latch fica armado para a proxima passagem
   }

   refusalPendingLocal = false;

   const bool ok = telegram.sendText("Este grupo não aceita comandos administrativos", Telegram::TgDest::Main);

   Serial.printf("[%lu] TG: recusa no principal %s (error_code=%d)\n", static_cast<unsigned long>(millis()), ok ? "enviada" : "NAO entregue (best-effort, sem retry)",
                 telegram.lastErrorCode());
}

// Resolves a persisted message id awaiting deletion. Returns true when the id no longer blocks the
// caller, which must then clear it and persist: Telegram confirmed the deletion, the message was
// already gone, or Telegram refused it permanently (older than 48 h / bot without the right).
// false means a transient failure: keep the id and retry later.
// Destino do aviso de boot ANTERIOR (achado F41): o chat registado em tgLastBootInAdmin. Um aviso
// publicado no modo legado esta' no principal; um publicado em split esta' no ADMIN.
Telegram::TgDest bootNoticeDest() {
   return persisted.tgLastBootInAdmin ? Telegram::TgDest::Admin : Telegram::TgDest::Main;
}

// Resolves a persisted message id awaiting deletion. `dest` e' o chat DONO da mensagem (achado
// F41): deleteMessage sem chat acertaria o chat errado por colisao de message_id.
bool resolvePendingDelete(int32_t &pendingId, const char *label, Telegram::TgDest dest = Telegram::TgDest::Main) {
   const Telegram::DeleteResult result = telegram.deleteMessage(pendingId, dest);

   if (result == Telegram::DeleteResult::Failed) {
      return false;
   }

   if (result == Telegram::DeleteResult::Impossible) {
      Serial.printf("[%lu] TG: %s: exclusao impossivel (mais de 48h ou bot sem direito) id=%ld; id descartado\n",
                    static_cast<unsigned long>(millis()), label, static_cast<long>(pendingId));
   }

   return true;
}


// A 1.7.9 agendava a exclusao da faixa de estado ANTERIOR, porque o modelo era "uma unica faixa no chat"
// (achados F34/F35). Desde o retrocesso de 11/12/2026 as faixas FICAM no chat como historico - a unica
// excecao e' a reducao dos 36 h, que substitui o texto do aviso e leva junto a faixa que viajava nele.
//
// Portanto um id herdado de uma imagem anterior NAO e' apagado: ele so' e' descartado, com log explicito,
// para nao ficar tentando uma exclusao em toda passada do loop. Descartar (e nao apagar) e' o que preserva
// o historico do chat e evita um deleteMessage desnecessario logo depois do boot.
void discardLegacyBandDeletion() {
   if (persisted.visualDeletePendingId == 0) {
      return;
   }

   Serial.printf("[%lu] TG: faixa id=%ld mantida no chat (politica nova: as faixas ficam no historico); "
                 "exclusao pendente da 1.7.9 descartada\n",
                 static_cast<unsigned long>(millis()), static_cast<long>(persisted.visualDeletePendingId));

   persisted.visualDeletePendingId = 0;
   saveState();
}


// Boot notice text (Telegram), different per environment (1.7.7):
//
//   PRODUCAO (TEST_MODE false) - o minimo que identifica o evento, tres linhas:
//       MoniDG reiniciado
//       Motivo: Energização
//       Firmware: <versao instalada>
//
//   TESTE (TEST_MODE true) - o banner de bancada: dispositivo/contador de boots, motivo, rede (IP/RSSI)
//   e heap. Desde 12/12/2026 NAO traz mais "Rodou:" nem "Hora:" (pedido de produto: a primeira mostrava
//   "0h 00m / RSSI 0" em todo boot e a segunda saia "sem NTP (sincroniza depois)"). O estado vai na faixa
//   no fim do aviso.
//
// O restante do banner nao se perdeu: ele vive no /s, sob demanda, em vez de em toda reinicializacao.
// A nota de FALHA de OTA aparece nos dois modos - e' um evento operacional (o operador pediu /ota e a
// imagem nao entrou) e omiti-la faria o chat mentir sobre a atualizacao.
//
// Achado F36 (10/12/2026): este builder devolve o texto SEM a faixa de estado; a faixa entra no FIM por
// withBootBand(). O aviso de boot continua sendo a PRIMEIRA faixa da sessao, mas nao e' mais reeditado por
// transicoes seguintes (retrocesso de 11/12/2026): cada uma publica a sua propria mensagem.
//
// O buffer tem o tamanho de VISUAL_CARRIER_BASE_MAX DE PROPOSITO: se o banner um dia crescer alem disso, o
// aviso publicado sai truncado no chat em vez de a composicao (base + faixa) estourar em silencio. O banner
// de bancada medido (~290 B no pior caso) cabe com folga.
String buildBootText() {
   const char *reason = rebootReasonDescription(bootReasonCode);
   const char *otaNote = otaFailedThisBoot ? "\nOTA: tentativa falhou - imagem atual mantida" : "";

   char line[VISUAL_CARRIER_BASE_MAX];

   if (!TEST_MODE) {
      snprintf(line, sizeof(line), "MoniDG reiniciado\nMotivo: %s\nFirmware: %s%s", reason, FIRMWARE_VERSION, otaNote);
      return String(line);
   }

   // Aviso de bancada sem as linhas "Rodou:" e "Hora:" (pedido de produto, 12/12/2026): a primeira
   // mostrava "0h 00m / RSSI 0" em todo boot e a segunda saia "sem NTP (sincroniza depois)" porque o
   // aviso e' enviado ~2 s depois de ligar. O detalhe da execucao anterior continua no Serial
   // (`BOOT: registro #N | execucao anterior: ...`) e o estado vai na faixa no fim.
   snprintf(line, sizeof(line),
            "MoniDG reiniciado (dev %s, boot #%lu)\nFirmware: %s\nMotivo: %s\nRede: %s (%d dBm)\nHeap: %uk livre, min %uk%s",
            DEVICE_ID, static_cast<unsigned long>(bootCount), FIRMWARE_VERSION, reason, wifi.localIp().c_str(), static_cast<int>(wifi.rssi()),
            static_cast<unsigned>(ESP.getFreeHeap() / 1024U), static_cast<unsigned>(ESP.getMinFreeHeap() / 1024U), otaNote);

   return String(line);
}

// O aviso publicado no chat: o texto-base e, no FIM, a faixa dos LEDs do estado atual (achado F36). Uma
// mensagem so', o que apresenta o estado junto com o aviso sem custar um envio a mais.
String withBootBand(const String &base) {
   char band[VISUAL_BAND_MAX];
   visualLine(persisted.power, band, sizeof(band));

   char text[VISUAL_CARRIER_BASE_MAX + VISUAL_BAND_MAX + 2];
   composeVisualText(base.c_str(), band, text, sizeof(text));

   return String(text);
}

// O aviso de boot ja' leva a faixa do estado atual e e' a PRIMEIRA faixa da sessao.
//
// Retrocesso de 11/12/2026: o aviso NAO e' mais a "mensagem-ancora" que as transicoes seguintes reeditam
// (uma edicao nao notifica o grupo) e a faixa da sessao anterior NAO e' apagada - ela fica no chat como
// historico. Aqui so' se registra o id publicado e se sincroniza o espelho de RAM.
//
// A fila visual e' dispensada: a faixa recem-publicada ja' mostra o estado ATUAL, e publicar em seguida o
// que estava esperando (fila restaurada de um reboot, por exemplo) escreveria um estado que ja' passou.
//
// Achado F41: isto so' vale quando o aviso de boot foi para o chat PRINCIPAL (modo legado ou latch
// de fallback). No modo dividido o boot vai ao ADMIN: nao toca no espelho nem na fila do principal
// (a primeira faixa do principal continua a ser publicada pela transicao/aviso seguinte), e a
// `lastVisualMessageId` persistida continua a ser apenas diagnostico do principal.
void adoptBootVisualBand(int32_t messageId) {
   if (messageId <= 0) {
      return;
   }

   if (telegram.effectiveDestIsAdmin()) {
      return;
   }

   persisted.lastVisualMessageId = messageId;

   persisted.visualQueue.clear();

   // O espelho do chat passa a ser a faixa do aviso de boot (RAM): a primeira transicao sera' publicada
   // mesmo que volte a um estado igual ao de uma faixa anterior.
   lastVisualState = persisted.power;
   visualStateKnown = true;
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
      // Achado F41: apaga SEMPRE no chat onde o aviso anterior foi publicado (tgLastBootInAdmin).
      if (resolvePendingDelete(persisted.bootDeletePendingId, "notificacao de boot anterior", bootNoticeDest())) {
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

   int32_t messageId = 0;

   // Achado F36: o texto publicado ja' leva a faixa no fim. Retrocesso de 11/12/2026: esse e' o UNICO uso do
   // builder alem do aviso - a faixa nao e' mais guardada para reeditar a mensagem depois.
   const String base = buildBootText();

   // Achado F41: o aviso de boot vai para o ADMIN efectivo (ADMIN em split; principal no legado /
   // latch). `bootInAdmin` regista ONDE ele ficou, para a exclusao do anterior acertar no chat dono.
   const bool newBootInAdmin = telegram.effectiveDestIsAdmin();

   if (telegram.sendText(withBootBand(base), messageId, false, Telegram::TgDest::AdminEffective) && messageId > 0) {
      telegramRetryClear();

      const int32_t previousId = persisted.lastBootMessageId;
      const bool previousInAdmin = persisted.tgLastBootInAdmin;

      // Persist the new id (and the previous one as pending) BEFORE deleting, so a failure between the
      // two steps can never lose the current reboot notice.
      persisted.lastBootMessageId = messageId;
      persisted.tgLastBootInAdmin = newBootInAdmin;
      // Achado F41: so' ha' exclusao pendente quando o anterior vive NO MESMO chat que o aviso novo.
      // Se o chat mudou (legado -> split, ou split -> fallback), o aviso antigo fica como historico
      // no chat anterior - apagar pelo message_id noutro chat poderia apagar a mensagem errada -
      // e a retencao Model B recomeca do zero no chat novo (log abaixo, nunca silencioso).
      if (previousId > 0 && previousId != messageId && previousInAdmin == newBootInAdmin) {
         persisted.bootDeletePendingId = previousId;
      } else {
         persisted.bootDeletePendingId = 0;

         if (previousId > 0 && previousId != messageId) {
            Serial.printf("[%lu] TG: aviso de boot anterior mantido no chat anterior (F41: destino mudou admin=%d->%d id=%ld)\n",
                          static_cast<unsigned long>(millis()), previousInAdmin ? 1 : 0, newBootInAdmin ? 1 : 0,
                          static_cast<long>(previousId));
         }
      }

      // Este aviso carrega a primeira faixa da sessao: registra o id e sincroniza o espelho. A atribuicao
      // vem ANTES do saveState() abaixo, para id do aviso e id da faixa irem na MESMA escrita.
      adoptBootVisualBand(messageId);

      // O marcador de OTA nao e' consumido aqui: setup() ja' o zerou depois de bootReasonCode (RAM)
      // captura-lo, e e' esse valor de RAM que o texto acima publica. Assim o aviso continua dizendo
      // "Atualizacao OTA (/ota)" neste boot sem deixar o marcador para o proximo.
      saveState();

      bootTextSent = true;

      Serial.printf("[%lu] TG: notificacao de boot enviada (motivo=%s) id=%ld\n", static_cast<unsigned long>(millis()),
                    rebootReasonDescription(bootReasonCode), static_cast<long>(messageId));

      // A faixa NAO e' enfileirada aqui: ela ja' foi publicada no fim deste aviso (adoptBootVisualBand
      // acima). Enfileirar o mesmo estado publicaria uma SEGUNDA faixa logo abaixo do aviso.
      //
      // A retencao do aviso de boot continua a mesma (Model B: um aviso no chat). E' a unica exclusao de
      // mensagem que sobrou no caminho da faixa, e ela funciona: os ensaios registraram
      // "notificacao de boot anterior apagada" para os pares 999->1001 e 811->812.
      if (persisted.bootDeletePendingId != 0) {
         if (resolvePendingDelete(persisted.bootDeletePendingId, "notificacao de boot anterior", bootNoticeDest())) {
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


// Applies the visual-queue decision (`visualEnqueuePlan`, include/tg_maint.h) and persists it. `backDated`
// marks the FALTA snapshot (an instant PRECEDING the queue contents); `newerQueued` says a transition
// confirmed during the grace window already queued a NEWER state, the only case where the snapshot has to
// go to the FRONT.
void applyVisualEnqueue(const PowerState &s, bool backDated, bool newerQueued) {
   // The mirror holds the state of the LAST line sent: it is what tells whether this snapshot is news.
   const bool mirrorMatches = visualStateKnown && samePowerState(s, lastVisualState);

   const VisualEnqueuePlan plan = visualEnqueuePlan(persisted.visualQueue.empty(), visualStateKnown, mirrorMatches, backDated,
                                                    newerQueued && !persisted.visualQueue.empty());

   if (plan == VisualEnqueuePlan::Skip) {
      if (backDated) {
         Serial.printf("[%lu] TG: snapshot da queda dispensado (nada pendente e o chat ja mostra este estado)\n",
                       static_cast<unsigned long>(millis()));
      }

      return;
   }

   const bool prepend = (plan == VisualEnqueuePlan::Prepend);

   if (prepend ? !persisted.visualQueue.pushFront(s) : !persisted.visualQueue.push(s)) {
      Serial.printf("[%lu] TG: fila visual cheia; %s (dropped=%u)\n", static_cast<unsigned long>(millis()),
                    prepend ? "snapshot da queda coalescido" : "transicao mais antiga coalescida",
                    static_cast<unsigned>(persisted.visualQueue.dropped));
   }

   // Janela de coalescencia da faixa (retrocesso de 11/12/2026): enquanto uma transicao acabou de entrar, a
   // faixa espera VISUAL_BAND_COALESCE_MS. Numa rajada do ATS (o offgrid desliga e o gerador entra 2 s
   // depois) o operador recebe UMA mensagem com o estado final, em vez de duas quase iguais - e o grupo nao
   // e' inundado (limite de 20 mensagens por minuto).
   visualBandLastChangeMillis = millis();

   saveState();
}

// Queues one confirmed electrical transition for the band. `s` is the state AT the transition instant:
// it is what the queue keeps (persisted, so a reboot never loses a confirmed transition) and what the
// chronological order of the queue describes.
//
// A faixa publicada, porem, e' composta com o estado ATUAL no instante do envio (retrocesso de 11/12/2026,
// requisito 1): numa queda detectada no segundo 0 e avisada no segundo 15 a faixa mostra os estados do
// segundo 15. A unica supressao continua sendo a de um estado igual ao da ultima faixa publicada quando
// nada esta' pendente - uma transicao que volta a um valor anterior e' noticia e entra na fila.
void enqueueVisual(const PowerState &s) {
   applyVisualEnqueue(s, false, false);
}

// Queues the snapshot of a CONFIRMED FALTA (its instant PRECEDES what is already queued, because the grace
// window keeps it from being queued when the transition happens).
//
// Achado F33: com a espera do F16 (`visualHoldPending`) nada e' enviado durante a carencia, e a transicao
// que ABRE a janela (rede 1 -> 0) nao entra na fila - `handleTransition` retorna antes de `enqueueVisual`.
// Logo, com a fila VAZIA na confirmacao, este snapshot e' a UNICA linha que pode publicar o apagao: antes
// ele era descartado (`visualBackDatedAccepted`) e o espelho do chat ficava no estado pre-queda; no RETORNO
// a linha seguinte era suprimida como duplicata do espelho velho (medido em 09/12/2026 18:58).
//
// `newerStateQueued` (uma transicao confirmada DENTRO da janela, como a comutacao do ATS, ja' pos um estado
// mais novo na fila) e' o que faz o snapshot ir para a FRENTE: ordem cronologica e ultima linha = estado
// atual (medido em 09/12/2026 11:39, quando o snapshot "tudo apagado" substituiu a linha correta).
void enqueueVisualSnapshot(const PowerState &s, bool newerStateQueued) {
   applyVisualEnqueue(s, true, newerStateQueued);
}

// Publica UMA faixa por passagem quando o Telegram esta' livre.
//
// Retrocesso de 11/12/2026 (docs/ETAPA13_CHECKLIST.md secao 20): a faixa passou a ser uma MENSAGEM NOVA a
// cada transicao confirmada, e nao uma edicao da mensagem anterior. O Telegram NAO notifica uma edicao, e o
// operador precisa ser avisado de cada mudanca de estado; por isso as faixas anteriores ficam no chat como
// historico. A unica excecao continua sendo a reducao dos 36 h, que substitui o texto de um aviso antigo e
// leva junto a faixa que viajava nele.
//
// Garantias herdadas dos achados anteriores que continuam valendo:
//   - ordem (achado F16): nada sai durante a carencia da queda nem com uma sequencia FALTA/RETORNO em voo;
//   - coalescencia (requisito 2 do retrocesso): uma rajada de transicoes vira UMA mensagem com o estado
//     final, depois da janela VISUAL_BAND_COALESCE_MS;
//   - a faixa mostra o estado do INSTANTE do envio (requisito 1), nunca um snapshot antigo da fila.
void serviceVisualNotice() {
   // A boot notice permanently refused by the API means the bot cannot post at all: the LED line is
   // not attempted either (it would only repeat the same doomed request).
   if (bootNoticeAbandoned) {
      return;
   }

   // Achado F41: no modo dividido o aviso de boot mora no ADMIN - a faixa do PRINCIPAL nao espera
   // por ele (um boot no ADMIN em retry prendia a faixa do grupo). No legado/fallback o gate e' o
   // actual: a faixa avulsa so' sai depois do aviso de boot que a antecede no mesmo chat.
   const bool bootGateApplies = !telegram.effectiveDestIsAdmin();

   if ((bootGateApplies && !bootTextSent) || !wifi.connected() || telegramCredentialsPending()) {
      return;
   }

   if (telegramRetryWaiting()) {
      return; // a previous failure is still backing off
   }

   // Achado F16: a linha de estado nunca entra no chat antes do aviso da queda. Enquanto a carencia corre
   // (a queda ainda pode ser confirmada e virar sticker + mensagem) ou uma sequencia FALTA/RETORNO esta' em
   // voo, a linha espera - em 09/12/2026 13:27 o "⚪ ⚪ 🟡 ⚪" entrou ~20 s ANTES do "FALTOU LUZ!". A fila
   // nao perde nada: ela drena em ordem cronologica assim que a sequencia termina.
   if (visualHoldPending(persisted.redeFailGraceActive, persisted.tgPhase != TG_PHASE_NONE)) {
      if (!visualHoldLogged) {
         visualHoldLogged = true;

         // The line wraps because the message is long; the flag keeps it to one line per hold.
         Serial.printf("[%lu] TG: LEDs aguardando o aviso da queda (graca=%d fase=%s fila=%u)\n", static_cast<unsigned long>(millis()),
                       persisted.redeFailGraceActive ? 1 : 0, phaseName(persisted.tgPhase), static_cast<unsigned>(persisted.visualQueue.count));
      }

      return; // never interleave with the grace window or the FALTA/RETORNO sequence
   }

   visualHoldLogged = false;

   // Achado F40: com um aviso FALTA/RETORNO ja' enfileirado (ainda nao iniciado, ou entre uma
   // sequencia e outra), a faixa avulsa ESPERA. A faixa do aviso mostra o snapshot do EVENTO,
   // mais velho que o estado atual quando a rede voltou durante o envio; publicar a avulsa antes
   // dele inverte a ordem (o estado novo apareceria antes do aviso da queda que o explica) e,
   // ao limpar a fila, apagaria o unico sinal de que o estado atual ainda nao foi mostrado.
   // Um RETORNO forcado (reconstrucao no boot) nao entra aqui: a prioridade e' dele.
   if (persisted.tgPending && !persisted.tgForceNotify) {
      return;
   }

   const VisualSendKind kind = visualNextSend(persisted.visualQueue.empty());

   if (kind == VisualSendKind::None) {
      return;
   }

   // Coalescencia: com uma transicao recem-chegada a faixa espera a janela, para a rajada virar UMA
   // mensagem (o estado final). Nada se perde: a fila continua la' e a faixa e' composta do estado atual.
   if (!visualBandQuietElapsed(millis(), visualBandLastChangeMillis, VISUAL_BAND_COALESCE_MS)) {
      return;
   }

   // Estado ATUAL, que e' o que os quatro LEDs mostram no instante desta composicao. `persisted.power` e' o
   // ultimo estado confirmado - nunca o snapshot guardado na fila, que pode descrever um instante que ja'
   // passou (e' o caso do snapshot retro-datado da queda, confirmado 15 s depois).
   const PowerState line = persisted.power;

   // O estado atual pode ter voltado ao que a ultima faixa ja' mostra (A -> B -> A dentro da janela de
   // coalescencia): nao ha' nada de novo a publicar e a fila e' dispensada.
   if (visualStateKnown && samePowerState(line, lastVisualState)) {
      persisted.visualQueue.clear();
      saveState();
      return;
   }

   char band[VISUAL_BAND_MAX];
   visualLine(line, band, sizeof(band));

   int32_t messageId = 0;

   // Mensagem NOVA (com notificacao, salvo VISUAL_BAND_SILENT): e' a notificacao que faz o operador ver a
   // mudanca de estado - uma edicao da mensagem anterior passaria em silencio.
   const bool ok = telegram.sendText(String(band), messageId, VISUAL_BAND_SILENT, Telegram::TgDest::Main);

   switch (visualBandOutcome(ok, telegram.lastTransport(), telegram.lastErrorFatal())) {
      case VisualBandOutcome::Published:
         break;

      case VisualBandOutcome::Ambiguous:
         // O pedido saiu inteiro e a resposta nao chegou: o Telegram provavelmente publicou a faixa, mas o id
         // e' desconhecido. Repetir criaria uma SEGUNDA mensagem igual (defeito medido em 09/12/2026 19:31) e
         // nao ha' mais ancora que torne a repeticao idempotente. Conta como publicada, com log explicito.
         Serial.printf("[%lu] TG: LEDs: resposta AMBIGUA; a faixa pode ter sido publicada sem id conhecido (nao sera repetida)\n",
                       static_cast<unsigned long>(millis()));
         break;

      case VisualBandOutcome::Retry:
         // Transient: a transicao enfileirada e' MANTIDA e a faixa e' repetida depois do backoff.
         telegramRetrySchedule("LEDs");
         return;

      case VisualBandOutcome::Abandon:
         // Nothing can be delivered this boot (token/chat/rights).
         bootNoticeAbandoned = true;
         Serial.printf("[%lu] TG: LEDs abandonados neste boot (error_code=%d sem recuperacao possivel)\n",
                       static_cast<unsigned long>(millis()), telegram.lastErrorCode());
         return;
   }

   telegramRetryClear();

   if (messageId > 0) {
      // Diagnostico apenas: id da ULTIMA faixa publicada. Nada e' editado nem apagado por causa dele - as
      // faixas anteriores ficam no chat como historico.
      persisted.lastVisualMessageId = messageId;
   }

   persisted.visualQueue.clear();

   saveState();

   lastVisualState = line;
   visualStateKnown = true;

   Serial.printf("[%lu] TG: LEDs enviados rede=%d alim_rede=%d offgrid=%d gerador=%d id=%ld pendentes=%u\n", static_cast<unsigned long>(millis()),
                 line.redeDisponivel ? 1 : 0, line.alimentacaoRede ? 1 : 0, line.alimentacaoOffgrid ? 1 : 0, line.alimentacaoGerador ? 1 : 0,
                 static_cast<long>(messageId), static_cast<unsigned>(persisted.visualQueue.count));
}


// Absolute Unix time (seconds); 0 when no absolute clock exists yet (the maintenance windows are
// absolute-time based, so it simply waits for NTP).
uint32_t absoluteNow() {
   if (timeSource.synced()) {
      return timeSource.now().value;
   }

   return 0;
}

// Attempts the text simplification of one sticker event (a current slot or a queued job).
// Returns true when it acted.
bool stickerAttemptEdit(StickerEvent &job, uint32_t nowEpoch) {
   if (job.textId <= 0) {
      job.state = static_cast<uint8_t>(StickerMaintState::Done); // nothing to edit
      return true;
   }

   // O texto simplificado COM a duracao da queda vive no armazenamento proprio (nao cabe nos 44 B de
   // StickerEvent::shortText); o shortText e' o fallback quando a entrada nao existe.
   const char *longText = persisted.longTexts.find(job.textId);
   const String substitute = (longText != nullptr) ? String(longText) : String(job.shortText);

   // Achado F41: os textos simplificados aos 36 h sao os avisos do chat principal.
   const Telegram::EditResult r = telegram.editMessageText(job.textId, substitute, Telegram::TgDest::Main);

   if (r != Telegram::EditResult::Failed) {
      // Edited / already carries the substitute text / nothing to edit: done.
      job.state = static_cast<uint8_t>(StickerMaintState::Done);
      job.nextAttemptEpoch = 0;

      // A entrada do texto longo cumpriu o papel: o texto ja esta no chat.
      persisted.longTexts.remove(job.textId);

      // Achado F35 + retrocesso de 11/12/2026: se ESTA mensagem carregava a faixa de estado, a reducao leva
      // a faixa junto (o texto substituto nao tem faixa) e isso e' ACEITO - o aviso antigo e' historico e
      // pode perder a faixa dele. A faixa NAO e' republicada aqui: republicar criaria uma mensagem nova (com
      // notificacao) para um estado que nao mudou, e o chat ja' mostra a ultima faixa nas transicoes
      // seguintes.

      Serial.printf("[%lu] TG: sticker: texto simplificado id=%ld resultado=%d%s\n", static_cast<unsigned long>(millis()),
                    static_cast<long>(job.textId), static_cast<int>(r), (longText != nullptr) ? " (com duracao)" : " (sem duracao)");
      return true;
   }

   // Transient: retry in STICKER_RETRY_S, never before the API asks.
   uint32_t wait = STICKER_RETRY_S;

   if (telegram.lastRetryAfterSeconds() > wait) {
      wait = telegram.lastRetryAfterSeconds();
   }

   job.nextAttemptEpoch = nowEpoch + wait;

   Serial.printf("[%lu] TG: sticker: edicao falhou (transitorio); nova tentativa em %us\n", static_cast<unsigned long>(millis()),
                 static_cast<unsigned>(wait));
   return true;
}

// One delete-or-edit step for a current FALTA/RETORNO slot. Returns true when it acted.
bool stickerSlotStep(StickerEvent &slot, const char *label, uint32_t nowEpoch) {
   const StickerAction action = stickerDecide(static_cast<StickerMaintState>(slot.state), slot.sentEpoch, slot.nextAttemptEpoch, nowEpoch);

   if (action == StickerAction::None) {
      return false;
   }

   if (action == StickerAction::GiveUp) {
      slot.state = static_cast<uint8_t>(StickerMaintState::Expired);
      Serial.printf("[%lu] TG: %s: janela de 48h vencida sem exclusao do sticker; desistindo\n", static_cast<unsigned long>(millis()), label);
      return true;
   }

   if (action == StickerAction::Edit) {
      return stickerAttemptEdit(slot, nowEpoch);
   }

   // Delete the sticker (the 36 h window is open).
   slot.state = static_cast<uint8_t>(StickerMaintState::DeletePending);

   if (slot.stickerId <= 0) {
      // Nothing to delete: the text simplification is owed.
      slot.state = static_cast<uint8_t>(StickerMaintState::EditPending);
      slot.nextAttemptEpoch = 0;
      return true;
   }

   const Telegram::DeleteResult r = telegram.deleteMessage(slot.stickerId, Telegram::TgDest::Main);

   if (r == Telegram::DeleteResult::Failed) {
      uint32_t wait = STICKER_RETRY_S;

      if (telegram.lastRetryAfterSeconds() > wait) {
         wait = telegram.lastRetryAfterSeconds();
      }

      slot.nextAttemptEpoch = nowEpoch + wait;

      Serial.printf("[%lu] TG: %s: exclusao falhou (transitorio); nova tentativa em %us\n", static_cast<unsigned long>(millis()), label,
                    static_cast<unsigned>(wait));
      return true;
   }

   if (r == Telegram::DeleteResult::Impossible) {
      // Telegram will never delete it: the sticker stays and its text is NOT simplified.
      slot.state = static_cast<uint8_t>(StickerMaintState::Expired);
      slot.stickerId = 0;
      slot.nextAttemptEpoch = 0;

      Serial.printf("[%lu] TG: %s: exclusao impossivel; sticker permanece (sem simplificacao do texto)\n", static_cast<unsigned long>(millis()),
                    label);
      return true;
   }

   // Deleted / NotFound: the sticker is gone and the text simplification is owed.
   slot.state = static_cast<uint8_t>(StickerMaintState::EditPending);
   slot.stickerId = 0;
   slot.nextAttemptEpoch = 0;

   Serial.printf("[%lu] TG: %s: sticker resolvido; edicao do texto pendente\n", static_cast<unsigned long>(millis()), label);
   return true;
}

// Sticker maintenance: deletes the FALTA/RETORNO stickers at 36 h and simplifies the associated texts
// once a sticker is gone. Runs at most one action per pass, only when no FALTA/RETORNO sequence is in
// flight and Telegram is free, so it never blocks the visual queue, ThingsBoard, /reboot, /ota or new
// transitions.
void serviceStickerMaint() {
   if (!wifi.connected() || telegramCredentialsPending()) {
      return;
   }

   if (persisted.tgPhase != TG_PHASE_NONE) {
      return;
   }

   if (telegramRetryWaiting()) {
      return; // a send is backing off; do not add requests
   }

   const uint32_t nowEpoch = absoluteNow();

   if (nowEpoch == 0) {
      return; // the windows need absolute time
   }

   bool acted = false;

   if (stickerSlotStep(persisted.fallMaint, "FALTA", nowEpoch)) {
      acted = true;
   } else if (stickerSlotStep(persisted.returnMaint, "RETORNO", nowEpoch)) {
      acted = true;
   } else {
      StickerEvent *job = persisted.editQueue.front();

      // Mesma politica dos slots (achado F19): uma falha transitoria agenda a proxima tentativa em
      // job->nextAttemptEpoch (STICKER_RETRY_S ou o retry_after do Telegram). Sem passar pela decisao
      // pura aqui, a cabeca da fila era tentada em TODO passo do loop: cada tentativa e' um HTTPS
      // bloqueante que cega a aquisicao dos GPIOs e, quando falha, um saveState() que reescreve
      // state.bin - dezenas de vezes por segundo num link ruim.
      const StickerAction jobAction =
         (job != nullptr)
            ? stickerDecide(static_cast<StickerMaintState>(job->state), job->sentEpoch, job->nextAttemptEpoch, nowEpoch)
            : StickerAction::None;

      if (jobAction == StickerAction::Edit && stickerAttemptEdit(*job, nowEpoch)) {
         if (job->state == static_cast<uint8_t>(StickerMaintState::Done)) {
            persisted.editQueue.pop();
         }

         acted = true;
      }
   }

   if (acted) {
      saveState();
   }
}


// Runs a pending /ota installation on a clean boot. Called from setup() right after wifi.begin() and
// BEFORE telegram.begin()/telemetry.begin(), so the OTA client is the first TLS client of the boot and
// gets the least fragmented heap.
//
// The request was already consumed by the /ota handler that persisted it; here it is consumed AGAIN
// before the attempt, so a failure (network, GitHub, download, image) can never turn into a reboot
// cycle: the next boot simply starts normally.
void runPendingOtaIfRequested() {
   // Bench mode: a non-empty BENCH_OTA_URL IS the request (empty in the field, and ignored unless
   // BENCH_FEATURES is enabled). It attempts once per boot, so the image swap can be demonstrated
   // without a published release and without a /ota command.
   const bool bench = BENCH_FEATURES && strlen(BENCH_OTA_URL) > 0;

   if (!persisted.otaRequested && !bench) {
      return;
   }

   persisted.otaRequested = false;
   saveState();

   // Fallback: um estado antigo (ou vazio) sem a URL do asset ainda consegue atualizar pelo endpoint
   // estavel da release, que e' publico e nao exige cabecalho extra.
   const char *url = bench ? BENCH_OTA_URL : (persisted.otaAssetUrl[0] != '\0' ? persisted.otaAssetUrl : OTA_FIRMWARE_URL);

   // Bounded wait for the network, exactly like the origin (OTA_BOOT_WIFI_WAIT_MS). The attempt runs at
   // ~1.9 s from power-on, BEFORE the interface is up: without this wait HTTPClient fails immediately
   // with http=-1 (measured on the bench).
   const uint32_t waitStart = millis();

   while (!wifi.connected() && static_cast<uint32_t>(millis() - waitStart) < OTA_BOOT_WIFI_WAIT_MS) {
      wifi.update(millis());
      delay(50);
   }

   if (!wifi.connected()) {
      // The request was already consumed: nothing is retried automatically on the next boot.
      otaFailedThisBoot = true;
      persisted.pendingBootReason = BOOT_REASON_NONE;
      saveState();

      Serial.printf("[%lu] OTA: sem Wi-Fi em %lums; tentativa cancelada (imagem atual mantida)\n", static_cast<unsigned long>(millis()),
                    static_cast<unsigned long>(OTA_BOOT_WIFI_WAIT_MS));
      return;
   }

   Serial.printf("[%lu] OTA: pedido pendente; iniciando instalacao (%s) apos %lums de espera pela rede\n", static_cast<unsigned long>(millis()),
                 bench ? "modo bancada" : "github", static_cast<unsigned long>(millis() - waitStart));

   if (!ota.run(url)) {
      // The image was NOT installed. Clear the OTA marker so the NEXT boot is classified normally
      // (otherwise every following boot would report "Atualizacao OTA"), and remember the failure so
      // this boot's notice tells the truth instead of implying an update happened.
      otaFailedThisBoot = true;
      persisted.pendingBootReason = BOOT_REASON_NONE;
      saveState();

      Serial.println("OTA: instalacao falhou; a imagem atual continua valendo e o boot prossegue.");
      return;
   }

   // Mark THIS reboot as the OTA one so the boot notice reports "Atualizacao OTA" and not "/reboot".
   persisted.pendingBootReason = BOOT_REASON_OTA;
   saveState();

   Serial.println("OTA: imagem instalada; reiniciando.");
   delay(200);
   ESP.restart();
}


} // namespace

void setup() {
   // Buffer de TX maior SO' em bancada (BENCH_FEATURES): cada requisicao do Telegram imprime um bloco
   // de ~12 linhas (~1,2 KB) de uma vez; com o anel de 256 B o `write` pode estourar o timeout e
   // descartar bytes, e a captura perde linhas no meio do bloco. Em campo o log serial nao e' consumido
   // em tempo real e esses ~4 KiB de heap nao se pagam.
   if (BENCH_FEATURES) {
      Serial.setTxBufferSize(4096);
   }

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
      const bool queueRepaired = tbQueue.begin();

      if (!queueRepaired) {
         // Falha de I/O, particao sem espaco para a reescrita ou formato desconhecido. O arquivo
         // continua legivel por count()/readAt(); o que NAO pode ser pulado e' o rebaixamento de sessao
         // abaixo - deixar um SessionMillis de uma sessao anterior vivo faria a conversao pos-NTP
         // resolve-lo contra a referencia desta e inventar uma epoca que nunca existiu.
         Serial.println("AVISO: pending.bin nao pode ser reparado nesta passada; historico mantido como esta.");
      }

      if (tbQueue.invalidateSessionTimestamps()) {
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

   // Politica nova (retrocesso de 11/12/2026): as faixas de estado FICAM no chat. Um id de exclusao
   // pendente herdado da 1.7.9 e' apenas descartado - nunca apagado -, antes de qualquer servico rodar.
   if (haveState) {
      discardLegacyBandDeletion();
   }

   // Captured once, before anything can clear the OTA marker: the mandatory boot snapshot publishes it
   // as the numeric reboot_reason.
   bootReasonCode = currentBootReasonCode();

   // Connectivity starts only after the state image is loaded (a future OTA boot depends on that
   // order) and before the acquisition: from here on update() is called on every loop.
   wifi.begin();

   // A pending /ota runs HERE: after wifi.begin() and before telegram.begin()/telemetry.begin(), so the
   // OTA client is the first TLS client of the boot (cleanest heap). Failure never blocks the boot.
   runPendingOtaIfRequested();

   // O marcador de OTA pertence a ESTE boot: bootReasonCode (RAM, capturado acima) ja' o registrou e e'
   // ele que o snapshot obrigatorio e o aviso publicam. Manter o marcador persistido fazia o boot
   // SEGUINTE ser classificado como OTA sempre que o aviso deste boot nao fosse entregue (credencial
   // pendente, sem rede, queda de energia antes do envio) - um reboot comum aparecia como "Atualizacao
   // OTA (/ota)" no chat e no ThingsBoard. Consumir aqui e' seguro: no caminho de sucesso
   // runPendingOtaIfRequested() ja' reiniciou, portanto este trecho so' roda quando nada foi instalado.
   if (persisted.pendingBootReason != BOOT_REASON_NONE) {
      persisted.pendingBootReason = BOOT_REASON_NONE;
      saveState();
   }

   telemetry.begin();

   // Telegram (Etapa 10): the persisted update_id + 1 is restored so a command already processed
   // before a reboot is not executed again. With a placeholder credential the bot is never polled.
   if (telegramCredentialsPending()) {
      Serial.printf("TG: credencial pendente em %s (ambiente %s) - bot nao sera consultado\n", activeSecretsFileName(),
                    TEST_MODE ? "TESTE" : "PRODUCAO");
   } else {
      telegram.begin(StateMigration::effectiveUpdateOffset(persisted));
      // Etapa 11: the notifier owns the FALTA/RETORNO phases (persisted), the message texts and the
      // adjective/verb rotation. It reuses the same state image, so a reboot resumes the phase.
      notifier.begin(&telegram, &stateStore, &persisted);
   }

   // Boot record (NVS): reads what the PREVIOUS run looked like and re-arms the checkpoint of this
   // one. A failure only disables the diagnostic - it never blocks the boot.
   if (boot_record::begin(ESP.getFreeHeap(), ESP.getMinFreeHeap(), lastRun, bootCount)) {
      Serial.printf("BOOT: registro #%lu | execucao anterior: %s (%lus, heap %u, min %u, rssi %d)\n", static_cast<unsigned long>(bootCount),
                    lastRun.valid ? "sim" : "nao", static_cast<unsigned long>(lastRun.uptimeS), static_cast<unsigned>(lastRun.freeHeap),
                    static_cast<unsigned>(lastRun.minFreeHeap), static_cast<int>(lastRun.rssi));
   }

   lastBootCheckpoint = millis();

   // Os LEDs fisicos ficam definidos (todos apagados) antes da primeira medicao: nunca mostram um estado
   // que ainda nao foi confirmado. O estado real e' escrito depois de reconcileBoot().
   indicators.begin();

   inputs.begin();

   const PowerState &initial = inputs.state();
   printPower("Entradas iniciais", initial);

   // Diagnostico: o nivel ELETRICO bruto de cada pino, antes da inversao. Com a interface atual
   // (PC817C: 3,3 V quando NAO ha tensao na entrada) um canal sem 220 V tem de aparecer em HIGH e o
   // estado logico correspondente em 0. Esta linha e' o que separa "polaridade configurada ao
   // contrario" de "modulo desconectado/sem alimentacao" quando o estado reportado parece impossivel
   // (por exemplo os quatro em 1, que significaria 220 V nas quatro entradas ao mesmo tempo).
   Serial.printf("[%lu] Entradas bruto: redeDisp=%s alimRede=%s offgrid=%s gerador=%s | 0=LOW 1=HIGH | inv=%u%u%u%u\n",
                 static_cast<unsigned long>(millis()), digitalRead(PIN_REDE_DISP) == HIGH ? "HIGH" : "LOW",
                 digitalRead(PIN_ALIM_REDE) == HIGH ? "HIGH" : "LOW", digitalRead(PIN_ALIM_OFFGRID) == HIGH ? "HIGH" : "LOW",
                 digitalRead(PIN_ALIM_GERADOR) == HIGH ? "HIGH" : "LOW", INPUT_REDE_DISPONIVEL_INVERTED ? 1U : 0U,
                 INPUT_ALIMENTACAO_REDE_INVERTED ? 1U : 0U, INPUT_ALIMENTACAO_OFFGRID_INVERTED ? 1U : 0U,
                 INPUT_ALIMENTACAO_GERADOR_INVERTED ? 1U : 0U);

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

   // Estado confirmado do boot (medido agora ou reconciliado com o persistido): primeiro espelho fisico.
   indicators.update(persisted.power);

   Serial.printf("STATE: head=%u gaps=%u | boot_reason=%u (%s)\n", static_cast<unsigned>(persisted.tbLogHead),
                 static_cast<unsigned>(persisted.tbGapCount), static_cast<unsigned>(bootReasonCode), rebootReasonDescription(bootReasonCode));

   printClock("boot");
   printWifi("boot");
   // Seed the edge detector with the state already reached during setup, so the first loop does not
   // log the same connection twice.
   wifiWasConnected = wifi.connected();
   printStorage("boot");
   printHistory("boot");

   // Aquisicao paralela (variante A): a FILA vem antes da task, e a task so' depois de reconcileBoot(), quando o
   // InputMonitor ja' tem o estado estabilizado do boot. Fixada no nucleo 0 - o loop do Arduino e o TLS
   // rodam no nucleo 1, entao um handshake longo (ou um DNS morto) nao interrompe mais a amostragem.
   inputLastSample = millis();
   inputQueue = xQueueCreate(INPUT_QUEUE_DEPTH, sizeof(InputEvent));

   if (inputQueue == nullptr) {
      Serial.println("AVISO: fila da aquisicao nao criada - amostragem volta para o loop (contingencia).");
   } else if (xTaskCreatePinnedToCore(inputTask, "aquisicao", INPUT_TASK_STACK, nullptr, INPUT_TASK_PRIORITY, &inputTaskHandle, INPUT_TASK_CORE) !=
              pdPASS) {
      Serial.println("AVISO: task da aquisicao nao criada - amostragem no loop (contingencia).");
      vQueueDelete(inputQueue);
      inputQueue = nullptr;
   } else {
      Serial.printf("AQUISICAO: task no nucleo %u (amostra %u ms, prioridade %u, stack %u B, fila %u eventos)\n",
                    static_cast<unsigned>(INPUT_TASK_CORE), static_cast<unsigned>(INPUT_SAMPLE_MS), static_cast<unsigned>(INPUT_TASK_PRIORITY),
                    static_cast<unsigned>(INPUT_TASK_STACK), static_cast<unsigned>(INPUT_QUEUE_DEPTH));
   }

   lastSample = inputLastSample;
   lastDiag = lastSample;
   lastLoopMillis = lastSample;
}

void loop() {
   const uint32_t now = millis();

   // Evidencia de bloqueio de REDE: maior intervalo entre dois passos do loop. A aquisicao tem metrica
   // propria (medida na task, no nucleo 0) e nao depende deste numero.
   const uint32_t loopGap = static_cast<uint32_t>(now - lastLoopMillis);
   lastLoopMillis = now;

   if (loopGap > maxLoopGap) {
      maxLoopGap = loopGap;
   }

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

   // Bench-only (BENCH_EPOCH_SEED_* em config.h, atras de BENCH_FEATURES): semeia o relogio do sistema
   // depois do atraso configurado para reproduzir na bancada o intervalo SEM referencia - a condicao real
   // de campo ate' o Wi-Fi existir -, inclusive os eventos registrados nele.
   if (BENCH_FEATURES && BENCH_EPOCH_SEED_S > 0 && !benchClockSeeded && static_cast<int32_t>(now - benchClockDeadline) >= 0) {
      benchClockSeeded = true;
      seedBenchClock();
   }

   // Etapa 7: non-blocking (update() only reads time()) and it returns true exactly once per
   // session, on the first instant a reference clock exists.
   if (timeSource.update()) {
      onTimeSynced((BENCH_FEATURES && BENCH_EPOCH_SEED_S > 0) ? "semeacao de bancada" : "NTP");
   }

   // Aquisicao paralela (variante A): as transicoes confirmadas pela task de aquisicao (nucleo 0) chegam ANTES de
   // qualquer chamada de rede deste passo, na ordem em que foram confirmadas e com o instante real de
   // cada uma. O gate changed() && settled() e o `samePowerState()` continuam iguais aos de antes.
   if (inputQueue != nullptr) {
      serviceInputEvents();
   }

   // Espelho fisico: sempre o estado CONFIRMADO (`persisted.power`), a mesma fonte da faixa do chat.
   // update() compara a mascara e so' escreve nos pinos quando algo mudou, entao isto custa uma
   // comparacao na maioria dos passos. A cadencia de 100 ms da origem e' mantida; no modo de contingencia
   // (fila/task nao criadas) este bloco tambem e' quem amostra - exatamente como antes da variante A.
   if (static_cast<uint32_t>(now - lastSample) >= INPUT_SAMPLE_MS) {
      lastSample = now;

      if (inputQueue == nullptr) {
         inputSample(now);
      }

      indicators.update(persisted.power);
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
   telemetry.publishHeartbeat(now, aliveEpoch, uptimeSeconds());
   updateAlive(now);

   // Etapa 10: command polling. Non-blocking and internally rate-limited; it is the LAST thing in the
   // loop so nothing it does can delay the sampling above.
   handleTelegramCommands(now);

   // Etapa 11: FALTA/RETORNO sequence (one step per pass), then the visual LED line, then the sticker
   // maintenance at 36 h. Each one checks by itself whether Telegram is free and the state allows it.
   if (!telegramCredentialsPending()) {
      notifier.update();

      // Achado F36: quando o aviso publica a faixa (texto do FALTA/RETORNO com os LEDs no fim), essa faixa e'
      // a ULTIMA linha enviada ao chat. O espelho em RAM precisa acompanhar: sem isso uma transicao que
      // voltasse exatamente ao estado da ultima faixa AVULSA era descartada como duplicata e a faixa do aviso
      // ficava com o estado velho (medido em 10/12/2026 - o ultimo RETORNO nao atualizou a faixa).
      PowerState bandState;

      if (notifier.takePublishedBand(bandState)) {
         lastVisualState = bandState;
         visualStateKnown = true;
      }
   }

   // Etapa 11a: exactly one boot notice per boot, sent as soon as Telegram is reachable.
   serviceBootNotice();

   // Achado F41: a recusa do principal sai DEPOIS do boot (chat livre) e ANTES da faixa/resposta
   // de comando, para a ordem no grupo ficar: aviso/boot -> recusa -> faixa.
   serviceMainRefusal();

   // Resposta de /s ou /help que nao saiu de primeira (o comando ja' foi consumido): reenvia quando o
   // chat esta' livre, ANTES da faixa, para a resposta chegar na ordem em que foi pedida.
   servicePendingReply();

   serviceVisualNotice();

   // Achado F34: a exclusao do sticker de RETORNO anterior e' ADIADA para depois do aviso (fora do
   // caminho critico). Roda com o chat livre (sem sequencia em voo e sem retry de envio pendente) e, numa
   // falha transitoria, volta so' depois de RET_DELETE_RETRY_MS - sem isso o id pendente viraria uma
   // requisicao por passo do loop. Nao usa o gate dos envios de proposito: essa limpeza nunca pode
   // atrasar /s, /reboot ou /ota.
   if (persisted.tgPhase == TG_PHASE_NONE && !telegramRetryWaiting() &&
       static_cast<int32_t>(millis() - retCleanupNextMillis) >= 0) {
      if (!notifier.serviceStickerCleanup()) {
         retCleanupNextMillis = millis() + RET_DELETE_RETRY_MS;

         Serial.printf("[%lu] TG: DEL_RET adiado falhou (transitorio); nova tentativa em %lums\n", static_cast<unsigned long>(millis()),
                       static_cast<unsigned long>(RET_DELETE_RETRY_MS));
      }
   }

   serviceStickerMaint();

   // Boot-record checkpoint every BOOT_RECORD_CHECKPOINT_MS (NVS, ~20 B per commit): it is the
   // "Rodou ..." figure of the NEXT boot notice and the boot counter of /s.
   if (static_cast<uint32_t>(now - lastBootCheckpoint) >= BOOT_RECORD_CHECKPOINT_MS) {
      lastBootCheckpoint = now;
      boot_record::checkpoint(uptimeSeconds(), ESP.getFreeHeap(), ESP.getMinFreeHeap(), static_cast<int16_t>(wifi.rssi()));
   }

   if (static_cast<uint32_t>(now - lastDiag) >= STORAGE_DIAG_MS) {
      lastDiag = now;
      printWifi("diagnostico");
      printStorage("diagnostico");
      // Telegram state (diagnostic): the persisted phase, the ids the notifier is tracking, the event
      // queue (F11: pendingRede/segundo) and the visual queue. This is what proves a sequence finished
      // (phase=none), which stickers exist and whether a FALTA+RETORNO pair is still waiting.
      //
      // Achado F36: `espelho` e' o estado da ultima faixa publicada (RAM) - e' ele que decide se a proxima
      // transicao e' novidade. "-" = nenhuma faixa publicada nesta sessao. `visualMsg` e' o id da ultima
      // faixa publicada (diagnostico: as faixas nao sao editadas nem apagadas; a coluna `faixa=` da 1.7.9
      // nao existe mais, porque nao ha' mais mensagem-ancora).
      char mirror[8];

      if (visualStateKnown) {
         snprintf(mirror, sizeof(mirror), "%d%d%d%d", lastVisualState.redeDisponivel ? 1 : 0, lastVisualState.alimentacaoRede ? 1 : 0,
                  lastVisualState.alimentacaoOffgrid ? 1 : 0, lastVisualState.alimentacaoGerador ? 1 : 0);
      } else {
         snprintf(mirror, sizeof(mirror), "-");
      }

      Serial.printf("[%lu] TG estado: fase=%s pending=%d notified=%d force=%d faseStuck=%d redePend=%d segundo=%d fallSticker=%ld "
                    "retSticker=%ld retApagar=%ld visualFila=%u (perdidos=%u) espelho=%s bootMsg=%ld visualMsg=%ld\n",
                    static_cast<unsigned long>(millis()), phaseName(persisted.tgPhase), persisted.tgPending ? 1 : 0, persisted.tgNotifiedRede ? 1 : 0,
                    persisted.tgForceNotify ? 1 : 0, tgPhaseStuck ? 1 : 0, persisted.tgPendingRede ? 1 : 0, persisted.tgPending2 ? 1 : 0,
                    static_cast<long>(persisted.lastFallStickerId), static_cast<long>(persisted.lastReturnStickerId),
                    static_cast<long>(persisted.retDeletePendingId), static_cast<unsigned>(persisted.visualQueue.count),
                    static_cast<unsigned>(persisted.visualQueue.dropped), mirror, static_cast<long>(persisted.lastBootMessageId),
                    static_cast<long>(persisted.lastVisualMessageId));
      Serial.printf("[%lu] AQUISICAO: maior intervalo entre amostras = %lums (nominal %ums, atrasos=%lu, filaPerdida=%lu, modo=%s)\n",
                    static_cast<unsigned long>(millis()), static_cast<unsigned long>(inputMaxGapMs), static_cast<unsigned>(INPUT_SAMPLE_MS),
                    static_cast<unsigned long>(inputLateSamples), static_cast<unsigned long>(inputQueueDropped),
                    inputQueue != nullptr ? "task nucleo 0" : "loop (contingencia)");
      Serial.printf("[%lu] LOOP: maior intervalo do loop = %lums (bloqueio de rede)\n", static_cast<unsigned long>(millis()),
                    static_cast<unsigned long>(maxLoopGap));

      // Stack livre MINIMA da task de aquisicao (em bytes): evidencia de que 2,5 KiB e' suficiente com
      // folga. So' existe quando a task foi criada.
      if (inputTaskHandle != nullptr) {
         Serial.printf("[%lu] AQUISICAO: stack livre (minimo) = %u B de %u B\n", static_cast<unsigned long>(millis()),
                       static_cast<unsigned>(uxTaskGetStackHighWaterMark(inputTaskHandle) * sizeof(StackType_t)),
                       static_cast<unsigned>(INPUT_TASK_STACK));
      }
   }
}
