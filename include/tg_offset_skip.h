#pragma once

// Contingencia do getUpdates(): avançar o offset quando o lote NAO cabe no documento de parse.
//
// Por que existe (achado F26): o documento de parse e' dimensionado para o que o processamento LE
// (include/tg_updates.h: 5 itens, textos de 48 B). Se o lote nao couber - mensagem longa no grupo ou
// erro de alocacao no heap fragmentado -, deserializeJson() falha e o offset NAO avanca: o mesmo lote
// volta em todo poll e /s, /reboot, /ota e /help ficam inalcancaveis ate' o Telegram expirar o update
// (~24 h). A saida e' reler o MESMO corpo com um filtro minimo (apenas result[i].update_id), avancar o
// offset alem do lote e registrar que os comandos daquele lote foram perdidos.
//
// Achado F38 (22/12/2026): o offset era int32_t. Um update_id acima de INT32_MAX (2.147.483.647) era
// IGNORADO pelo avanco (`id < INT32_MAX`) e pela contingencia abaixo, entao o mesmo lote 
// (/s + /ota) era reentregue e reexecutado a cada poll (~22 s) para sempre, dentro da mesma sessao.
// O offset passou a ser int64_t em toda a cadeia (RAM + persistido), com duas regras puras novas:
// updateOffsetAdvance() (avanco monotono sem teto de 32 bits) e updateIsNew() (anti-replay: um update
// so' executa comando se ainda nao estava confirmado no inicio do lote).
//
// Fica num header proprio (e nao em tg_updates.h) porque tg_updates.h e' a copia da origem descrita em
// docs/TRACEABILITY.md: a parte nova nao pode alterar aquele arquivo. Puro e host-testavel, como o
// resto: as capacidades e a forma do filtro sao as do firmware real, nao uma copia do teste.

#include <ArduinoJson.h>
#include <stdint.h>

// Mesmo limite do poll (`limit=5` em Telegram::update()).
constexpr uint8_t TG_OFFSET_SKIP_MAX_ITEMS = 5;

// Documento minimo: somente `result[]` com `update_id` por item.
constexpr size_t TG_OFFSET_SKIP_DOC_CAPACITY =
   JSON_OBJECT_SIZE(1) + JSON_ARRAY_SIZE(TG_OFFSET_SKIP_MAX_ITEMS) + TG_OFFSET_SKIP_MAX_ITEMS * JSON_OBJECT_SIZE(1);

// Forma do filtro (`result[0].update_id`) mais as chaves e uma margem para o alocador.
constexpr size_t TG_OFFSET_SKIP_FILTER_CAPACITY =
   JSON_OBJECT_SIZE(1) + JSON_ARRAY_SIZE(1) + JSON_OBJECT_SIZE(1) + JSON_STRING_SIZE(6) /* "result" */ +
   JSON_STRING_SIZE(9) /* "update_id" */ + 32;

// Filtro que mantem APENAS result[i].update_id. `filter` precisa ser o objeto raiz de um documento que
// sobreviva a desserializacao.
inline void buildOffsetOnlyFilter(JsonObject filter) {
   filter["result"][0]["update_id"] = true;
}

// Avanco monotono do offset apos UM update (achado F38): devolve `updateId + 1` quando o update e'
// mais novo que tudo o que ja' foi confirmado, e o proprio `currentOffset` nos demais casos (id
// invalido, lote fora de ordem ou reentrega). Sem teto de 32 bits: ids acima de INT32_MAX avancam
// normalmente - era exatamente esse descarte que travava o cursor em 22/12/2026. Um id em INT64_MAX
// nunca avanca (`id + 1` estouraria); nao e' um id realista de update do Telegram.
inline int64_t updateOffsetAdvance(int64_t currentOffset, int64_t updateId) {
   if (updateId <= 0 || updateId >= INT64_MAX) {
      return currentOffset;
   }

   const int64_t next = updateId + 1;

   return (next > currentOffset) ? next : currentOffset;
}

// Anti-replay (achado F38): verdadeiro quando o update ainda NAO estava confirmado no inicio do lote.
// A semantica do getUpdates e' "offset N = proximos updates com id >= N": um id menor que o offset do
// inicio do lote ja' foi processado (e, desde a correcao, persistido), portanto um lote reentregado
// nao pode reexecutar o comando. Com offset 0 (nada conhecido ainda) todo id positivo e' novo.
inline bool updateIsNew(int64_t offsetBeforeBatch, int64_t updateId) {
   if (updateId <= 0) {
      return false;
   }

   return updateId >= offsetBeforeBatch;
}

// Proximo offset (`update_id + 1`) do item mais novo do lote, ou 0 quando nenhum id e' aproveitavel.
// Ids <= 0 sao ignorados; ids grandes NAO (achado F38 - antes, todo id acima de INT32_MAX - 1 era
// descartado e a contingencia devolvia 0, mantendo o lote preso para sempre).
inline int64_t maxUpdateOffset(const JsonArray &items) {
   int64_t best = 0;

   for (JsonObject update : items) {
      best = updateOffsetAdvance(best, update["update_id"].as<int64_t>());
   }

   return best;
}
