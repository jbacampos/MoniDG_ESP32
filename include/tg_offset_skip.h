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

// Proximo offset (`update_id + 1`) do item mais novo do lote, ou 0 quando nenhum id e' aproveitavel.
//
// Ids <= 0 e ids acima de INT32_MAX - 1 sao ignorados: o offset persistido e' int32_t, e converter um
// valor fora da faixa produziria um numero negativo (que faria o poll pedir um offset invalido).
inline int32_t maxUpdateOffset(const JsonArray &items) {
   int64_t best = 0;

   for (JsonObject update : items) {
      const int64_t id = update["update_id"].as<int64_t>();

      if (id <= 0 || id > static_cast<int64_t>(INT32_MAX) - 1) {
         continue;
      }

      if ((id + 1) > best) {
         best = id + 1;
      }
   }

   return (best > 0) ? static_cast<int32_t>(best) : 0;
}
