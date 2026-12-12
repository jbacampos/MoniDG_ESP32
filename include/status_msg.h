#pragma once

// Pure Telegram text builders: the "/s" (status) reply and the "/help | /h" command list (no
// Arduino, no network, no allocation), covered by the host tests in test/host together with the rest
// of the pure logic.
//
// The status reply carries, on demand, the diagnostics that the Telegram boot notice used to send on
// every reboot: identification (device id + NVS boot counter), boot reason, the previous run
// (uptime/heap/RSSI), the current uptime, network, heap, clock and the four energy indicators. The
// four states come from the SAME PowerState used by the monitoring (InputGroup::state()) and by the
// visual LED line, and the version is passed in by the caller (from FIRMWARE_VERSION) so this header
// stays free of the Arduino API and cannot create a second source of the version. The uptime is
// derived from millis() (monotonic, resets at boot) with plain unsigned arithmetic, so there is no
// absolute-time (NTP) dependency.

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "types.h"

// Energy indicators. The "on" glyphs are the SAME bytes as the visual LED line (main.cpp), so the
// "Energia" line is the same four-LED picture the group already knows; "off" mirrors its OFF marker.
constexpr char STATUS_GLYPH_REDE[]      = "\xF0\x9F\x9F\xA2"; // 🟢 rede disponivel
constexpr char STATUS_GLYPH_ALIM_REDE[] = "\xF0\x9F\x94\xB5"; // 🔵 alimentacao pela rede
constexpr char STATUS_GLYPH_OFFGRID[]   = "\xF0\x9F\x9F\xA1"; // 🟡 alimentacao pelo offgrid
constexpr char STATUS_GLYPH_GERADOR[]   = "\xF0\x9F\x94\xB4"; // 🔴 alimentacao pelo gerador
constexpr char STATUS_GLYPH_OFF[]       = "\xE2\x9A\xAA";     // ⚪ desligado

// Formats an elapsed time in milliseconds as days / hours / minutes / seconds, e.g. "3d 7h 42m 25s",
// "7h 42m 25s" (no full day) or "42m 25s" (no full hour), WITHOUT leading zeros. The units are
// omitted by MAGNITUDE (never by a zero value): below one hour the days and hours are dropped, below
// one day the days are dropped. Pure unsigned arithmetic: no overflow, no absolute clock.
inline void formatUptime(uint32_t uptimeMs, char *out, size_t outSize) {
   const uint32_t totalSeconds = uptimeMs / 1000UL;
   const uint32_t days         = totalSeconds / (24UL * 60UL * 60UL);
   const uint32_t hours        = (totalSeconds / (60UL * 60UL)) % 24UL;
   const uint32_t minutes      = (totalSeconds / 60UL) % 60UL;
   const uint32_t seconds      = totalSeconds % 60UL;

   if (days > 0) {
      snprintf(out, outSize, "%lud %luh %lum %lus", static_cast<unsigned long>(days), static_cast<unsigned long>(hours),
               static_cast<unsigned long>(minutes), static_cast<unsigned long>(seconds));
   } else if (hours > 0) {
      snprintf(out, outSize, "%luh %lum %lus", static_cast<unsigned long>(hours), static_cast<unsigned long>(minutes),
               static_cast<unsigned long>(seconds));
   } else {
      snprintf(out, outSize, "%lum %lus", static_cast<unsigned long>(minutes), static_cast<unsigned long>(seconds));
   }
}

// Uptime a partir de SEGUNDOS (achado F37f).
//
// `formatUptime()` acima e' o contrato copiado da origem e recebe MILISSEGUNDOS em uint32: 4.294.967.295
// ms = 49,7 dias, portanto um aparelho ligado por mais tempo voltaria a mostrar um uptime pequeno. O
// relatorio `/s` usa o contador MONOTONICO de 64 bits do ESP (esp_timer_get_time()) em segundos, que
// nao volta nesse prazo (uint32 s ~ 136 anos). O formato e' IDENTICO ao de formatUptime() (d/h/m/s, sem
// zeros a esquerda, unidades omitidas por magnitude) e o harness compara os dois ate' o limite do ms.
inline void formatUptimeSeconds(uint32_t uptimeSeconds, char *out, size_t outSize) {
   const uint32_t days    = uptimeSeconds / (24UL * 60UL * 60UL);
   const uint32_t hours   = (uptimeSeconds / (60UL * 60UL)) % 24UL;
   const uint32_t minutes = (uptimeSeconds / 60UL) % 60UL;
   const uint32_t seconds = uptimeSeconds % 60UL;

   if (days > 0) {
      snprintf(out, outSize, "%lud %luh %lum %lus", static_cast<unsigned long>(days), static_cast<unsigned long>(hours),
               static_cast<unsigned long>(minutes), static_cast<unsigned long>(seconds));
   } else if (hours > 0) {
      snprintf(out, outSize, "%luh %lum %lus", static_cast<unsigned long>(hours), static_cast<unsigned long>(minutes),
               static_cast<unsigned long>(seconds));
   } else {
      snprintf(out, outSize, "%lum %lus", static_cast<unsigned long>(minutes), static_cast<unsigned long>(seconds));
   }
}

// The four channel indicators, in the fixed order (rede, rede, offgrid, gerador), e.g. "🟢 🔵 ⚪ ⚪".
// Each channel shows its own "on" glyph when energised, or the shared "off" glyph otherwise.
inline void energyIndicators(const PowerState &s, char *out, size_t outSize) {
   snprintf(out, outSize, "%s %s %s %s", s.redeDisponivel ? STATUS_GLYPH_REDE : STATUS_GLYPH_OFF,
            s.alimentacaoRede ? STATUS_GLYPH_ALIM_REDE : STATUS_GLYPH_OFF, s.alimentacaoOffgrid ? STATUS_GLYPH_OFFGRID : STATUS_GLYPH_OFF,
            s.alimentacaoGerador ? STATUS_GLYPH_GERADOR : STATUS_GLYPH_OFF);
}

