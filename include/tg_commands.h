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

// Leitura TOLERANTE a enderecamento de bot ("/s@MoniDGBot"), usada SOMENTE para reconhecer que um
// comando foi dirigido ao bot no chat principal e merece a recusa do achado F41. Em grupo, o Telegram
// reescreve o comando tocado como "/s@NomeDoBot" (e o parser estrito acima o ignora de proposito).
// A EXECUCAO continua com classifyTgCommand(): esta funcao nunca liga flag nenhuma - no maximo
// classifica. Remove apenas o sufixo "@bot" do PRIMEIRO token (ate' o primeiro espaco); qualquer
// outro '@' (corpo com "@", bot errado nao da' para saber sem getMe) invalida, como no parser estrito.
inline TgCommand classifyTgCommandForRefusal(const char *normalizedText) {
   if (normalizedText == nullptr) {
      return TgCommand::None;
   }

   const char *at = strchr(normalizedText, '@');

   if (at == nullptr) {
      return classifyTgCommand(normalizedText);
   }

   // O '@' tem de estar no primeiro token, colado ao comando (sem espaco antes) e com um sufixo de
   // bot nao vazio e sem espaco ("/s@Bot resto" e' aceito; "/s @Bot" e "/ota force@Bot" nao sao).
   const char *sp = strchr(normalizedText, ' ');
   const char *tab = strchr(normalizedText, '\t');

   if (sp != nullptr && sp < at) {
      return TgCommand::None;
   }

   if (tab != nullptr && tab < at) {
      return TgCommand::None;
   }

   if (at == normalizedText || at[1] == '\0' || at[1] == ' ' || at[1] == '\t') {
      return TgCommand::None;
   }

   // Um segundo '@' em qualquer lugar invalida (mesma regra do parser estrito).
   if (strchr(at + 1, '@') != nullptr) {
      return TgCommand::None;
   }

   // Reconstrói "<comando><resto apos o sufixo do bot>" num buffer local e classifica o resultado.
   char stripped[64];
   size_t n = 0;

   for (const char *p = normalizedText; p < at; ++p) {
      if (n >= sizeof(stripped) - 1) {
         return TgCommand::None;
      }

      stripped[n++] = *p;
   }

   const char *suffixEnd = at + 1;

   while (*suffixEnd != '\0' && *suffixEnd != ' ' && *suffixEnd != '\t') {
      ++suffixEnd;
   }

   for (const char *p = suffixEnd; *p != '\0'; ++p) {
      if (n >= sizeof(stripped) - 1) {
         return TgCommand::None;
      }

      stripped[n++] = *p;
   }

   stripped[n] = '\0';

   return classifyTgCommand(stripped);
}

// ---------------------------------------------------------------------------------------------
// Roteamento principal/ADMIN (achado F41) - logica PURA: um unico bot em dois chats.
// ---------------------------------------------------------------------------------------------

// Parse estrito de um chat_id textual ("-100123...", "123456789"): apenas sinal '-' opcional
// seguido de digitos, sem espacos nem sobras; 0 = invalido/ausente (placeholder, vazio, lixo).
// Telegram::chatIdFromText() consome esta funcao para comparar numericamente com o JSON (que
// chega como numero e nao cabe em 32 bits).
inline long long tgChatIdFromText(const char *text) {
   if (text == nullptr || text[0] == '\0') {
      return 0;
   }

   const char *p = text;
   bool negative = false;

   if (*p == '-') {
      negative = true;
      ++p;
   }

   if (*p == '\0') {
      return 0;
   }

   long long value = 0;

   for (; *p != '\0'; ++p) {
      if (*p < '0' || *p > '9') {
         return 0;
      }

      value = value * 10 + (*p - '0');
   }

   return negative ? -value : value;
}

// O chat ADMIN esta' configurado de forma UTIL: ID valido (decidido pelo chamador, que conhece os
// placeholders de credentials.h) e DIFERENTE do principal. Igual ou invalido = modo legado.
inline bool tgAdminSplitConfigured(long long mainChatId, long long adminChatId) {
   return mainChatId != 0 && adminChatId != 0 && adminChatId != mainChatId;
}

// Origem de um update relativamente aos dois chats do bot (achado F41).
enum class TgChatOrigin : uint8_t {
   Other = 0, // nenhum dos dois chats configurados: update ignorado (comportamento actual)
   Main,      // chat principal (grupo): avisos; comandos so' no modo legado/fallback
   Admin      // chat ADMIN: comandos e aviso de boot
};

inline TgChatOrigin tgChatOriginOf(long long chatId, long long mainChatId, long long adminChatId) {
   if (chatId == 0) {
      return TgChatOrigin::Other;
   }

   // No modo legado (ADMIN == principal ou invalido) as duas comparacoes coincidem e tudo cai em
   // Main - exactamente o comportamento anterior ao F41 (comandos aceitos no chat unico).
   if (chatId == mainChatId) {
      return TgChatOrigin::Main;
   }

   if (adminChatId != 0 && chatId == adminChatId) {
      return TgChatOrigin::Admin;
   }

   return TgChatOrigin::Other;
}

// O que fazer com um comando reconhecido vindo de `origin` (achado F41):
//   Execute      - ligar a flag (ADMIN; ou principal no modo legado/fallback)
//   RefuseInMain - nao executar; pedir UMA recusa no chat principal (best-effort)
//   Ignore       - nao executar nem recusar (outro chat, ou replay/alinhamento)
enum class TgCommandRoute : uint8_t { Ignore = 0, Execute, RefuseInMain };

inline TgCommandRoute tgCommandRoute(TgChatOrigin origin, bool adminSplit, bool adminBrokenThisBoot) {
   switch (origin) {
      case TgChatOrigin::Admin:
         // No modo legado o ADMIN nao existe como chat distinto (origem nunca e' Admin); com split
         // configurado, o ADMIN executa mesmo com o latch de fallback armado - o latch so' afeta o
         // principal, e um comando que chegou pelo ADMIN prova que ele funciona.
         return adminSplit ? TgCommandRoute::Execute : TgCommandRoute::Ignore;

      case TgChatOrigin::Main:
         // Modo dividido e ADMIN sao: recusa. Sem split (legado) ou com o ADMIN comprovadamente
         // quebrado neste boot (latch): o principal executa, como antes do F41.
         return (adminSplit && !adminBrokenThisBoot) ? TgCommandRoute::RefuseInMain : TgCommandRoute::Execute;

      case TgChatOrigin::Other:
      default:
         return TgCommandRoute::Ignore;
   }
}

// Erro fatal DE DESTINO (achado F41): o ADMIN nao existe para este bot (403 bloqueado/removido/
// sem direitos; 400 "chat not found"/"chat_id is empty"). SO' estes armam o latch de fallback
// deste boot. 401/409 (token/webhook) e 429/5xx NAO sao de destino: o principal usaria o mesmo
// token/webhook ou sofreria a mesma limitacao transitoria.
inline bool tgErrorIsAdminDestinationFatal(int errorCode, const char *description) {
   if (errorCode == 403) {
      return true;
   }

   if (errorCode != 400 || description == nullptr) {
      return false;
   }

   // Comparacao de substring sem <string.h> adicional alem do ja' incluido (strstr esta' em
   // <string.h>, incluido acima para strlen/strncmp).
   return strstr(description, "chat not found") != nullptr || strstr(description, "chat_id is empty") != nullptr;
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
