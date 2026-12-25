#pragma once

// Deliberately NOT <Arduino.h>: types.h only declares plain data and pure helpers, so the
// same header compiles in the firmware and in the host tests (test/host). A .cpp that needs
// the Arduino API includes <Arduino.h> itself.
#include <stdint.h>
#include <string.h>

// The four monitored electrical signals (always logical/normalised values).
struct PowerState {
   bool redeDisponivel = false;
   bool alimentacaoRede = false;
   bool alimentacaoOffgrid = false;
   bool alimentacaoGerador = false;
};

// Explicit tag for a timestamp value, so epoch and millis() are never confused.
enum class TsKind : uint8_t {
   Epoch = 0,     // value = Unix epoch UTC (seconds); subsecond = ms within that second
   SessionMillis, // value = millis() of THIS session (resolvable on next NTP); subsecond = 0
   LostSession    // value = millis() of a PREVIOUS session (not resolvable); subsecond = 0
};

// A tagged instant.
//
// `value` keeps its original meaning (epoch seconds or millis), and `subsecond` adds the
// millisecond fraction of an Epoch timestamp (0..999). SessionMillis is already in
// milliseconds, so its subsecond is always 0.
//
// Why the fraction matters: the sampling period is 100 ms and a transfer of the ATS produces
// several transitions in a row. With whole-second epochs, every event of the same second got
// the SAME thingsboard ts, so the history could not tell them apart. ThingsBoard receives
// `ts = value * 1000 + subsecond` (see timestampEpochMilliseconds).
//
// The field occupies bytes that used to be padding, so sizeof(Timestamp) (and therefore the
// on-flash layouts of state.bin and pending.bin) is unchanged. Records written by an older
// firmware have garbage in those bytes; timestampEpochMilliseconds() treats any value above
// 999 as "no fraction" instead of publishing a bogus millisecond.
struct Timestamp {
   TsKind kind = TsKind::SessionMillis;
   uint16_t subsecond = 0;
   uint32_t value = 0;
};

static_assert(sizeof(Timestamp) == 8, "Timestamp layout changed");

// Epoch milliseconds as published to ThingsBoard. Never uses millis() as an epoch.
inline unsigned long long timestampEpochMilliseconds(const Timestamp &ts) {
   const uint32_t sub = (ts.subsecond <= 999) ? ts.subsecond : 0;
   return static_cast<unsigned long long>(ts.value) * 1000ULL + sub;
}

// Builds an Epoch timestamp from an instant of THIS session, relative to the NTP sync
// reference (epochAtSync was read at syncMillis). `now` must be >= syncMillis in the same
// millis() era.
inline void setEpochTimestampFromInstant(Timestamp &ts, uint32_t epochAtSync, uint32_t syncMillis, uint32_t instantMillis) {
   const uint32_t elapsedMs = instantMillis - syncMillis;

   ts.kind = TsKind::Epoch;
   ts.value = epochAtSync + (elapsedMs / 1000UL);
   ts.subsecond = static_cast<uint16_t>(elapsedMs % 1000UL);
}

// Resolves a SessionMillis timestamp against the NTP sync reference, in place.
//
// The reference instant is treated as epochAtSync * 1000 ms. The fraction is derived from the
// elapsed millis, so an event keeps its position INSIDE the second instead of being rounded to
// the confirmation instant. Returns false when the timestamp is not SessionMillis or claims to
// be in the future relative to the sync instant (which cannot happen for a valid session).
inline bool resolveSessionTimestamp(Timestamp &ts, uint32_t epochAtSync, uint32_t syncMillis) {
   if (ts.kind != TsKind::SessionMillis) {
      return false;
   }

   if (ts.value > syncMillis) {
      return false;
   }

   const uint32_t elapsedMs = syncMillis - ts.value;
   const uint32_t wholeSeconds = elapsedMs / 1000UL;
   const uint32_t remainderMs = elapsedMs % 1000UL;

   ts.kind = TsKind::Epoch;

   if (remainderMs == 0) {
      ts.value = epochAtSync - wholeSeconds;
      ts.subsecond = 0;
   } else {
      ts.value = epochAtSync - wholeSeconds - 1UL;
      ts.subsecond = static_cast<uint16_t>(1000UL - remainderMs);
   }

   return true;
}

struct AliveRecord {
   Timestamp timestamp{};
   bool redeDisponivel = false;
};

