#pragma once

// ============================================================================
//  Selecao central de credenciais (Etapa 8)
//
//  Este e o UNICO lugar do projeto que escolhe entre producao e teste. Tudo
//  deriva de TEST_MODE (config.h), que e a chave unica herdada do Monitora_DG:
//  nenhum modulo decide ambiente por conta propria, apenas consome os ACTIVE_*
//  definidos aqui.
//
//  Os valores brutos ficam em include/secrets.h (unico arquivo de credenciais),
//  que NAO e versionado (modelo: include/secrets.h.example). O repositorio
//  compila apenas depois de esse arquivo existir: copie o modelo e preencha.
//
//  Este header NAO inicializa hardware, rede nem filesystem: apenas expoe
//  constantes constexpr derivadas de TEST_MODE + secrets.h.
// ============================================================================

#include <stddef.h>

#include "config.h"
#include "env_tag.h"
#include "secrets.h"

// -----------------------------------------------------------------------------
// Selecao (env_tag.h: selectCredential e envTagForMode)
// -----------------------------------------------------------------------------

constexpr const char *ACTIVE_WIFI_SSID = selectCredential(TEST_MODE, WIFI_SSID_PROD, WIFI_SSID_TEST);
constexpr const char *ACTIVE_WIFI_PASSWORD = selectCredential(TEST_MODE, WIFI_PASSWORD_PROD, WIFI_PASSWORD_TEST);

constexpr const char *ACTIVE_TB_ACCESS_TOKEN = selectCredential(TEST_MODE, TB_ACCESS_TOKEN_PROD, TB_ACCESS_TOKEN_TEST);

constexpr const char *ACTIVE_TELEGRAM_BOT_TOKEN = selectCredential(TEST_MODE, TELEGRAM_BOT_TOKEN_PROD, TELEGRAM_BOT_TOKEN_TEST);
// Chat principal (grupo): recebe os avisos de FALTA/RETORNO e a faixa de transicao (achado F41).
constexpr const char *ACTIVE_TELEGRAM_CHAT_ID = selectCredential(TEST_MODE, TELEGRAM_CHAT_ID_PROD, TELEGRAM_CHAT_ID_TEST);
// Chat ADMIN do MESMO bot: comandos administrativos e aviso de boot. Enquanto for igual ao principal
// (ou placeholder/vazio), o firmware roda em modo legado - o principal aceita comandos (achado F41).
constexpr const char *ACTIVE_TELEGRAM_ADMIN_CHAT_ID =
   selectCredential(TEST_MODE, TELEGRAM_ADMIN_CHAT_ID_PROD, TELEGRAM_ADMIN_CHAT_ID_TEST);

// Tag do ambiente ativo, persistido em ENV_TAG_FILE (Etapa 9) para que um store gravado sob o
// outro ambiente nunca seja consumido aqui (ver env_tag.h).
constexpr uint8_t ACTIVE_ENV_TAG = envTagForMode(TEST_MODE);

// Host e porta do broker sao unicos para os dois ambientes (MQTT sobre TLS). Nao existe porta
// 1883: texto puro nunca e usado.
static_assert(TB_PORT == 8883, "TB_PORT deve ser 8883 (MQTT sobre TLS)");

// -----------------------------------------------------------------------------
// Credenciais pendentes
//
// O arquivo de segredos e entregue com placeholders "COLOQUE_..." para que o projeto compile antes
// de o usuario informar os valores reais. Enquanto isso a comunicacao NAO tenta conectar e o Serial
// avisa - em vez de ficar tentando indefinidamente com um valor invalido.
// -----------------------------------------------------------------------------

constexpr bool hasPlaceholderPrefix(const char *value) {
   constexpr char kPrefix[] = "COLOQUE_";

   if (value == nullptr) {
      return true;
   }

   for (size_t i = 0; kPrefix[i] != '\0'; ++i) {
      if (value[i] != kPrefix[i]) {
         return false;
      }
   }

   return true;
}

constexpr bool wifiCredentialsPending() {
   return ACTIVE_WIFI_SSID[0] == '\0' || hasPlaceholderPrefix(ACTIVE_WIFI_SSID);
}

constexpr bool tbTokenPending() {
   return ACTIVE_TB_ACCESS_TOKEN[0] == '\0' || hasPlaceholderPrefix(ACTIVE_TB_ACCESS_TOKEN);
}

// O bot do Telegram so e consultado quando token e chat autorizado existem. Sem eles o firmware
// segue normalmente (monitoramento, historico e fila).
constexpr bool telegramCredentialsPending() {
   return ACTIVE_TELEGRAM_BOT_TOKEN[0] == '\0' || hasPlaceholderPrefix(ACTIVE_TELEGRAM_BOT_TOKEN) || ACTIVE_TELEGRAM_CHAT_ID[0] == '\0' ||
          hasPlaceholderPrefix(ACTIVE_TELEGRAM_CHAT_ID);
}

// Nome do arquivo de segredos, para as mensagens de Serial. Existe apenas um arquivo para os dois
// ambientes.
constexpr const char *activeSecretsFileName() {
   return "include/secrets.h";
}
