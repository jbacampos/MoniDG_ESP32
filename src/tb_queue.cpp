#include "tb_queue.h"

#include <LittleFS.h>

#include "config.h"
#include "fs_scratch.h"
#include "tb_copy_budget.h"
#include "time_source.h"

namespace {
// pending.bin is tagged with this 4-byte magic so a legacy file (12-byte records, written
// before the reboot reason existed) can be told apart from the current 16-byte format
// unambiguously and upgraded in place, instead of being misread as garbage.
//
// RDG2 (1.5.0) only redefines two bytes that used to be padding: Timestamp gained a millisecond
// fraction (subsecond) at offset 2, so sizeof(PendingRecord) and every other offset are
// unchanged. RDG1 files therefore still parse, but those two bytes hold uninitialised padding;
// begin() rewrites them once as 0 so an old record can never claim a bogus millisecond.
constexpr uint32_t PENDING_MAGIC = 0x52444732u;    // "RDG2" as stored
constexpr uint32_t PENDING_MAGIC_V1 = 0x52444731u; // "RDG1" (1.4.0 and older)
constexpr size_t PENDING_HEADER_BYTES = sizeof(PENDING_MAGIC);

enum class PendingFormat : uint8_t { Unknown, V1, Current };

uint32_t completeCount(size_t fileSize) {
   if (fileSize < PENDING_HEADER_BYTES) {
      return 0;
   }

   return static_cast<uint32_t>((fileSize - PENDING_HEADER_BYTES) / sizeof(PendingRecord));
}

// Reads the 4-byte header of an open file positioned at its start, leaving the position just
// after it. Unknown covers both a legacy file (no header at all) and a file truncated below a
// whole header.
PendingFormat readFormat(File &file) {
   uint32_t magic = 0;

   if (file.read(reinterpret_cast<uint8_t *>(&magic), sizeof(magic)) != sizeof(magic)) {
      return PendingFormat::Unknown;
   }

   if (magic == PENDING_MAGIC) {
      return PendingFormat::Current;
   }

   if (magic == PENDING_MAGIC_V1) {
      return PendingFormat::V1;
   }

   return PendingFormat::Unknown;
}

bool readMagic(File &file) {
   return readFormat(file) != PendingFormat::Unknown;
}

// Creates an empty queue file that already carries the format header. An absent file and a
// header-only file mean exactly the same thing to every other method (0 records), so this keeps the
// header write out of the first append path.
bool createWithHeader() {
   File file = LittleFS.open(PENDING_FILE, "w");

   if (!file) {
      return false;
   }

   const size_t header = file.write(reinterpret_cast<const uint8_t *>(&PENDING_MAGIC), sizeof(PENDING_MAGIC));
   file.flush();
   file.close();

   return header == sizeof(PENDING_MAGIC);
}

// A record read from a RDG1/legacy file may carry garbage in the bytes that are now `subsecond`.
void sanitizeSubsecond(PendingRecord &record) {
   if (record.timestamp.subsecond > 999) {
      record.timestamp.subsecond = 0;
   }
}
} // namespace

uint32_t TbQueue::count() const {
   File file = LittleFS.open(PENDING_FILE, "r");

   if (!file) {
      return 0;
   }

   if (!readMagic(file)) {
      // Not the current format: never count a legacy/garbage file as valid records. begin()
      // is the place that upgrades a legacy file, so this only happens if it did not run.
      file.close();
      return 0;
   }

   const uint32_t records = completeCount(file.size());
   file.close();
   return records;
}

bool TbQueue::begin() {
   // Never leave an orphan temp file behind, and never emit a VFS E-level line: removeScratchFile()
   // creates the file silently before removing it (remove() of an absent path logs, and exists()
   // logs too because it opens for reading).
   removeScratchFile(LittleFS, PENDING_TMP);

   File file = LittleFS.open(PENDING_FILE, "r");

   if (!file) {
      // Fresh board: the queue is created now, with its header. A failure here (no room) is
      // reported to the caller instead of leaving history silently unavailable.
      return createWithHeader();
   }

   const size_t size = file.size();

   if (size < PENDING_HEADER_BYTES) {
      // Empty or truncated below a whole header: nothing usable can be held, so it is replaced by
      // an empty queue (same thing every other method sees, and the header is established here).
      file.close();
      LittleFS.remove(PENDING_FILE);
      return createWithHeader();
   }

   const PendingFormat format = readFormat(file);

   if (format == PendingFormat::Unknown) {
      // Legacy layout (no header): upgrade it, preserving every complete record.
      file.close();
      return migrateLegacyFormat();
   }

   const bool needsUpgrade = (format == PendingFormat::V1);

   file.close();

   if (!needsUpgrade && ((size - PENDING_HEADER_BYTES) % sizeof(PendingRecord)) == 0) {
      return true;
   }

   if (!needsUpgrade) {
      // Drop the partial trailing record left by a power loss mid-append.
      Serial.println("pending.bin: cauda parcial reparada.");
   }

   return transformRecords(Transform::Sanitize, nullptr, 0);
}