// Telegram recovery phases (persisted so an operation can be resumed after reboot).
enum TgPhase : uint8_t {
   TG_PHASE_NONE = 0,
   TG_PHASE_DEL_OLD,
   TG_PHASE_SEND_FALL,
   TG_PHASE_TEXT_FALL,
   TG_PHASE_SEND_RET,
   TG_PHASE_TEXT_RET
};

// Boot reason marker. The ESP8266 reports an OTA-triggered reboot as a generic software
// restart, so an update in progress is marked here before ESPhttpUpdate starts; the next
// boot then reports the OTA reason and clears the marker.
enum BootReason : uint8_t {
   BOOT_REASON_NONE = 0,
   BOOT_REASON_OTA
};

// FIFO of confirmed electrical transitions awaiting a Telegram band (the four LEDs).
//
// Retrocesso de 11/12/2026 (docs/ETAPA13_CHECKLIST.md secao 20): cada transicao confirmada publica uma
// MENSAGEM PROPRIA com a faixa (uma edicao nao notifica o grupo) e as faixas anteriores ficam no chat. A
// fila continua sendo PERSISTIDA e o seu conteudo continua sendo o snapshot do instante da transicao (o
// historico cronologico), mas a faixa publicada e' composta com o estado ATUAL no momento do envio: quando
// varias transicoes chegam juntas (o ATS comutando), a fila e' limpa depois de publicar e o operador ve o
// estado final, nunca um estado intermediario que ja' passou.
//
// Pure data plus inline helpers, so the same code runs on the target and in the host tests.
constexpr uint8_t VISUAL_QUEUE_CAP = 8;

struct VisualQueue {
   PowerState items[VISUAL_QUEUE_CAP]{};
   uint8_t head = 0;     // index of the oldest item
   uint8_t count = 0;    // number of valid items
   uint16_t dropped = 0; // diagnostic: snapshots coalesced away on overflow (never silent)

   void clear() {
      head = 0;
      count = 0;
      dropped = 0;
   }

   bool empty() const { return count == 0; }

   const PowerState *front() const { return (count == 0) ? nullptr : &items[head]; }

   // Appends one snapshot. On overflow the OLDEST snapshot is coalesced away and false is
   // returned so the caller can log it.
   bool push(const PowerState &s) {
      bool ok = true;

      if (count == VISUAL_QUEUE_CAP) {
         pop();
         ++dropped;
         ok = false;
      }

      items[(head + count) % VISUAL_QUEUE_CAP] = s;
      ++count;
      return ok;
   }

   // Inserts one BACK-DATED snapshot at the FRONT, so the chronological order this queue promises is
   // kept when a snapshot is captured at an instant that PRECEDES the ones already queued. That is the
   // FALTA case: its snapshot is taken at the fall instant but only confirmed after the grace window
   // (REDE_FAIL_GRACE_MS), by which time later transitions are already queued. Appending it would
   // invert the order and leave the chat's LAST line showing the fall state instead of the current one
   // (measured 09/12/2026: the last line said alim_rede=1 while only the offgrid LED was on).
   //
   // When the queue is already at capacity the snapshot is REFUSED (false, counted in `dropped`): the
   // CURRENT state, which is the tail, is the one that must never be sacrificed.
   bool pushFront(const PowerState &s) {
      if (count == VISUAL_QUEUE_CAP) {
         ++dropped;
         return false;
      }

      head = static_cast<uint8_t>((head + VISUAL_QUEUE_CAP - 1) % VISUAL_QUEUE_CAP);
      items[head] = s;
      ++count;
      return true;
   }

   void pop() {
      if (count == 0) {
         return;
      }

      head = static_cast<uint8_t>((head + 1) % VISUAL_QUEUE_CAP);
      --count;
   }

   // Estado MAIS NOVO da fila (o fim). A faixa de estado e' um espelho da linha dos LEDs (achado F35): ela
   // e' uma linha so' que sera' reescrita, portanto publicar os estados intermediarios de uma rajada
   // gastaria requisicoes sem mudar o que o operador ve no fim. nullptr com a fila vazia.
   const PowerState *back() const {
      return (count == 0) ? nullptr : &items[(head + count - 1) % VISUAL_QUEUE_CAP];
   }
};

