#pragma once

#include <stddef.h>
#include <stdint.h>

// Veredito de TRANSPORTE de um pedido ao Telegram (achado F34, 09/12/2026 19:31).
//
// A camada anterior devolvia apenas "deu certo / nao deu": um pedido que NAO saiu e um pedido que saiu
// INTEIRO mas ficou sem resposta eram indistinguiveis. No segundo caso o Telegram PODE ter executado a
// acao - e foi o que aconteceu no ensaio de bancada:
//
//   [87576] TG DIAG: sendMessage write_ret=240 avail=0 connected=1
//   [94134] TG HTTP: sendMessage write_ret=240 first_byte=NONE ... result=NO_DATA_TIMEOUT
//   [94170] TG: retry LEDs em=3000ms tentativa=1
//   [97175] TG HTTP: sendMessage inicio            <- a MESMA faixa, enviada de novo
//   [100092] TG: sendMessage chat_id=... result.message_id=1165
//
// A primeira tentativa criou a mensagem 1164 (o chat mostrou duas faixas); como o message_id nunca foi
// lido, o firmware nao tinha como apaga-la. A prova de que o servidor executa mesmo sem responder esta' no
// mesmo log: a exclusao do id=1161 deu NO_DATA_TIMEOUT e, na nova tentativa, o Telegram respondeu
// "message to delete not found" - a primeira exclusao FOI feita.
//
// Separar os tres casos permite: (a) abortar na hora quando o pedido nao saiu integralmente (nao esperar
// o deadline inteiro por uma resposta que nunca viria); (b) registrar a ambiguidade em vez de repetir em
// silencio; (c) escolher uma acao IDEMPOTENTE na retentativa.
//
// Logica PURA (sem Arduino, sem rede), coberta pelo harness host.
enum class TgTransport : uint8_t {
   Confirmed, // resposta HTTP completa (o veredito da API e' lido depois, no corpo)
   Ambiguous, // o pedido SAIU integralmente e a resposta nao chegou: pode ter sido executado
   NotSent    // o pedido NAO saiu integralmente: o servidor nao viu a requisicao
};

// Classifica o round-trip a partir do que o socket/TLS informou.
//
// `written`/`expected` sao os bytes da requisicao aceitos pelo TLS; `framed` diz se a resposta inteira foi
// lida (status + headers + corpo). Escrita parcial NAO e' ambigua: o servidor nao recebeu a requisicao
// completa e o HTTP/1.1 nao a executa (o socket e' descartado em seguida).
inline TgTransport classifyTgRequest(size_t written, size_t expected, bool framed) {
   if (framed) {
      return TgTransport::Confirmed;
   }

   if (expected == 0 || written != expected) {
      return TgTransport::NotSent;
   }

   return TgTransport::Ambiguous;
}

// Nome do veredito no Serial (diagnostico).
inline const char *tgTransportName(TgTransport t) {
   switch (t) {
      case TgTransport::Confirmed:
         return "CONFIRMADO";
      case TgTransport::Ambiguous:
         return "AMBIGUO";
      case TgTransport::NotSent:
         break;
   }

   return "NAO_ENVIADO";
}

// Nota (retrocesso de 11/12/2026): a faixa de estado NAO e' mais publicada como EDICAO de uma
// mensagem-ancora - uma edicao nao notifica o grupo. Ver include/tg_maint.h (VisualBandOutcome) e
// docs/ETAPA13_CHECKLIST.md secao 20. A unica edicao que restou no firmware e' a reducao dos 36 h do aviso
// FALTA/RETORNO (achados F29/F35), feita por main.cpp::stickerAttemptEdit sobre Telegram::EditResult.

