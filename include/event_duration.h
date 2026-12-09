#pragma once

// Duracao de uma queda (FALTA -> RETORNO) e o seu texto "3d 20h 36m 59s".
//
// Logica PURA (sem Arduino, sem rede), reutilizada pelo aviso de RETORNO e pelo texto simplificado que
// substitui a mensagem quando o sticker e' apagado, e coberta pelo harness host.
//
// Os dois carimbos precisam ser COMPARAVEIS:
//   - Epoch com Epoch: usa a fracao de milissegundos (o instante do evento tem subsecond);
//   - SessionMillis com SessionMillis: millis() do MESMO boot.
// Qualquer outra combinacao (LostSession, ou epoch com millis) devolve false e o chamador OMITE a
// duracao: melhor nao publicar numero nenhum do que inventar um (mesma regra do "sem NTP (sincroniza
// depois)" do aviso de boot).

#include <stddef.h>
#include <stdint.h>

#include "status_msg.h" // formatUptime (arquivo copiado da origem; nao alterado)
#include "types.h"

// formatUptime() recebe uint32_t, entao uma queda acima de ~49 dias e' fixada nesse teto (mostraria
// "49d 17h 2m 47s"). Um apagao tao longo nao e' um caso de campo.
constexpr unsigned long long EVENT_DURATION_MAX_MS = 49ULL * 24ULL * 60ULL * 60ULL * 1000ULL;

// Diferenca em milissegundos entre dois instantes comparaveis.
inline bool eventElapsedMs(const Timestamp &from, const Timestamp &to, uint32_t &outMs) {
   unsigned long long diff = 0;

   if (from.kind == TsKind::Epoch && to.kind == TsKind::Epoch) {
      const unsigned long long start = timestampEpochMilliseconds(from);
      const unsigned long long end = timestampEpochMilliseconds(to);

      if (end < start) {
         return false;
      }

      diff = end - start;
   } else if (from.kind == TsKind::SessionMillis && to.kind == TsKind::SessionMillis) {
      if (to.value < from.value) {
         return false;
      }

      diff = static_cast<unsigned long long>(to.value - from.value);
   } else {
      return false;
   }

   if (diff > EVENT_DURATION_MAX_MS) {
      diff = EVENT_DURATION_MAX_MS;
   }

   outMs = static_cast<uint32_t>(diff);
   return true;
}

// Formata a duracao como "3d 20h 36m 59s" (dias/horas/minutos/segundos, sem zeros a esquerda e
// omitindo as unidades maiores por magnitude). Devolve false quando os instantes nao sao comparaveis.
inline bool formatEventElapsed(const Timestamp &from, const Timestamp &to, char *out, size_t outSize) {
   uint32_t elapsedMs = 0;

   if (!eventElapsedMs(from, to, elapsedMs)) {
      return false;
   }

   formatUptime(elapsedMs, out, outSize);
   return true;
}