// Sticker maintenance (FALTA / RETORNO): after STICKER_DELETE_START_S the sticker is deleted and,
// once it is gone, the ORIGINAL text message is simplified with editMessageText. The association
// sticker <-> text <-> event instant <-> substitute text is kept together so it can never drift.
constexpr uint8_t STICKER_SHORT_TEXT_MAX = 44; // "🕯️Energia caiu em dd/mm/yyyy hh:mm" + NUL

struct StickerEvent {
   int32_t stickerId = 0;         // sticker message_id (0 = none / already resolved)
   int32_t textId = 0;            // associated text message_id (0 = not known yet)
   uint32_t sentEpoch = 0;        // API-confirmed send instant (Unix seconds; 0 = unknown)
   uint32_t nextAttemptEpoch = 0; // earliest next attempt (Unix seconds; 0 = no gate)
   uint8_t state = 0;             // StickerMaintState (see sticker_maint.h)
   char shortText[STICKER_SHORT_TEXT_MAX] = {0}; // substitute text preserved verbatim
};

// FIFO de sticker events whose sticker was already deleted (by the maintenance or by DEL_OLD at a
// new FALTA) but whose text still has to be simplified. Persisted so a pending edit survives a
// reboot and the association is never lost when a current slot is reused by a newer event.
constexpr uint8_t STICKER_EDIT_QUEUE_CAP = 6;

// Texto simplificado COM a duracao da queda, ex.: "💡Energia voltou em 09/12/2026 10:08, após
// 3d 20h 36m 59s". Nao cabe nos 44 B de StickerEvent::shortText, e AUMENTAR aquele array deslocaria
// todo o layout persistido depois dele (returnMaint, editQueue, otaAssetUrl, fila de avisos F11): o
// state.bin de um firmware anterior deixaria de ser um prefixo exato. Por isso o texto longo vive num
// armazenamento proprio, APENSADO no fim de PersistedState e indexado pelo textId da mensagem, que e'
// unico. O job de edicao (StickerEvent) continua sendo a associacao sticker <-> texto, e o shortText
// antigo fica como FALLBACK quando a entrada nao existe (overflow ou state.bin de firmware anterior).
constexpr uint8_t STICKER_LONG_TEXT_MAX = 72; // cabe "💡... 49d 23h 59m 59s" + NUL
constexpr uint8_t STICKER_LONG_TEXT_CAP = STICKER_EDIT_QUEUE_CAP;

struct StickerLongText {
   int32_t textId = 0;                        // message_id do texto que sera simplificado
   char text[STICKER_LONG_TEXT_MAX] = {0};    // substituto preservado verbatim
};

struct StickerLongTextStore {
   StickerLongText items[STICKER_LONG_TEXT_CAP]{};
   uint8_t count = 0;
   uint16_t dropped = 0; // diagnostic: textos descartados no overflow (nunca silencioso)

   void clear() {
      for (uint8_t i = 0; i < STICKER_LONG_TEXT_CAP; ++i) {
         items[i] = StickerLongText{};
      }

      count = 0;
      dropped = 0;
   }

   // Copia truncando em dstSize-1 e sempre terminando em NUL (types.h nao inclui <stdio.h>).
   static void copyText(char *dst, size_t dstSize, const char *src) {
      if (dstSize == 0) {
         return;
      }

      size_t i = 0;

      for (; (i + 1) < dstSize && src[i] != '\0'; ++i) {
         dst[i] = src[i];
      }

      dst[i] = '\0';
   }

   // Texto guardado para `textId`, ou nullptr quando nao ha (o chamador usa o shortText do job).
   const char *find(int32_t textId) const {
      if (textId <= 0) {
         return nullptr;
      }

      for (uint8_t i = 0; i < count; ++i) {
         if (items[i].textId == textId) {
            return items[i].text;
         }
      }

      return nullptr;
   }

   // Guarda (ou substitui) o texto de `textId`. No overflow o MAIS ANTIGO sai e false e' devolvido,
   // para o chamador registrar no Serial.
   bool put(int32_t textId, const char *text) {
      if (textId <= 0) {
         return true;
      }

      for (uint8_t i = 0; i < count; ++i) {
         if (items[i].textId == textId) {
            copyText(items[i].text, sizeof(items[i].text), text);
            return true;
         }
      }

      bool ok = true;

      if (count == STICKER_LONG_TEXT_CAP) {
         for (uint8_t i = 1; i < count; ++i) {
            items[i - 1] = items[i];
         }

         --count;
         ++dropped;
         ok = false;
      }

      items[count].textId = textId;
      copyText(items[count].text, sizeof(items[count].text), text);
      ++count;
      return ok;
   }