bool TbQueue::migrateLegacyFormat() {
   // The legacy layout was exactly Timestamp + PowerState = 12 bytes, with no header.
   struct LegacyRecord {
      Timestamp timestamp{};
      PowerState power{};
   };

   static_assert(sizeof(LegacyRecord) == 12, "legacy record size changed");

   File src = LittleFS.open(PENDING_FILE, "r");

   if (!src) {
      return false;
   }

   // O temporario e' gravado AO LADO do original: sem espaco para as DUAS copias a escrita falharia no
   // meio do caminho e a promocao substituiria o historico por um arquivo truncado. O tamanho da copia e'
   // o do arquivo convertido (12 B -> 16 B por registro), nao o do original.
   const size_t sourceBytes = static_cast<size_t>(src.size());
   const size_t legacyRecords = sourceBytes / sizeof(LegacyRecord);
   const size_t copyBytes = PENDING_HEADER_BYTES + legacyRecords * sizeof(PendingRecord);

   if (!tb_copy_budget::fits(LittleFS.totalBytes(), LittleFS.usedBytes(), copyBytes)) {
      src.close();
      Serial.printf("AVISO: migracao de pending.bin adiada (sem espaco para a copia de %u B); original preservado.\n",
                    static_cast<unsigned>(copyBytes));
      return false;
   }

   File dst = LittleFS.open(PENDING_TMP, "w");

   if (!dst) {
      src.close();
      return false;
   }

   const size_t headerWritten = dst.write(reinterpret_cast<const uint8_t *>(&PENDING_MAGIC), sizeof(PENDING_MAGIC));
   size_t written = headerWritten;
   bool shortWrite = (headerWritten != sizeof(PENDING_MAGIC));

   LegacyRecord legacy;
   PendingRecord record;

   while (!shortWrite && src.read(reinterpret_cast<uint8_t *>(&legacy), sizeof(LegacyRecord)) == sizeof(LegacyRecord)) {
      record.timestamp = legacy.timestamp;
      record.timestamp.subsecond = 0; // those bytes were padding in the legacy layout
      record.power = legacy.power;
      record.rebootReason = REBOOT_REASON_NONE; // transitions carry no reboot reason

      const size_t put = dst.write(reinterpret_cast<const uint8_t *>(&record), sizeof(PendingRecord));

      if (put != sizeof(PendingRecord)) {
         shortWrite = true;
         break;
      }

      written += put;
   }

   dst.flush();
   const size_t tmpBytes = static_cast<size_t>(dst.size());
   dst.close();
   src.close();

   // A copia so' e' promovida quando TODO byte chegou ao temporario. Uma escrita curta (particao cheia,
   // I/O) mantem o pending.bin original intacto e a migracao e' tentada de novo no proximo boot.
   if (shortWrite || tmpBytes != written) {
      LittleFS.remove(PENDING_TMP);
      Serial.printf("AVISO: pending.bin nao migrado (escrita curta: %u de %u B); original preservado.\n", static_cast<unsigned>(tmpBytes),
                    static_cast<unsigned>(written));
      return false;
   }

   Serial.println("pending.bin: formato antigo (12B) migrado para 16B; historico preservado.");

   if (!LittleFS.rename(PENDING_TMP, PENDING_FILE)) {
      LittleFS.remove(PENDING_FILE);

      if (!LittleFS.rename(PENDING_TMP, PENDING_FILE)) {
         return false;
      }
   }

   return true;
}

bool TbQueue::append(const PendingRecord &record) {
   // Free-space check through totalBytes()/usedBytes() (the LittleFS API used by
   // MoniRes_ESP32) instead of the deprecated FSInfo/LittleFS.info(): same meaning,
   // plus one 4 KiB safety margin so a nearly full filesystem refuses the append
   // instead of failing in the middle of a record.
   const size_t totalBytes = LittleFS.totalBytes();
   const size_t usedBytes = LittleFS.usedBytes();

   if (totalBytes == 0 || usedBytes > totalBytes) {
      return false;
   }

   if (usedBytes + sizeof(PendingRecord) + 4096U > totalBytes) {
      return false;
   }

   File file = LittleFS.open(PENDING_FILE, "a");

   if (!file) {
      return false;
   }

   const bool needsHeader = file.size() < PENDING_HEADER_BYTES;
   const size_t projected = file.size() + (needsHeader ? PENDING_HEADER_BYTES : 0) + sizeof(PendingRecord);

   if (projected > TB_LOG_BUDGET_BYTES) {
      file.close();
      return false;
   }

   // A brand-new (or truncated) file starts with the format header.
   if (needsHeader) {
      file.write(reinterpret_cast<const uint8_t *>(&PENDING_MAGIC), sizeof(PENDING_MAGIC));
   }

   const size_t written = file.write(reinterpret_cast<const uint8_t *>(&record), sizeof(PendingRecord));
   file.flush();

   // Size read-back on the same handle (LittleFS practice inherited from
   // MoniRes_ESP32): a silently short append must be reported as a gap instead of
   // being counted as history that will never be published correctly.
   const size_t finalSize = file.size();
   file.close();

   return written == sizeof(PendingRecord) && finalSize == projected;
}

