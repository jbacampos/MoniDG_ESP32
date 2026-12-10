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

// Veredito de uma EDICAO de mensagem, espelhando Telegram::EditResult sem depender de <Arduino.h> (o
// harness host nao compila a camada de rede).
enum class TgEditVerdict : uint8_t { Edited, AlreadyText, Gone, Failed };

// O que a edicao significa para a mensagem-ancora do espelho de estado.
enum class TgEditOutcome : uint8_t {
   Applied, // o chat ja' mostra o texto novo (editada agora ou ja' estava assim)
   Lost,    // a mensagem-ancora nao existe mais: e' preciso criar outra
   Retry    // falha transitoria (transporte, 5xx, 429): a fila e' mantida para depois
};

inline TgEditOutcome tgEditOutcome(TgEditVerdict v) {
   switch (v) {
      case TgEditVerdict::Edited:
      case TgEditVerdict::AlreadyText:
         return TgEditOutcome::Applied;
      case TgEditVerdict::Gone:
         return TgEditOutcome::Lost;
      case TgEditVerdict::Failed:
         break;
   }

   return TgEditOutcome::Retry;
}

// Como o espelho de estado (faixa dos LEDs) entra no chat sem duplicar mensagem (achado F34).
//
// Enquanto existir a mensagem-ancora desta sessao, TODA atualizacao e' uma edicao: repetir uma edicao
// depois de um resultado ambiguo e' seguro (o chat continua com uma unica faixa, no mesmo lugar). Criar
// outra mensagem so' quando nao ha' ancora (a primeira faixa depois do boot ou uma ancora perdida) - e no
// modelo antigo ("envia nova + apaga a anterior") cada timeout deixava uma faixa orfa no chat.
enum class VisualPublishStep : uint8_t {
   Edit,   // atualiza a faixa existente (idempotente)
   Create, // nao ha' ancora valida: cria a unica faixa desta sessao
   Retry   // falha transitoria: mantem a fila e tenta depois
};

inline VisualPublishStep visualPublishStep(bool anchorKnown) {
   return anchorKnown ? VisualPublishStep::Edit : VisualPublishStep::Create;
}