   // Remove a entrada de `textId` (a edicao ja foi resolvida).
   void remove(int32_t textId) {
      for (uint8_t i = 0; i < count; ++i) {
         if (items[i].textId != textId) {
            continue;
         }

         for (uint8_t j = static_cast<uint8_t>(i + 1); j < count; ++j) {
            items[j - 1] = items[j];
         }

         --count;
         items[count] = StickerLongText{};
         return;
      }
   }
};


struct StickerEditQueue {
   StickerEvent items[STICKER_EDIT_QUEUE_CAP]{};
   uint8_t head = 0;     // index of the oldest item
   uint8_t count = 0;    // number of valid items
   uint16_t dropped = 0; // diagnostic: jobs coalesced away on overflow (never silent)

   void clear() {
      head = 0;
      count = 0;
      dropped = 0;
   }

   bool empty() const { return count == 0; }

   StickerEvent *front() { return (count == 0) ? nullptr : &items[head]; }

   // Appends one job. On overflow the OLDEST is coalesced away and false is returned (logged).
   bool push(const StickerEvent &e) {
      bool ok = true;

      if (count == STICKER_EDIT_QUEUE_CAP) {
         pop();
         ++dropped;
         ok = false;
      }

      items[(head + count) % STICKER_EDIT_QUEUE_CAP] = e;
      ++count;
      return ok;
   }

   void pop() {
      if (count == 0) {
         return;
      }

      head = static_cast<uint8_t>((head + 1) % STICKER_EDIT_QUEUE_CAP);
      --count;
   }
};

// Maximum length (including the terminating NUL) of the STABLE asset API endpoint URL persisted so
// the OTA boot can download without re-querying the release. The live URL is ~76 chars; 128 leaves a
// safe margin for a longer owner/repo.
constexpr size_t OTA_ASSET_URL_MAX = 128;

// LEGADO (firmware <= 1.7.9, achados F35/F36) - mantido apenas para o layout persistido nao mudar.
//
// Entre a 1.7.8 e a 1.7.9 a faixa de estado era publicada como EDICAO de uma "mensagem-ancora"
// (normalmente o texto do aviso), e `visualCarrierKind`/`visualCarrierBase` diziam o que reescrever nela.
// Desde o retrocesso de 11/12/2026 a faixa e' uma MENSAGEM NOVA por transicao (uma edicao nao notifica o
// grupo), portanto nao ha' nada a reescrever: os dois campos NAO sao mais lidos nem gravados. Eles
// continuam no struct porque remover bytes do FIM mudaria `sizeof(PersistedState)` e um state.bin de 1.7.9
// (1636 B) deixaria de ser reconhecido - o aparelho perderia o estado ao atualizar.
enum VisualCarrierKind : uint8_t {
   VISUAL_CARRIER_NONE = 0,       // legado: nenhuma mensagem carregava a faixa
   VISUAL_CARRIER_STANDALONE = 1, // legado: mensagem so' com a faixa
   VISUAL_CARRIER_ALERT = 2       // legado: texto de um aviso (FALTA/RETORNO ou de boot) com a faixa no fim
};

// Texto-base da mensagem-ancora (sem a faixa). O aviso usa um buffer de 360 B em
// TelegramNotifier::buildMessage(); 384 B deixam margem sem crescer o state.bin alem do necessario.
constexpr size_t VISUAL_CARRIER_BASE_MAX = 384;

struct PersistedState {
   bool validReliable = false;
   PowerState power{};
   AliveRecord alive{};

   int32_t lastFallStickerId = 0;
   int32_t lastReturnStickerId = 0;

   bool tgNotifiedRede = false;
   bool tgPending = false;
   // Set by reboot reconstruction (case C). The reboot rule has priority over
   // plain coalescing, so a coincidental tgNotifiedRede must not suppress it.
   bool tgForceNotify = false;
   Timestamp tgTimestamp{};
   uint8_t tgPhase = TG_PHASE_NONE;
   uint8_t tgAdjectiveIndex = 0;
   uint8_t tgVerbIndex = 0;

   // redeDisponivel failure grace window. While active, a 1 -> 0 fall has been
   // observed but the FALTA is not confirmed yet. Persisted so a reboot does not
   // lose the window. redeFailStarted keeps the ORIGINAL fall instant, which is
   // the timestamp of the eventual FALTA event.
   bool redeFailGraceActive = false;
   Timestamp redeFailStarted{};

