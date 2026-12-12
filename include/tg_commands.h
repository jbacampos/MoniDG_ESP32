#pragma once

// Pure Telegram command classification (no Arduino, no network, no allocation), covered by the
// host tests in test/host together with the rest of the pure logic.
//
// Telegram::processUpdates() normalises the raw message text first (trim + lowercase), exactly as
// it always did, and then delegates the mapping to classifyTgCommand(). Keeping the mapping here
// lets the host tests cover the recognition of every command without an Arduino/TLS build, and
// keeps the command set in a single place.
//
// The token/argument split follows the MoniRes_ESP32 parser: the command is the first token and
// only the arguments listed below are accepted. An unknown argument makes the command INVALID
// (/ota now, /s now) instead of executing something the operator did not ask for.

#include <stddef.h>
#include <stdint.h>
#include <string.h>

enum class TgCommand : uint8_t {
   None = 0,        // not a recognised command
   Reboot,          // "/reboot"
   Ota,             // "/ota"
   OtaForce,        // "/ota force" - ARMS the forced install (needs the confirmation below)
   OtaForceConfirm, // "/ota force ok" - confirms the armed "/ota force"
   Status,          // "/s"
   Help             // "/help" or "/h"
};

namespace tgcmd {

inline bool isSpace(char c) {
   return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

// Compares two argument strings TOKEN by TOKEN: repeated separators are ignored, so "force  ok" and
// "force ok" are the same argument list (the normalisation done by the caller trims/cases the text but
// does not collapse inner spaces).
inline bool sameTokens(const char *a, const char *b) {
   for (;;) {
      while (isSpace(*a)) {
         ++a;
      }

      while (isSpace(*b)) {
         ++b;
      }

      if (*a == '\0' || *b == '\0') {
         return *a == '\0' && *b == '\0';
      }

      if (*a != *b) {
         return false;
      }

      ++a;
      ++b;
   }
}

// Matches the command TOKEN (from the start up to the first separator) against `name`, requiring
// the token to end exactly there: "/s" matches, "/sx" does not.
inline bool matchCommand(const char *normalized, const char *name) {
   const size_t len = strlen(name);

   if (strncmp(normalized, name, len) != 0) {
      return false;
   }

   return normalized[len] == '\0' || isSpace(normalized[len]);
}

// Arguments of an already normalised command: points INSIDE `normalized`, past the separators
// between the command and the first argument (empty string when there is none).
inline const char *argsOf(const char *normalized) {
   while (*normalized != '\0' && !isSpace(*normalized)) {
      ++normalized;
   }

   while (*normalized != '\0' && isSpace(*normalized)) {
      ++normalized;
   }

   return normalized;
}

} // namespace tgcmd

// Maps an ALREADY NORMALISED command text (trimmed and lowercased by the caller) to a command.
inline TgCommand classifyTgCommand(const char *normalizedText) {
   if (normalizedText == nullptr) {
      return TgCommand::None;
   }

   // Bot addressing ("/s@MoniDGBot"): there is no getMe/username configured, so it is ignored -
   // the same rule the MoniRes_ESP32 parser applies.
   if (strchr(normalizedText, '@') != nullptr) {
      return TgCommand::None;
   }

   // /help | /h: no arguments.
   if (tgcmd::matchCommand(normalizedText, "/help") || tgcmd::matchCommand(normalizedText, "/h")) {
      return tgcmd::argsOf(normalizedText)[0] == '\0' ? TgCommand::Help : TgCommand::None;
   }

   // /s: no arguments (the legacy "/s now" is still ignored).
   if (tgcmd::matchCommand(normalizedText, "/s")) {
      return tgcmd::argsOf(normalizedText)[0] == '\0' ? TgCommand::Status : TgCommand::None;
   }

   // /reboot: no abbreviation and no arguments.
   if (tgcmd::matchCommand(normalizedText, "/reboot")) {
      return tgcmd::argsOf(normalizedText)[0] == '\0' ? TgCommand::Reboot : TgCommand::None;
   }

   // /ota: accepts ONLY "force" (arms the forced install) and "force ok" (confirms what was armed
   // within TELEGRAM_OTA_FORCE_CONFIRM_MS). Any other argument turns the command invalid, so nothing is
   // installed by accident - and a downgrade/reinstall always needs the second command.
   if (tgcmd::matchCommand(normalizedText, "/ota")) {
      const char *args = tgcmd::argsOf(normalizedText);

      if (args[0] == '\0') {
         return TgCommand::Ota;
      }

      if (tgcmd::sameTokens(args, "force")) {
         return TgCommand::OtaForce;
      }

      if (tgcmd::sameTokens(args, "force ok")) {
         return TgCommand::OtaForceConfirm;
      }

      return TgCommand::None;
   }

   return TgCommand::None;
}

// Janela de confirmacao do /ota force (dois passos, molde do /reset do MoniRes_ESP32).
//
// `armed` diz se um "/ota force" respondeu pedindo confirmacao e `ageMs` e' o tempo decorrido desde
// aquele pedido (subtracao unsigned, segura no rollover de millis()). O pedido e' SEMPRE consumido depois
// de avaliado: uma confirmacao nao fica valendo para a proxima vez. A janela vem do chamador
// (TELEGRAM_OTA_FORCE_CONFIRM_MS, em config.h), para existir uma unica fonte do valor.
inline bool otaForceConfirmValid(bool armed, uint32_t ageMs, uint32_t windowMs) {
   if (!armed) {
      return false;
   }

   return ageMs <= windowMs;
}