bool TbQueue::readAt(uint32_t index, PendingRecord &record) const {
   File file = LittleFS.open(PENDING_FILE, "r");

   if (!file) {
      return false;
   }

   if (!readMagic(file)) {
      file.close();
      return false;
   }

   const size_t offset = PENDING_HEADER_BYTES + static_cast<size_t>(index) * sizeof(PendingRecord);

   if (offset + sizeof(PendingRecord) > file.size()) {
      file.close();
      return false;
   }

   file.seek(offset);
   const size_t readBytes = file.read(reinterpret_cast<uint8_t *>(&record), sizeof(PendingRecord));
   file.close();

   if (readBytes != sizeof(PendingRecord)) {
      return false;
   }

   sanitizeSubsecond(record);
   return true;
}

bool TbQueue::reset() {
   return LittleFS.remove(PENDING_FILE);
}

bool TbQueue::resetToEmpty() {
   // Same end state as reset() + begin(), in a single truncating open: the header is written while the
   // file is being (re)created, so there is no window in which pending.bin is absent.
   return createWithHeader();
}

bool TbQueue::invalidateSessionTimestamps() {
   return transformRecords(Transform::ToLost, nullptr, 0);
}

bool TbQueue::resolveSessionTimestamps(const TimeSource &time, uint32_t head) {
   return transformRecords(Transform::Resolve, &time, head);
}

bool TbQueue::transformRecords(Transform mode, const TimeSource *time, uint32_t fromIndex) {
   File src = LittleFS.open(PENDING_FILE, "r");

   if (!src) {
      return false;
   }

   const size_t sourceBytes = static_cast<size_t>(src.size());

   const PendingFormat format = readFormat(src);

   if (format == PendingFormat::Unknown) {
      // Not a known format: begin() upgrades a legacy file, so there is nothing safe to
      // transform here (reading it as 16-byte records would produce garbage).
      src.close();
      return false;
   }

   // O temporario e' gravado AO LADO do original: sem espaco para as duas copias a escrita falharia no
   // meio e a promocao substituiria o historico por um arquivo truncado.
   if (!tb_copy_budget::fits(LittleFS.totalBytes(), LittleFS.usedBytes(), sourceBytes)) {
      src.close();
      Serial.printf("AVISO: pending.bin nao reescrito (sem espaco para a copia de %u B); original preservado.\n",
                    static_cast<unsigned>(sourceBytes));
      return false;
   }

   File dst = LittleFS.open(PENDING_TMP, "w");

   if (!dst) {
      src.close();
      return false;
   }

   const size_t headerWritten = dst.write(reinterpret_cast<const uint8_t *>(&PENDING_MAGIC), sizeof(PENDING_MAGIC));
   size_t written = headerWritten;
   bool shortWrite = (headerWritten != sizeof(PENDING_MAGIC));

   // A RDG1 file always needs a rewrite (garbage subsecond bytes and the old header), even when
   // no record ends up changing.
   bool changed = (format == PendingFormat::V1);
   uint32_t index = 0;
   PendingRecord record;

   while (!shortWrite && src.read(reinterpret_cast<uint8_t *>(&record), sizeof(PendingRecord)) == sizeof(PendingRecord)) {
      const uint32_t position = index++;

      if (record.timestamp.subsecond > 999) {
         record.timestamp.subsecond = 0;
         changed = true;
      }

      if (mode == Transform::ToLost) {
         if (record.timestamp.kind == TsKind::SessionMillis) {
            record.timestamp.kind = TsKind::LostSession;
            changed = true;
         }
      } else if (mode == Transform::Resolve && time != nullptr && position >= fromIndex && record.timestamp.kind == TsKind::SessionMillis) {
         if (time->resolve(record.timestamp)) {
            changed = true;
         }
      }

      const size_t put = dst.write(reinterpret_cast<const uint8_t *>(&record), sizeof(PendingRecord));

      if (put != sizeof(PendingRecord)) {
         shortWrite = true;
         break;
      }

      written += put;
   }

   dst.flush();
   const size_t tmpBytes = static_cast<size_t>(dst.size());
   dst.close();
   src.close();

   // Nenhuma copia curta pode ser promovida: o pending.bin original continua valendo e a transformacao e'
   // tentada de novo depois (o proximo boot, no saneamento, ou a proxima sincronizacao de relogio).
   if (shortWrite || tmpBytes != written) {
      LittleFS.remove(PENDING_TMP);
      Serial.printf("AVISO: pending.bin nao reescrito (escrita curta: %u de %u B); original preservado.\n", static_cast<unsigned>(tmpBytes),
                    static_cast<unsigned>(written));
      return false;
   }

   if (!changed) {
      LittleFS.remove(PENDING_TMP);
      return false;
   }

   if (!LittleFS.rename(PENDING_TMP, PENDING_FILE)) {
      LittleFS.remove(PENDING_FILE);

      if (!LittleFS.rename(PENDING_TMP, PENDING_FILE)) {
         return false;
      }
   }

   return true;
}