   uint32_t tbLogHead = 0;
   uint16_t tbGapCount = 0;

   // Last Telegram update_id + 1 that was already processed. Persisted only when a
   // received command can reboot the device before the next getUpdates(), so the same
   // /reboot or /ota is not delivered and executed again after the reset.
   //
   // LEGADO desde a 2.1.3 (achado F38): o offset em vigor passou a ser tgUpdateOffset64,
   // apendado no fim do struct. Este campo continua existindo (remover mudaria o offset de
   // todos os campos seguintes e invalidaria os state.bin atuais); ele so' serve de ponte de
   // migracao para uma imagem gravada por firmware anterior (StateMigration::adopt) e nao e'
   // mais escrito pelo caminho normal.
   int32_t tgUpdateOffset = 0;

   // Marks the next boot as caused by an OTA update instead of a generic reset.
   BootReason pendingBootReason = BOOT_REASON_NONE;

   // Set by /ota together with the restart request: the update itself runs after the next
   // boot, before Telegram and ThingsBoard exist (cleanest heap). It is consumed before the
   // attempt, so a failed download, a power cut or a watchdog reset cannot retry it
   // automatically on the following boot.
   bool otaRequested = false;

   // Faixa de estado no chat (os quatro LEDs). Desde o retrocesso de 11/12/2026 cada transicao publica uma
   // MENSAGEM NOVA com a faixa e as anteriores ficam no chat como historico, portanto:
   //   - lastVisualMessageId = id da ULTIMA faixa publicada (diagnostico; nenhuma faixa e' editada nem
   //     apagada por causa dele);
   //   - visualDeletePendingId = LEGADO: na 1.7.9 era a faixa anterior aguardando exclusao. Virou
   //     desnecessario (as faixas ficam no chat) e e' descartado no boot com log explicito.
   // Appended at the END so the offsets of the existing fields are unchanged.
   int32_t lastVisualMessageId = 0;
   int32_t visualDeletePendingId = 0;

   // Reboot notice retention (Model B, the same scheme as the visual message). Exactly one
   // reboot notice is kept in Telegram: lastBootMessageId is the current one and
   // bootDeletePendingId is a previous one whose deletion Telegram has not confirmed yet
   // (retried until it succeeds). Appended at the END so the existing offsets are unchanged.
   int32_t lastBootMessageId = 0;
   int32_t bootDeletePendingId = 0;

   // --- Appended by firmware 1.6.0 (size-aware migration in state_store.cpp) ---
   //
   // Visual snapshot queue: confirmed electrical transitions waiting for a Telegram line. Every
   // confirmed transition is queued (captured at the transition instant) and sent in
   // chronological order once no FALTA/RETORNO sequence is in flight. Persisted so a reboot never
   // loses a confirmed transition. Appended at the END to keep every earlier field offset.
   VisualQueue visualQueue{};

   // --- Appended by firmware 1.6.1 (sticker maintenance: delete at 36 h, simplify the text) ---
   //
   // One current slot per direction (FALTA / RETORNO), independent of each other, plus a FIFO of
   // orphaned edits (a sticker already deleted by DEL_OLD while its text still owes the
   // simplification). Appended at the END to keep every earlier field offset.
   StickerEvent fallMaint{};
   StickerEvent returnMaint{};
   StickerEditQueue editQueue{};

   // --- Appended by firmware 1.6.3 (/ota via the GitHub asset API endpoint) ---
   //
   // STABLE asset API URL ("https://api.github.com/.../releases/assets/<id>") resolved from
   // /releases/latest by /ota, so the OTA boot downloads from that endpoint (small headers, a single
   // 302 to the CDN) instead of the github.com redirect chain (which carries a ~4 KB
   // Content-Security-Policy). It is NEVER the temporary signed CDN URL. Appended at the END to keep
   // every earlier field offset; a legacy image leaves it empty and the OTA boot aborts explicitly
   // (it never falls back to the previous download URL).
   char otaAssetUrl[OTA_ASSET_URL_MAX] = {0};

