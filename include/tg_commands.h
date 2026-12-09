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
   None = 0,   // not a recognised command
   Reboot,     // "/reboot"
   Ota,        // "/ota"
   OtaForce,   // "/ota force" - installs the published release even when not newer
   Status,     // "/s"
   Help        // "/help" or "/h"
};

namespace tgcmd {

inline bool isSpace(char c) {
   return c == ' ' || c == '\t' || c == '\r' || c == '\n';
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

   // /ota: accepts ONLY the argument "force", which installs the published release even when it is
   // equal to or older than the running one (reinstall/rollback). Any other argument turns the
   // command invalid, so nothing is installed by accident.
   if (tgcmd::matchCommand(normalizedText, "/ota")) {
      const char *args = tgcmd::argsOf(normalizedText);

      if (args[0] == '\0') {
         return TgCommand::Ota;
      }

      if (strcmp(args, "force") == 0) {
         return TgCommand::OtaForce;
      }

      return TgCommand::None;
   }

   return TgCommand::None;
}