// Everything the "/s" reply shows besides the four energy indicators. The caller fills it with the
// values it already has at hand (the same ones the boot notice used): keeping them as plain values
// and pre-formatted strings leaves this header free of the Arduino API, so the layout stays covered
// by the host tests.
struct StatusInfo {
   const char *deviceId = "";      // DEVICE_ID
   const char *version = "";       // FIRMWARE_VERSION (passed in)
   unsigned long bootCount = 0;    // NVS boot counter (boot #N)
   const char *bootReason = "";    // rebootReasonDescription(bootReasonCode)
   const char *previousRun = "";   // "1h 25m, heap 189k (min 114k), RSSI -79" or "primeira execucao registrada"
   uint32_t uptimeMs = 0;          // millis() of THIS session (legado; usado so' quando uptimeSeconds == 0)
   // Uptime em SEGUNDOS do contador monotonico de 64 bits (esp_timer_get_time). Preferido quando > 0:
   // e' o que nao volta aos 49,7 dias como o uint32 de milissegundos (achado F37f).
   uint32_t uptimeSeconds = 0;
   bool wifiUp = false;
   const char *ip = "";            // wifi.localIp() when wifiUp
   int rssi = 0;                   // dBm when wifiUp
   uint32_t freeHeap = 0;          // ESP.getFreeHeap()
   uint32_t minFreeHeap = 0;       // ESP.getMinFreeHeap()
   const char *clockText = "";     // "09/12/2026 13:30" or "sem NTP (sincroniza depois)"
   // Ha' quanto tempo o estado composto esta' inalterado ("1d 2h 5m 7s"), ja' formatado pelo chamador
   // com a MESMA regra do "Duração:" do RETORNO (event_duration.h). Vazio = duracao desconhecida
   // (carimbos nao comparaveis); a linha entao diz isso em vez de inventar um valor.
   const char *stateSinceText = "";
};

// Builds the whole "/s" reply into `out`: identification (device, boot counter), the boot
// diagnostics that used to travel in the Telegram boot notice (reason, previous run, network, heap,
// clock) and the four energy indicators both as glyphs and as the numeric flags the ThingsBoard
// payload uses. Everything here is a READ-ONLY report: nothing is persisted.
//
// The production boot notice was cut down to three lines (device, reason, version); the rest of that
// information lives HERE, on demand, instead of on every reboot.
inline void buildStatusMessage(const PowerState &s, const StatusInfo &info, char *out, size_t outSize) {
   char uptime[32];

   // Segundos do contador monotonico quando o chamador os fornece (achado F37f); o valor em ms existe
   // para o contrato/testes antigos e para qualquer chamador que ainda so' tenha millis().
   if (info.uptimeSeconds > 0) {
      formatUptimeSeconds(info.uptimeSeconds, uptime, sizeof(uptime));
   } else {
      formatUptime(info.uptimeMs, uptime, sizeof(uptime));
   }

   char energy[24];
   energyIndicators(s, energy, sizeof(energy));

   char network[48];

   if (info.wifiUp) {
      snprintf(network, sizeof(network), "%s (%d dBm)", info.ip, info.rssi);
   } else {
      snprintf(network, sizeof(network), "sem conexao");
   }

   // Ultima linha: ha' quanto tempo o estado composto esta' inalterado (substitui a antiga listagem
   // "Estado: rede=.. alim=..", que repetia os quatro glifos da linha Energia). A duracao e' omitida
   // quando nao e' comparavel - nunca um valor inventado.
   char stateLine[64];

   if (info.stateSinceText != nullptr && info.stateSinceText[0] != '\0') {
      snprintf(stateLine, sizeof(stateLine), "Estado inalterado por %s", info.stateSinceText);
   } else {
      snprintf(stateLine, sizeof(stateLine), "Estado inalterado: duração desconhecida");
   }

   snprintf(out, outSize,
            "MoniDG %s | boot #%lu\n"
            "Firmware: %s\n"
            "Motivo: %s\n"
            "Rodou antes: %s\n"
            "Uptime: %s\n"
            "Rede: %s\n"
            "Heap: %uk livre, min %uk\n"
            "Hora: %s\n"
            "Energia: %s\n"
            "%s",
            info.deviceId, info.bootCount, info.version, info.bootReason, info.previousRun, uptime, network,
            static_cast<unsigned>(info.freeHeap / 1024U), static_cast<unsigned>(info.minFreeHeap / 1024U), info.clockText, energy, stateLine);
}

// Builds the "/help | /h" reply, in the same mould as the MoniRes_ESP32 one: bold title, one block
// per group of commands and an underlined subtitle per group. The list is the SINGLE public source of
// the command set, so a command added to include/tg_commands.h has to be listed here too (the host
// test asserts that both sides accept exactly the same texts).
inline void buildHelpMessage(char *out, size_t outSize) {
   snprintf(out, outSize,
            "<b>Comandos disponíveis</b>\n"
            "\n"
            "<u>Operacionais:</u>\n"
            "/help | /h - lista os comandos\n"
            "/s - mostra a situação atual\n"
            "\n"
            "<u>Administrativos:</u>\n"
            "/reboot - reinicia o dispositivo\n"
            "/ota - instala a versão publicada, se houver uma mais nova\n"
            "/ota force - reinstala a versão publicada (mesmo igual ou anterior)\n"
            "/ota force ok - confirma o /ota force armado (prazo de 30 s)");
}