   // --- Appended by firmware 1.7.4 (fila de avisos FALTA/RETORNO, achado F11) ---
   //
   // O evento pendente agora carrega a propria DIRECAO (tgPendingRede), porque o estado atual pode ja
   // ter mudado quando a rede volta, e um segundo evento e' preservado para que uma FALTA e o RETORNO
   // que aconteceu durante a mesma indisponibilidade nao se cancelem (logica pura em
   // include/tg_event_queue.h). Appended at the END to keep every earlier field offset: a state.bin de
   // 1.7.3 e' um prefixo exato deste layout (tgPendingRede/tgPending2 herdam false, que e' o caso
   // normal de uma FALTA pendente).
   bool tgPendingRede = false;
   bool tgPending2 = false;
   bool tgPending2Rede = false;
   Timestamp tgPending2Ts{};

   // --- Appended by firmware 1.7.5 (duracao da queda nos avisos) ---
   //
   // Instante da ultima FALTA confirmada: e' o inicio da janela cuja duracao o RETORNO publica
   // ("Queda: 3d 20h 36m 59s"). Fica aqui, e nao em redeFailStarted, porque aquele campo e' da
   // logica da carencia e e' sobrescrito por qualquer queda detectada (inclusive a transitoria).
   // Um RETORNO reconstruido no boot (o tempo desligado nao e' observavel) usa este mesmo instante:
   // a duracao termina no instante do boot, que e' o que a mensagem ja publica como "voltou em".
   Timestamp lastFallTs{};

   // Texto simplificado COM a duracao (nao cabe em StickerEvent::shortText - ver o comentario do
   // StickerLongTextStore). Indexado pelo textId da mensagem.
   StickerLongTextStore longTexts{};

   // --- Appended by firmware 1.7.8 (achado F34: limpeza fora do caminho critico) ---
   //
   // Sticker de RETORNO da queda ANTERIOR cuja exclusao foi ADIADA. Apagar esse sticker nao e' necessario
   // para o aviso da FALTA nova chegar ao chat, e no ensaio de 09/12/2026 19:31 essa exclusao foi o maior
   // bloqueio entre a confirmacao da queda (59,9 s) e o "FALTOU LUZ!" (76,3 s): `DEL_RET` gastou 12,3 s
   // (NO_DATA_TIMEOUT de 6,6 s + espera de 3 s + nova tentativa de 2,7 s). O id fica aqui ate' o chat
   // ficar livre no fim da sequencia (TelegramNotifier::serviceStickerCleanup). Appended at the END to
   // keep every earlier field offset: o state.bin de 1.7.7 (1244 B) e' um prefixo exato deste layout.
   int32_t retDeletePendingId = 0;

   // --- Apendado pela 1.7.9 (achados F35/F36) e LEGADO desde 11/12/2026 ---
   //
   // Na 1.7.9 a faixa dos LEDs era o ULTIMO trecho da mensagem-ancora e estes dois campos diziam como
   // reedita-la (`visualCarrierBase` = o texto SEM a faixa). Com a faixa publicada como mensagem propria por
   // transicao eles nao sao mais lidos nem gravados; continuam aqui apenas para o state.bin de 1636 B
   // continuar sendo reconhecido (ver o comentario de VisualCarrierKind).
   uint8_t visualCarrierKind = 0; // VisualCarrierKind (legado)
   char visualCarrierBase[VISUAL_CARRIER_BASE_MAX] = {0}; // legado

   // --- Apendado pela 1.8.0 (rodada final, /s com a duracao do estado atual) ---
   //
   // Instante da ultima mudanca CONFIRMADA do estado composto (o mesmo carimbo do registro de historico).
   // O /s publica "Estado inalterado por <duracao>" a partir dele. `value == 0` e' a sentinela de
   // "desconhecido" (campo nunca preenchido, reset de ambiente ou baseline sem referencia): nesse caso a
   // linha diz que a duracao e' desconhecida em vez de inventar um instante. Um Epoch SOBREVIVE ao reboot
   // (a duracao continua valendo); um SessionMillis de sessao anterior e' rebaixado em session_lifecycle.h.
   // Appended at the END to keep every earlier field offset: o state.bin de 1636 B (1.7.9/1.8.0) e' um
   // prefixo exato deste layout.
   Timestamp powerSince{};

