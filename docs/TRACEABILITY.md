# Rastreabilidade Monitora_DG -> MoniDG_ESP32

Linha de base: hashes SHA-256 dos arquivos de origem foram capturados fora do repositorio em
`%TEMP%\Monitora_DG_pre_migration_sha256.txt` antes da criacao deste projeto. A linha de base inclui
o conteudo local nao commitado, mas exclui credenciais e artefatos locais. `Monitora_DG` nao foi
alterado por esta etapa.

| Area/arquivo de origem | Destino previsto | Etapa | Criterio |
|---|---|---:|---|
| `include/types.h`, `input_group.h`, politicas puras | mesmos headers ou organizacao documentada | 4 | testes host e hashes; sem mudanca de semantica |
| `include/config.h`, `input_monitor.*` | configuracao/pinos ESP32 e aquisicao | 2/5 | GPIO aprovado; debounce e snapshot composto |
| `state_store.*`, `tb_queue.*` | persistencia LittleFS ESP32 | 6 | interrupcao, cauda parcial, rename, sem format automatico |
| `time_source.*` | APIs de tempo ESP32 | 7 | `TsKind` e instantes originais preservados |
| `wifi_manager.*` | conectividade ESP32 | 8 | GPIO continua operando sem rede |
| `telemetry.*` | MQTT/TLS ThingsBoard | 9 | fila, payload, heartbeat e ordem preservados |
| `telegram.*`, `telegram_notifier.*` | HTTPS/TLS, comandos e notificacoes | 10/11 | autorizacao, fases, IDs, backoff e textos preservados |
| `ota.*` | OTA ESP32 | 12 | particoes, integridade, rollback e teste real |
| `test/host/test_logic.cpp`, `TESTES.md` | testes host e matriz de bancada | 4/13 | suites aprovadas e evidencia registrada |

## Inspiracao da referencia MoniRes_ESP32

Adotam-se a separacao em etapas, documentos de decisao/rastreabilidade, compilacao em cada etapa e
projeto irmao com Git proprio. Nao se copiam automaticamente placa, pinos, APIs especificas, tabela
de particoes ou decisoes de persistencia do MoniRes: o Monitora_DG tem requisitos e arquitetura
proprios. Credenciais da referencia nao foram consultadas nem copiadas.

## Etapa 1 - arquivos criados

- `.gitignore`, `.clang-format`, `platformio.ini`, `src/main.cpp`, `README.md`.
- `docs/MIGRATION_DECISIONS.md` e este mapa.
- Nenhum codigo funcional ou segredo do projeto de origem foi copiado nesta etapa.

## Etapa 4 — logica independente de hardware

Arquivos copiados byte a byte, sem alterar a origem, para `include/`:
`types.h`, `input_group.h`, `tg_maint.h`, `sticker_maint.h`, `status_msg.h`, `tg_commands.h`,
`env_tag.h`, `ota_asset.h`, `ota_body.h` e `state_store.h`; o harness original foi copiado para
`test/host/test_logic.cpp`. SHA-256 de cada par origem/destino conferidos em 2026-11-27 e iguais.

O conjunto mantem os tipos/estados, timestamps, filas e helpers testados pelo harness. Alguns headers
(por exemplo `state_store.h`, `ota_asset.h` e `ota_body.h`) estao adiantados em relacao a etapas de
integracao, mas sao incluidos diretamente pelo teste original; foram copiados sem edicao para que o
mesmo harness possa ser verificado sem criar substitutos ou alterar os testes. Nada de `src/` do
firmware, configuracao/segredos ou APIs ESP8266 foi portado nesta etapa.

### Validacao e limitacoes registradas

- Harness host copiado sem mudancas. O teste declara executar tambem migracao de estado e politicas
  OTA; portanto ele excede a fronteira estrita de logica da Etapa 4, mas suas dependencias puras estao
  presentes na copia.
- Sintaxe compilada com `xtensa-esp32-elf-g++ -std=c++17 -Wall -Wextra -fsyntax-only`: sucesso.
  Isto e apenas verificacao pelo compilador cruzado; nao executa o harness.
- A primeira tentativa com o MinGW `g++` 5.1.0 empacotado pelo PlatformIO nao funcionou: o
  `cc1plus.exe` terminou com codigo Windows `-1073741515` (runtime/dependencia ausente). O binario
  preexistente na origem nao foi executado nem sobrescrito.
- **Execucao host posteriormente concluida pelo responsavel do projeto** em MSYS2/UCRT64, conforme
  saida compartilhada: `g++ -std=c++17 -Wall -Wextra -Iinclude test/host/test_logic.cpp -o
  test/host/test_logic.exe`, seguido da execucao do binario no projeto novo. Resultado: **436
  verificacoes, 0 falhas**, `OK: toda a logica pura passou.`; as seis migracoes (60, 68, 76, 84, 120
  e 636 B para 764 B) tambem foram aprovadas. A sessao MSYS2 nao estava acessivel a este agente; o
  resultado e registrado com base na saida fornecida pelo responsavel, nao reproduzido localmente.
- As listas `ADJECTIVES` (94), `FAILURE_VERBS` (17) e `RETURN_VERBS` (17), bem como o algoritmo
  Fisher–Yates por ciclo (`nextIndex`/`shuffle`), permanecem no `src/telegram_notifier.cpp` original;
  nao foram transcritos nem copiados para uma segunda implementacao nesta etapa. A logica depende de
  `TelegramNotifier`, Arduino e APIs ESP8266. Preservacao por nao edicao da origem foi mantida, mas
  portar e testar essa selecao sem duplicacao requer extracao compartilhada durante a adaptacao do
  notifier, com comparacao das listas e teste de cobertura sem repeticao por ciclo.
- Nenhuma divergencia de conteudo nos arquivos copiados; hashes SHA-256 coincidem. Sem alteracoes de
  comportamento introduzidas nesta etapa.

## Etapa 5 — aquisicao GPIO ESP32

- `include/config.h` substitui aliases ESP8266 por GPIO25/26/32/33, com active-high, inversoes
  individuais configuraveis e os intervalos originais (100/150/400/1000 ms).
- `include/input_monitor.h` e `src/input_monitor.cpp` implementam a camada `pinMode(INPUT)` /
  `digitalRead()` no ESP32 e mantem `InputGroup` como portao do snapshot composto. A funcao pura
  `inputLogicalLevel()` torna a inversao host-testavel.
- `src/main.cpp` inicializa o monitor, amostra a cada 100 ms e so loga transicoes quando os quatro
  canais estao settled. Apos timeout de estabilizacao, o primeiro snapshot composto assentado e
  baseline de boot, nao transicao.
- A placa/pinagem foi aprovada pelo responsavel em 2026-11-28. Build PlatformIO passou; harness host
  executado nesta etapa: **440 verificacoes, 0 falhas** (inclui quatro combinacoes de polaridade).
- Nao houve teste de bancada: confirmar nivel/tensao, polaridade, estado desconectado, ruido, boot e
  debounce com a placa/interface reais antes de ligar sinais de campo. Pinos de strapping, flash,
  UART e entrada-only nao foram usados.