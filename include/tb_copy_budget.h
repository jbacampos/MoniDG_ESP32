#pragma once

#include <stddef.h>

// Politica de espaco para REESCREVER pending.bin, pura (sem Arduino, sem filesystem, sem alocacao) e
// coberta pelo harness host - mesmo padrao de include/tb_backoff.h e include/tg_poll_backoff.h.
//
// Por que existe: a reescrita do log (migracao do formato antigo de 12 B, saneamento de subsecond e
// conversao SessionMillis -> Epoch no primeiro sync NTP) NAO acontece no lugar. Ela grava um temporario
// (PENDING_TMP) AO LADO do original e so' depois o promove com rename(). Isso exige espaco para as DUAS
// copias simultaneamente.
//
// Com o orcamento antigo (512 KiB numa particao LittleFS de 896 KiB), um pending.bin acima de ~430 KiB
// nao cabia junto do temporario: a escrita falhava no meio do caminho - sem que o retorno fosse
// conferido - e o rename promovia um arquivo truncado, substituindo o historico integro. Duas defesas
// ficaram: o orcamento passou a 384 KiB (config.h) e a reescrita consulta esta politica ANTES de criar
// o temporario.
namespace tb_copy_budget {

// Margem de folga para os metadados do LittleFS, o state.tmp e um registro que chegue durante a copia.
constexpr size_t kMarginBytes = 4096U;

// Verdadeiro quando a particao comporta a copia completa com a margem.
//   totalBytes  - LittleFS.totalBytes()
//   usedBytes   - LittleFS.usedBytes()
//   sourceBytes - tamanho atual do pending.bin (cabecalho + registros)
inline bool fits(size_t totalBytes, size_t usedBytes, size_t sourceBytes) {
   if (totalBytes == 0 || usedBytes > totalBytes) {
      return false; // particao ausente ou contabilidade invalida: nunca reescrever
   }

   const size_t freeBytes = totalBytes - usedBytes;

   return freeBytes >= (sourceBytes + kMarginBytes);
}

} // namespace tb_copy_budget