   // --- Appended by firmware 2.1.3 (achado F38: loop de replay do getUpdates) ---
   //
   // O offset do Telegram passou a ser int64_t: um update_id acima de INT32_MAX era ignorado
   // pelo avanco e o mesmo lote (/s + /ota) voltava a cada poll para sempre (22/12/2026).
   // Appended at the END to keep every earlier field offset: um state.bin de 2.1.2 (1644 B) e'
   // um prefixo exato deste layout (StateMigration::adopt faz a ponte a partir do legado int32).
   int64_t tgUpdateOffset64 = 0;

   // --- Appended by firmware 2.1.6 (achado F40: snapshot de estado de cada evento) ---
   //
   // A faixa de LEDs DENTRO do aviso FALTA/RETORNO passou a mostrar o estado do EVENTO
   // (congelado na confirmacao: fim da carencia para a FALTA, instante da transicao para o
   // RETORNO), e nao mais o estado do instante do envio. Medido em 25/12/2026 12:28: a rede
   // voltou entre a confirmacao da queda e o envio do texto, e o "FALTOU LUZ!" saiu com a
   // faixa verde/azul da rede ja' restaurada. O par (PowerState + validade) viaja junto de
   // tgPendingRede/tgTimestamp nas DUAS posicoes da fila (achado F11), para sobreviver ao
   // reboot entre o sticker e o texto. Uma imagem anterior a 2.1.6 (inclusive a de 1656 B)
   // nao tem os campos: nascem invalidos e o notificador cai para o estado atual.
   bool tgPendingPowerValid = false;
   PowerState tgPendingPower{};
   bool tgPending2PowerValid = false;
   PowerState tgPending2Power{};

   // --- Achado F41 (2.2.0: dono do aviso de boot anterior) ---
   //
   // Desde o F41 o aviso de boot pode morar no chat ADMIN (comandos/boot) enquanto os avisos de
   // FALTA/RETORNO moram no principal. O message_id sozinho nao diz em que chat a mensagem esta',
   // e apagar no chat errado por colisao numerica apagaria a mensagem errada: este campo regista
   // ONDE o lastBootMessageId/bootDeletePendingId atuais foram publicados (false = principal).
   // Ocupa o byte de padding que ja' existia apos tgPending2Power: sizeof(PersistedState) continua
   // 1672 B, logo 1672 NAO entra em kLegacySizes (ver state_store.h). Uma imagem de 2.1.6 tem esse
   // byte a zero (o firmware gravava o struct inteiro inicializado) e le-se false = principal,
   // a verdade historica (o chat unico era o principal).
   // Ao trocar de chat, o aviso antigo fica como historico no chat anterior (nunca se apaga nele)
   // e a retencao Model B recomeca no chat novo.
   bool tgLastBootInAdmin = false;
};

// Reason of a boot/reboot. The CODE is the STABLE value published (as a NUMBER) to ThingsBoard
// and persisted in PendingRecord. The single table below maps the code to a human description
// in Portuguese, used by the Telegram boot notice, the Serial diagnostics and any future text.
// The set mirrors exactly what the firmware already reports: the persisted OTA marker plus
// every reason ESP.getResetReason() can return. REBOOT_REASON_NONE (0) means the record is an
// ordinary state transition and is never published.
//
//  1  Power On               "Energização (power-on)"
//  2  Hardware Watchdog      "Watchdog de hardware"
//  3  Exception              "Exceção"
//  4  Software Watchdog      "Watchdog de software"
//  5  Software/System reset  "Reinício por software"
//  6  Deep-Sleep Wake        "Despertar de deep sleep"
//  7  External System        "Reset externo"
//  8  Unknown                "Desconhecido"
//  9  OTA                    "Atualização (OTA)"
enum RebootReason : uint8_t {
   REBOOT_REASON_NONE = 0,
   REBOOT_REASON_POWER_ON = 1,
   REBOOT_REASON_HARDWARE_WATCHDOG = 2,
   REBOOT_REASON_EXCEPTION = 3,
   REBOOT_REASON_SOFTWARE_WATCHDOG = 4,
   REBOOT_REASON_SOFTWARE_RESTART = 5,
   REBOOT_REASON_DEEP_SLEEP = 6,
   REBOOT_REASON_EXTERNAL_SYSTEM = 7,
   REBOOT_REASON_UNKNOWN = 8,
   REBOOT_REASON_OTA = 9
};

