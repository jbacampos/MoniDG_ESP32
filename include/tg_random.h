#pragma once

// Listas e rotacao aleatoria das mensagens do Telegram, PURAS e compartilhadas.
//
// Por que este header existe (pendencia de aceite da Etapa 4): as 94 qualidades, os 17 verbos de falha
// e os 17 de retorno, mais o Fisher-Yates por ciclo, viviam SO dentro do `telegram_notifier.cpp` do
// ESP8266 - sem teste host e sem como provar que "nao repete dentro do ciclo". Aqui o conteudo e o
// algoritmo sao os mesmos, porem puros: o gerador de aleatoriedade entra por parametro (template), de
// modo que o harness host exercita a regra com um RNG deterministico e o firmware passa `random()`.
//
// CONTEUDO PRESERVADO INTEGRALMENTE. Nao editar as listas: qualquer alteracao muda os textos enviados.

#include <stddef.h>

constexpr size_t TG_ADJECTIVE_COUNT = 94;
constexpr size_t TG_FAILURE_VERB_COUNT = 17;
constexpr size_t TG_RETURN_VERB_COUNT = 17;

static constexpr const char *TG_ADJECTIVES[] = {
   "abnegado", "adamantino", "afável", "aguerrido", "altruísta", "aquilatado", "arguto", "astuto",
   "atilado", "austero", "benevolente", "benemérito", "brioso", "carismático", "cavalheiresco",
   "circunspecto", "conciliador", "consciencioso", "conspícuo", "competente", "cordato", "culto",
   "dedicado", "denodado", "desassombrado", "destemido", "determinado", "devotado", "digno", "diligente",
   "distinto", "douto", "egrégio", "eminente", "escorreito", "equilibrado", "erudito", "escrupuloso",
   "esforçado", "estoico", "exemplar", "exímio", "fidalgo", "galhardo", "generoso",
   "honrado", "idôneo", "ilustrado", "ilustre", "impávido", "impoluto", "incansável", "incorruptível",
   "indômito", "inabalável", "inatacável", "inquebrantável", "insigne", "intemerato",
   "intrépido", "íntegro", "judicioso", "laborioso", "laudável", "lhano", "literato", "luminar",
   "magnânimo", "meritório", "meticuloso", "notável", "operoso", "percuciente", "perseverante",
   "perspicaz", "ponderado", "preclaro", "prestigioso", "prestimoso", "probo", "proficiente",
   "prudente", "resoluto", "respeitável", "sábio", "sagaz", "sensato", "sereno", "tenaz", "valoroso",
   "venerando", "versado", "virtuoso", "zeloso"
};

static constexpr const char *TG_FAILURE_VERBS[] = {
   "adverte", "apercebeu-se", "aponta", "assinala", "atesta", "cientifica",
   "consigna", "constatou", "identificou", "lamenta", "observa", "previne",
   "registra", "relata", "ressalta", "salienta", "verificou"
};

static constexpr const char *TG_RETURN_VERBS[] = {
   "anuncia", "assegura", "avisa", "comemora", "comunica", "confirma",
   "declara", "divulga", "faz saber", "garante", "informa", "notifica",
   "participa", "proclama", "reporta", "torna público", "tranquiliza"
};

static_assert(sizeof(TG_ADJECTIVES) / sizeof(TG_ADJECTIVES[0]) == TG_ADJECTIVE_COUNT, "lista de qualidades mudou");
static_assert(sizeof(TG_FAILURE_VERBS) / sizeof(TG_FAILURE_VERBS[0]) == TG_FAILURE_VERB_COUNT, "lista de verbos de falha mudou");
static_assert(sizeof(TG_RETURN_VERBS) / sizeof(TG_RETURN_VERBS[0]) == TG_RETURN_VERB_COUNT, "lista de verbos de retorno mudou");

// Fisher-Yates sobre `order` (que precisa conter 0..count-1 antes da primeira chamada). `rng` recebe
// n e devolve um inteiro em [0, n). O mesmo algoritmo da origem, sem depender do Arduino.
template <typename Rng>
inline void tgShuffle(int *order, size_t count, Rng &rng) {
   if (count < 2) {
      return;
   }

   for (size_t i = count - 1; i > 0; --i) {
      const size_t j = static_cast<size_t>(rng(static_cast<long>(i + 1)));
      const int temp = order[i];
      order[i] = order[j];
      order[j] = temp;
   }
}

// Proximo indice do ciclo: quando a posicao chega ao fim, a ordem e' reembaralhada e um novo ciclo
// comeca. Garante que nenhum item se repete antes de todos os outros terem sido usados.
template <typename Rng>
inline int tgNextCycleIndex(int *order, size_t count, size_t &position, Rng &rng) {
   if (position >= count) {
      tgShuffle(order, count, rng);
      position = 0;
   }

   return order[position++];
}
