#pragma once

#include <stdint.h>

// Espacamento entre polls de comandos (getUpdates). Fica AQUI (e nao em config.h) pela mesma razao do
// include/tb_backoff.h: a politica pura abaixo e' coberta pelo harness host, que nao tem <Arduino.h>.
// config.h inclui este header, entao os nomes continuam disponiveis em todo o firmware.
constexpr uint32_t TELEGRAM_GETUPDATES_INTERVAL_MS = 20000UL;

// Teto do espacamento quando o poll esta falhando. Um poll que falha nao entrega comando nenhum: o unico
// efeito de encurtar o intervalo e' manter a aquisicao cega por ~14 s a cada tentativa.
constexpr uint32_t TG_POLL_MAX_MS = 60000UL;

// Limiar de "conexao lenta": o tempo gasto ANTES de a requisicao sair (DNS + handshake TLS). E' o unico
// sinal honesto de DNS/rota mortos - quando o caminho nao existe o lwIP espera o proprio timeout dentro
// do hostByName() (14,0 s medidos em 09/12/2026). A duracao TOTAL da chamada NAO serve: uma requisicao
// que chegou a ser escrita e ficou sem resposta dentro do TELEGRAM_RESPONSE_TIMEOUT_MS (6000 ms) e'
// lentidao do servidor, e classifica-la como rota morta custou 60 s de chat parado (achado F17).
// Mesmo criterio do MQTT_SLOW_FAIL_MS, e o mesmo vale para uma tentativa da sequencia (achado F15).
constexpr uint32_t TG_POLL_SLOW_FAIL_MS = 5000UL;

// Verdadeiro quando a tentativa gastou o tempo no DNS/handshake, ou seja, e' a "falha lenta" das duas
// politicas abaixo. Recebe SEMPRE a duracao da fase de conexao (`Telegram::lastConnectDurationMs()`),
// nunca a duracao total da chamada.
inline bool telegramSlowConnect(uint32_t connectDurationMs) {
   return connectDurationMs >= TG_POLL_SLOW_FAIL_MS;
}

// Politica de retentativa de uma notificacao: 3 s -> 6 s -> 12 s -> 24 s -> 48 s -> 60 s (teto), por
// etapa, para nao transformar um erro transitorio em 429 (limite de 20 mensagens/minuto em grupo).
constexpr uint32_t TELEGRAM_RETRY_BACKOFF_MIN_MS = 3000UL;
constexpr uint32_t TELEGRAM_RETRY_BACKOFF_MAX_MS = 60000UL;

// Politica de espacamento do poll do Telegram, PURA (sem WiFi/TLS, sem Arduino), no mesmo formato da do
// MQTT (include/tb_backoff.h):
//
// - sucesso                               -> TELEGRAM_GETUPDATES_INTERVAL_MS (20 s)
// - falha LENTA (conexao >= TG_POLL_SLOW_FAIL_MS) -> teto (60 s). Com o Wi-Fi de pe e o DNS morto cada
//   getUpdates custou ~14,0 s dentro do hostByName(); sem este salto o loop ficou cego em ~56 % de uma
//   janela de 273 s, com pior intervalo de 28.118 ms (achado F6, medido em 09/12/2026)
// - falha rapida (CONNECT_FAIL de ~2 s)   -> dobra 20 -> 40 -> 60 s, limitado ao teto
//
// `connectDurationMs` e' o tempo gasto ANTES do envio (DNS + handshake), nao a duracao total: um poll que
// chegou a ser escrito e ficou 6 s sem resposta e' lentidao do servidor e dobra (20 -> 40 s), sem
// congelar o canal por um minuto (achado F17).
//
// O valor devolvido e' o intervalo ate o PROXIMO poll, contado do FIM da chamada (mesma semantica do
// gate em Telegram::update()).
inline uint32_t nextTelegramPollDelay(bool ok, uint32_t connectDurationMs, uint32_t currentDelayMs) {
   if (ok) {
      return TELEGRAM_GETUPDATES_INTERVAL_MS;
   }

   if (telegramSlowConnect(connectDurationMs)) {
      return TG_POLL_MAX_MS;
   }

   const uint32_t base = (currentDelayMs < TELEGRAM_GETUPDATES_INTERVAL_MS) ? TELEGRAM_GETUPDATES_INTERVAL_MS : currentDelayMs;
   const uint32_t doubled = base * 2;

   return (doubled > TG_POLL_MAX_MS) ? TG_POLL_MAX_MS : doubled;
}

// Politica de espacamento dos RETRIES de uma etapa da notificacao (FALTA/RETORNO, aviso de boot, linha
// de LEDs, exclusoes), PURA, no mesmo formato das anteriores.
//
// - falha rapida (API recusou, conexao recusada): dobra 3 -> 6 -> 12 -> 24 -> 48 -> 60 s (teto)
// - falha LENTA (conexao >= TG_POLL_SLOW_FAIL_MS): salta direto ao teto. Achado F15 (09/12/2026): com o
//   DNS morto cada tentativa custou ~14 s e a curva 3/6/12/24 s manteve a FALTA bloqueada por 121 s (e o
//   loop cego nas mesmas janelas); insistir rapido so multiplica o tempo cego
// - `retryAfterMs` (429 do Telegram) vence quando pede mais, ja limitado pelo chamador
//
// Achado F17 (09/12/2026 13:30): o criterio e' o tempo da CONEXAO, nao o total. Uma exclusao que gastou
// 2 s no handshake e 6 s esperando a resposta (NO_DATA_TIMEOUT) era classificada como rota morta e
// empurrava a FALTA 60 s adiante (`FALTA concluida total=76609ms`) num link que respondia normalmente na
// tentativa seguinte. Lentidao do servidor merece o retry curto; rota morta merece o teto.
inline uint32_t nextTelegramRetryDelay(uint16_t attempts, uint32_t connectDurationMs, uint32_t retryAfterMs) {
   uint16_t shifts = (attempts > 0) ? static_cast<uint16_t>(attempts - 1) : 0;

   if (shifts > 6) {
      shifts = 6;
   }

   uint32_t delayMs = TELEGRAM_RETRY_BACKOFF_MIN_MS << shifts;

   if (delayMs > TELEGRAM_RETRY_BACKOFF_MAX_MS) {
      delayMs = TELEGRAM_RETRY_BACKOFF_MAX_MS;
   }

   if (telegramSlowConnect(connectDurationMs)) {
      delayMs = TELEGRAM_RETRY_BACKOFF_MAX_MS;
   }

   return (retryAfterMs > delayMs) ? retryAfterMs : delayMs;
}