// Single source of the human-readable reason (Portuguese). Nothing else may hard-code a
// reboot description: Telegram, Serial and any future text all use this table.
inline const char *rebootReasonDescription(uint8_t code) {
   switch (code) {
      case REBOOT_REASON_NONE:
         return "";
      case REBOOT_REASON_POWER_ON:
         return "Energização";
      case REBOOT_REASON_HARDWARE_WATCHDOG:
         return "Watchdog de hardware";
      case REBOOT_REASON_EXCEPTION:
         return "Exceção de software";
      case REBOOT_REASON_SOFTWARE_WATCHDOG:
         return "Watchdog de software";
      case REBOOT_REASON_SOFTWARE_RESTART:
         return "Reinício (/reboot)";
      case REBOOT_REASON_DEEP_SLEEP:
         return "Retorno de deep sleep";
      case REBOOT_REASON_EXTERNAL_SYSTEM:
         return "Reset externo";
      case REBOOT_REASON_OTA:
         return "Atualização OTA (/ota)";
      case REBOOT_REASON_UNKNOWN:
      default:
         return "Desconhecido";
   }
}

// Maps the platform reset reason (the exact string ESP.getResetReason() returns) plus the persisted
// OTA marker to the stable RebootReason code. The OTA marker WINS over every reset-reason string: an
// ESP8266 OTA flash reboots as a generic "Software/System restart" (the very same string a /reboot
// produces), so the marker is the only way to tell an update from a /reboot. Pure: covered by the
// host tests.
inline uint8_t classifyBootReason(bool otaMarker, const char *resetReason) {
   if (otaMarker) {
      return REBOOT_REASON_OTA;
   }

   if (resetReason == nullptr) {
      return REBOOT_REASON_UNKNOWN;
   }

   if (strcmp(resetReason, "Power On") == 0) {
      return REBOOT_REASON_POWER_ON;
   }

   if (strcmp(resetReason, "Hardware Watchdog") == 0) {
      return REBOOT_REASON_HARDWARE_WATCHDOG;
   }

   if (strcmp(resetReason, "Exception") == 0) {
      return REBOOT_REASON_EXCEPTION;
   }

   if (strcmp(resetReason, "Software Watchdog") == 0) {
      return REBOOT_REASON_SOFTWARE_WATCHDOG;
   }

   if (strcmp(resetReason, "Software/System restart") == 0) {
      return REBOOT_REASON_SOFTWARE_RESTART;
   }

   if (strcmp(resetReason, "Deep-Sleep Wake") == 0) {
      return REBOOT_REASON_DEEP_SLEEP;
   }

   if (strcmp(resetReason, "External System") == 0) {
      return REBOOT_REASON_EXTERNAL_SYSTEM;
   }

   return REBOOT_REASON_UNKNOWN;
}

// A ThingsBoard history record: a snapshot associated with a detected change.
struct PendingRecord {
   Timestamp timestamp{};
   PowerState power{};
   // 0 = ordinary snapshot (a state transition, no reboot). Otherwise the RebootReason code of
   // the mandatory boot snapshot. Appended LAST so the first 12 bytes keep the original layout:
   // an ordinary transition is published exactly as before, and a boot snapshot only adds the
   // (numeric) "reboot_reason" key to the same payload.
   uint8_t rebootReason = REBOOT_REASON_NONE;
};

// Guard against an accidental future change of the on-flash record layout.
// Expected: Timestamp 8 + PowerState 4 + rebootReason 1 (+3 padding) = 16 bytes.
static_assert(sizeof(PendingRecord) == 16, "PendingRecord size changed");

inline bool samePowerState(const PowerState &a, const PowerState &b) {
   return a.redeDisponivel == b.redeDisponivel && a.alimentacaoRede == b.alimentacaoRede && a.alimentacaoOffgrid == b.alimentacaoOffgrid &&
          a.alimentacaoGerador == b.alimentacaoGerador;
}

// True when the composite cannot be a healthy steady state of the installation:
//  - the load is fed by the grid while the grid is unavailable (backfeed), or
//  - the load is fed by the grid and by the offgrid source at the same time.
//
// This is DIAGNOSTIC ONLY. The firmware never changes, drops or postpones a state because of
// it: a contradiction that survives the debounce of all four channels is a real measurement
// (auxiliary contact skew, contactor fault or wiring fault) and must be visible. The Serial
// warning exists so such an event can be told apart from a history artifact.
inline bool powerStateContradictory(const PowerState &s) {
   return (s.alimentacaoRede && !s.redeDisponivel) || (s.alimentacaoRede && s.alimentacaoOffgrid);
}
