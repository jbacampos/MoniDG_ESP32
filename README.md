# MoniDG_ESP32

Projeto independente para a conversao do `Monitora_DG` (ESP8266) para ESP32.
O projeto original permanece como referencia e nao deve ser editado por esta migracao.

## Estado

- Etapa 1: estrutura independente, configuracao PlatformIO inicial e rastreabilidade.
- Etapa 2: placa (ESP32 DevKit V1/WROOM-32) e pinagem aprovadas; tabela OTA aplicada ao build
  apenas na Etapa 6, ainda sem ensaio de OTA/rollback em placa.
- Etapa 4: headers de logica pura e harness host copiados; **440 verificacoes, 0 falhas**
  (inclui as seis migracoes de `state.bin`). A selecao aleatoria do Telegram continua pendente
  de extracao/teste (`docs/TRACEABILITY.md`).
- Etapa 5: aquisicao GPIO ESP32 (GPIO25/26/32/33) com debounce e snapshot composto. Testes de
  bancada ainda pendentes.
- Etapa 6: persistencia `state.bin` (temporario + rename) e `pending.bin` (append-only, cabecalho
  `RDG2`, reparo de cauda parcial, migracao de formato legado) sobre o LittleFS do ESP32, com a
  tabela de particoes aprovada. **Build passou; FS de 896 KiB gravado e montado na placa real em
  2026-12-08** (`pio run -t upload` + `pio run -t uploadfs`; `state.bin` sobreviveu ao reset - ver
  `docs/TRACEABILITY.md`). Pendente de bancada: queda de energia, falta de espaco, montagem falha.
- Firmware funcional ainda nao portado: nao ha Wi-Fi, MQTT, Telegram nem OTA.
  `src/main.cpp` e, nesta etapa, um alvo de bancada que persiste cada transicao confirmada.
- Nenhuma credencial real deve ser copiada para este projeto ou versionada.

## Build e gravacao

```text
pio run -d "D:\João\OneDrive\Documentos\Arduino\MoniDG_ESP32"
```

Na primeira gravacao de uma placa nova (ou depois de trocar a tabela de particoes) o sistema de
arquivos precisa ser enviado uma vez:

```text
pio run -t upload
pio run -t uploadfs
```

O firmware **nunca** formata o LittleFS automaticamente: se a montagem falhar, a persistencia fica
desativada, o Serial avisa e o monitoramento dos GPIOs continua. `.pio/` e local a cada computador e
fica fora do Git (neste ambiente o diretorio de build e `D:\PlatformIO\workspace\build`).

### `uploadfs` e o LittleFS (verificado na bancada)

Gravar so o firmware (`pio run -t upload`) **nao cria** o LittleFS: a particao `spiffs`
(`0x310000`) fica sem filesystem valido, `LittleFS.begin(false)` falha e o aparelho roda sem
persistencia (o Serial imprime `ERRO: falha ao montar LittleFS`). O firmware nunca formata sozinho,
entao o sistema de arquivos tem de ser enviado uma vez:

```text
pio run -t upload --upload-port COM8
pio run -t uploadfs --upload-port COM8
```

- Se aparecer `Could not open COM8 ... PermissionError(13, 'Acesso negado')`, ha um monitor serial
  aberto segurando a porta (monitor do VS Code/PlatformIO); feche-o e repita.
- Boot correto depois do `uploadfs` (ESP32-D0WDQ6, 2026-12-08):
  `[483] boot: FS total=917504 used=16384 livre=901120 | pending=0 reg | head=0 | gaps=0`.
- As linhas `[E][vfs_api.cpp:105] open(): /littlefs/... does not exist, no permits for creation` vem
  do proprio core ESP32 (`exists()`/`open()` em arquivo que ainda nao existe). Sao ruido de log, nao
  falha: `state.bin` e criado no primeiro boot e `pending.bin` no primeiro `append`.
- `PLATFORMIO_WORKSPACE_DIR=D:\PlatformIO\workspace` manda o build para
  `D:\PlatformIO\workspace\build\<env>`, e `MoniRes_ESP32` usa o mesmo `[env:esp32dev]`. O PlatformIO
  limpa o diretorio quando o `project.checksum` muda, mas nao alterne `-t upload` entre os dois
  projetos sem conferir qual `firmware.bin`/`littlefs.bin` sera gravado.

## Particoes

`partitions.csv` (4 MiB, aprovada em `docs/HARDWARE_OTA_DECISIONS.md`): NVS 20 KiB, otadata 8 KiB,
`app0`/`app1` de 1,5 MiB, `spiffs` (LittleFS) de 896 KiB e 64 KiB finais reservados. O nome/subtipo
`spiffs` e obrigatorio no core Arduino 2.0.17 - e o label que `LittleFS.begin()` monta por padrao.

## Contrato funcional a preservar

Quatro entradas digitais formam um snapshot composto, confirmado apenas quando todas as entradas
terminaram o debounce. Mudancas confirmadas sao persistidas antes de qualquer operacao de rede.
ThingsBoard conserva a telemetria e a fila historica; Telegram atende somente os eventos de
`redeDisponivel`, comandos e mensagens visuais documentadas na linha de base.

A persistencia permanece sem CRC e sem slots A/B nesta versao: `state.bin` via temporario + rename,
`pending.bin` append-only. `TsKind` distingue `Epoch`, `SessionMillis` e `LostSession`; `millis()`
nunca e tratado como Unix epoch. GPIOs continuam monitorados mesmo com rede ou armazenamento
indisponivel.

## Testes

O harness host copiado esta em `test/host/test_logic.cpp`; os fontes puros correspondentes estao em
`include/`. Compilar e executar (exige um compilador host - o projeto usa `g++`/`clang++`; nesta
maquina so ha `clang++` sem o SDK da Microsoft, portanto o binario ja compilado foi reexecutado):

```text
g++ -std=c++17 -Wall -Wextra -Iinclude test/host/test_logic.cpp -o test/host/test_logic.exe
test/host/test_logic.exe
```

Resultado atual: **440 verificacoes, 0 falhas**. A suite de dimensionamento de `getUpdates()` e
compilada apenas quando `ArduinoJson` esta disponivel no include path do host (`-I<arduinojson>/src`).
Consulte `docs/TRACEABILITY.md` para hashes, escopo e pendencias.
