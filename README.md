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
  `boot: FS total=917504 used=16384 livre=901120 | pending.bin=4 B (0 reg) | head=0 | gaps=0`
  (o arquivo tem 4 B = header `RDG2`; `used` fica em 16384 por ser alocado em blocos de 4 KiB).
- Linhas `[E][vfs_api.cpp]` no boot: restam apenas duas, `remove(): /state.tmp does not exists` e
  `remove(): /pending.tmp does not exists` - a limpeza de arquivo orfao quando nao ha nenhum, ou seja,
  o caso normal. Nao ha como silencia-las pelo firmware: o `log_e` do core Arduino 2.0.17 usa
  `log_printf` e nao passa por `esp_log_level_set`. As mensagens sobre `pending.bin` que apareciam no
  primeiro ensaio foram eliminadas (o arquivo passa a ser criado no boot).
- `PLATFORMIO_WORKSPACE_DIR=D:\PlatformIO\workspace` manda o build para
  `D:\PlatformIO\workspace\build\<env>`, e `MoniRes_ESP32` usa o mesmo `[env:esp32dev]`. O PlatformIO
  limpa o diretorio quando o `project.checksum` muda, mas nao alterne `-t upload` entre os dois
  projetos sem conferir qual `firmware.bin`/`littlefs.bin` sera gravado.

## Banner de boot

Toda inicializacao imprime a identidade da imagem em execucao antes de qualquer outra coisa, para que
um log de bancada possa ser ligado ao binario exato que o produziu (o MD5 muda com qualquer byte):

```text
==================================================================
 MoniDG_ESP32 - Etapa 6 - persistencia (state.bin + pending.bin)
 fw=1.6.1 dev=DG-01 plataforma=ESP32 build=Dec  8 2026 09:31:10
==================================================================
CHIP  : ESP32-D0WDQ6 rev 1 | 2 nucleos @ 240 MHz
FLASH : 8192 KiB | sketch 434064 B
SLOT  : app0 @0x010000 (1536 KiB, subtipo 0x10) | livre no slot 1138800 B
MD5   : 51c3269b304da22c5c70c70b2d24edf4
CORE  : Arduino 2.0.17 | ESP-IDF v4.4.7-dirty
MAC   : 24:62:AB:F0:71:B4
BOOT  : POWERON (1)
HEAP  : livre 341752 B | min 332032 B | total 366888 B
GPIO  : redeDisp=25 alimRede=26 offgrid=32 gerador=33 | active-high | inv=0000
TEMPO : amostra 100 ms | debounce 150 ms | estabilizacao 400..1000 ms
==================================================================
RELOGIO: sem NTP - timestamps em millis desta sessao
```

- `FIRMWARE_VERSION`, `DEVICE_ID` e `FIRMWARE_STAGE` ficam em `include/config.h`; a decisao definitiva
  de identidade e do `/ota` (nome do asset/repositorio) continua pendente
  (`docs/MIGRATION_DECISIONS.md`, item 6).
- O MAC sai na ordem do esptool/`WiFi.macAddress()`: o efuse guarda o valor little-endian, entao os
  bytes sao emitidos do menos significativo para o mais significativo.
- `FLASH` e o tamanho DETECTADO pelo chip (a unidade de bancada tem 8 MiB, embora a tabela aprovada
  ocupe 4 MiB - ver `docs/HARDWARE_OTA_DECISIONS.md`).
- `BOOT` traduz `esp_reset_reason()`; a classificacao completa (`ResetCause`/`BOOT_REASON_*`) chega
  com as etapas 9/12.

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
