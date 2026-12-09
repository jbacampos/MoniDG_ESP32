#pragma once

#include <Arduino.h>

// Etapa 12 - atualizacao remota (OTA).
//
// Protocolo `github_ota` do MoniRes sobre as APIs do core ESP32 (`Update`/HTTPClient no lugar do
// ESPhttpUpdate/BearSSL do ESP8266, que nao existem aqui). Duas portas de entrada, como na origem:
//
//   checkVersion() - rodado DURANTE o atendimento do /ota. Consulta a ultima release publicada e diz
//                    se ha versao posterior. NAO grava flash e NAO reinicia: um /ota sem versao nova
//                    responde com a verdade e o aparelho continua funcionando.
//   run()          - rodado no boot SEGUINTE, quando o pedido foi persistido. Baixa a imagem para a
//                    particao INATIVA e so troca o slot de boot quando tudo deu certo (Update.end).
//                    Qualquer falha mantem a imagem atual bootavel.
//
// O pedido e' consumido ANTES da tentativa (o chamador grava o estado), portanto uma falha de rede,
// do GitHub, do download ou da imagem nunca vira ciclo de reinicializacoes.
//
// TLS SEMPRE validado (CA propria em include/github_ota_ca.h). A unica excecao e' o modo de bancada
// (BENCH_OTA_URL), que aceita http:// de um servidor local e existe apenas para provar a troca de
// imagem; em campo esse valor e' vazio.
class Ota {
public:
   enum class VersionStatus : uint8_t {
      Unknown = 0, // rede/TLS/404/JSON/campos invalidos: nao foi possivel verificar
      UpToDate,    // tag publicada igual ou anterior a instalada (rascunho/pre-lancamento tambem)
      Newer,       // tag publicada e posterior, com o asset localizado: assetUrl preenchido
   };

   bool begin();

   // Consulta a ultima release. Nao baixa imagem nem grava flash. `force` (do "/ota force") dispensa a
   // COMPARACAO de versao: a release publicada e' aceita mesmo igual ou anterior a instalada
   // (reinstalacao de uma gravacao suspeita ou rollback). A tag ainda tem de ser valida e trazer o
   // asset - tag invalida, rascunho e pre-lancamento continuam barrados, com ou sem force.
   VersionStatus checkVersion(String &remoteVersion, String &assetUrl, bool force);

   // Baixa e instala a imagem de `url`. Retorna false em qualquer falha (a imagem atual continua
   // valendo). Em sucesso retorna true e o CHAMADOR grava o marcador de boot OTA e reinicia.
   bool run(const char *url);
};
