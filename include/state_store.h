#pragma once

#include <stddef.h>
#include <string.h>

#include "types.h"

// Persists the single PersistedState record in LittleFS using a temp file plus
// a rename. No CRC and no A/B slots (per architecture).
//
// On-flash format and migration
// -----------------------------
// Firmware 1.6.0 appended the visual snapshot queue at the END of PersistedState. Every field that
// existed before keeps its offset and type, so a state.bin written by an older firmware is an
// exact byte-prefix of the current layout. A known prefix size is adopted by copying the prefix and
// leaving the new trailing fields at their safe defaults (the visual queue starts empty). Any other
// size is treated as UNKNOWN and rejected: the image is never partially interpreted (the caller
// keeps its defaults and logs a diagnostic).
namespace StateMigration {

// Historical sizes of PersistedState, oldest first. Each is a prefix of the current layout because
// fields were only ever appended: 60/68/76 (development), 84 (1.3.1..1.5.0), 120 (fila visual),
// 636 (1.6.1..1.6.2, sticker maintenance), 764 (1.6.3..1.7.3, sem a fila de avisos FALTA/RETORNO),
// 776 (1.7.4, sem a duracao da queda nos avisos), 1244 (1.7.5..1.7.7, sem o id da exclusao adiada do
// sticker de RETORNO - achado F34), 1248 (1.7.8, sem a ancora da faixa de estado - achado F35),
// 1636 (1.7.9/1.8.0, sem o instante da mudanca do estado atual - rodada final), 1644 (2.0.x..2.1.2,
// sem o offset do Telegram em 64 bits - achado F38) e 1656 (2.1.3..2.1.5, sem o snapshot de estado
// por evento do aviso - achado F40). O achado F41 (2.2.0) NAO entra aqui: tgLastBootInAdmin ocupa
// o byte de padding apos tgPending2Power, logo sizeof(PersistedState) continua 1672 B e uma imagem
// de 2.1.6 e' indistinguivel da actual - o byte antigo e' zero (o firmware gravava o struct inteiro
// inicializado) e le-se como "aviso de boot no principal", a verdade historica.
// A device flashed with any of them is upgraded in place; 156 (an abandoned intermediate that was
// reverted before any release) is deliberately NOT recognised.
constexpr size_t kLegacySizes[] = {60, 68, 76, 84, 120, 636, 764, 776, 1244, 1248, 1636, 1644, 1656};

// True when `fileSize` is one of the recognised historical sizes.
inline bool isLegacySize(size_t fileSize) {
   for (size_t s : kLegacySizes) {
      if (fileSize == s) {
         return true;
      }
   }

   return false;
}

// True when `fileSize` is a size this firmware can load: the current one or a recognised legacy
// prefix. Anything else must be rejected (never interpreted partially).
inline bool isKnownSize(size_t fileSize) {
   return fileSize == sizeof(PersistedState) || isLegacySize(fileSize);
}

// Adopts an on-flash image into `state`. `buffer`/`fileSize` are the bytes read from the file.
// The whole struct is zeroed first, then the prefix is copied, so the appended fields keep their
// safe defaults for a legacy image. Returns false when the size is unknown.
inline bool adopt(const uint8_t *buffer, size_t fileSize, PersistedState &state) {
   if (!isKnownSize(fileSize) || fileSize > sizeof(PersistedState)) {
      return false;
   }

   // Raw byte copy through a uint8_t* view: the on-flash image IS the layout. The cast also keeps
   // the copy explicit and avoids a (harmless) -Wclass-memaccess on the non-trivial PersistedState.
   uint8_t *dst = reinterpret_cast<uint8_t *>(&state);
   memset(dst, 0, sizeof(PersistedState));
   memcpy(dst, buffer, fileSize);

   // Ponte de migracao do offset (achado F38): uma imagem anterior a 2.1.3 nao tem o campo de 64 bits
   // (nasce zerado pelo memset acima), entao o legado int32 - quando existe e e' positive - e' a unica
   // confirmacao conhecida e passa a valer como o offset de 64 bits. Numa imagem atual o campo de 64
   // bits ja' vem preenchido e vence (a ponte nao sobrescreve).
   if (state.tgUpdateOffset64 <= 0 && state.tgUpdateOffset > 0) {
      state.tgUpdateOffset64 = static_cast<int64_t>(state.tgUpdateOffset);
   }

   return true;
}

// Offset do Telegram a restaurar no boot (achado F38): o campo de 64 bits quando ele ja' avancou;
// senao o legado int32 (imagem migrada em que a ponte acima nao rodou, ou defaults apos um load
// falho). Puro e coberto pelo harness.
inline int64_t effectiveUpdateOffset(const PersistedState &state) {
   if (state.tgUpdateOffset64 > 0) {
      return state.tgUpdateOffset64;
   }

   return (state.tgUpdateOffset > 0) ? static_cast<int64_t>(state.tgUpdateOffset) : 0;
}

} // namespace StateMigration

class StateStore {
public:
   bool begin();
   bool load(PersistedState &state);
   bool save(const PersistedState &state);
};