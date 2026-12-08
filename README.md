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
- Etapa 7: relogio e regras de timestamp. `TsKind` (`Epoch`/`SessionMillis`/`LostSession`) preservado:
  carimbos de uma sessao anterior sao rebaixados no boot (`include/session_lifecycle.h`) e a primeira
  referencia de relogio resolve a fila (a partir de `tbLogHead`) e os carimbos desta sessao, uma unica
  vez. `millis()` nunca vira epoch e um epoch nunca e inventado. **Validado em placa em 2026-12-08**
  (rebaixamento, sincronizacao e ordem, inclusive a conversao dos registros pre-sync exata ao
  milissegundo - ver `docs/TRACEABILITY.md`); NTP real depende do Wi-Fi da Etapa 8.
- Etapa 8: Wi-Fi nao bloqueante (`WiFiManager` + `credentials.h`), com `TEST_MODE` como unica chave de
  ambiente. **Validado em placa em 2026-12-08**: conexao real, NTP real, rede indisponivel e reconexao,
  com transicoes persistidas mesmo com a rede fora (ver `docs/TRACEABILITY.md`). Wi-Fi levou o firmware a
  51,6% do slot de 1,5 MiB.
- Firmware funcional ainda nao portado: nao ha MQTT, Telegram nem OTA.
  `src/main.cpp` e, nesta etapa, um alvo de bancada que persiste cada transicao confirmada, mostra a
  classificacao (`TsKind`) e a ordem dos instantes que serao publicados, e o estado da rede.
- Nenhuma credencial real deve ser copiada para este projeto ou versionada - ver "Credenciais".

## Credenciais (obrigatorio antes de compilar)

O repositorio **nao compila** sem `include/secrets.h`, que e ignorado pelo Git:

```powershell
Copy-Item include\secrets.h.example include\secrets.h   # depois preencha os valores reais
```

- Os valores usam placeholders `COLOQUE_...` no modelo. Enquanto algum valor do ambiente ativo for um
  placeholder, o firmware **nao tenta conectar** e o Serial avisa (`credencial=PENDENTE` no banner).
- A escolha teste/producao e uma unica chave em `include/config.h`: `TEST_MODE` (true = teste).
  `include/credentials.h` deriva todos os `ACTIVE_*` a partir dela; nenhum modulo escolhe ambiente.
- `TELEGRAM_REPO_TOKEN` (token do GitHub para o `/ota`) e independente de `TEST_MODE`.
- Nunca versione `include/secrets.h` (ja esta no `.gitignore`).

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
 MoniDG_ESP32 - Etapa 8 - Wi-Fi nao bloqueante
 fw=1.6.1 dev=DG-01 plataforma=ESP32 build=Dec  8 2026 12:20:36
==================================================================
CHIP  : ESP32-D0WDQ6 rev 1 | 2 nucleos @ 240 MHz
FLASH : 8192 KiB | sketch 818272 B
SLOT  : app0 @0x010000 (1536 KiB, subtipo 0x10) | livre no slot 1127872 B
MD5   : e03a731c3a787762398f54c4d10c63ad
CORE  : Arduino 2.0.17 | ESP-IDF v4.4.7-dirty
MAC   : 24:62:AB:F0:71:B4
BOOT  : POWERON (1)
HEAP  : livre 299412 B | min 289848 B | total 325044 B
GPIO  : redeDisp=25 alimRede=26 offgrid=32 gerador=33 | active-high | inv=0000
TEMPO : amostra 100 ms | debounce 150 ms | estabilizacao 400..1000 ms
REDE  : STA | ambiente=TESTE | ssid="DispIoT" | credencial=ok
==================================================================
[   645][E][vfs_api.cpp:182] remove(): /state.tmp does not exists or is directory
STATE: state.bin carregado.
[   659][E][vfs_api.cpp:182] remove(): /pending.tmp does not exists or is directory
HISTORICO: timestamps de sessao anterior marcados como LostSession.
STATE: timestamps persistidos rebaixados para LostSession.
REDE: conectando a "DispIoT" (ambiente TESTE)
[  1740] Entradas iniciais: rede=1 alim_rede=0 offgrid=0 gerador=1
[  1740] Estado persistido: rede=1 alim_rede=0 offgrid=0 gerador=1
STATE: head=0 gaps=0
[  1775] boot: RELOGIO sem referencia - timestamps em millis desta sessao (TsKind=SessionMillis)
[  1775] boot: wifi=CONNECTED ip=192.168.68.68 rssi=-60 dBm | ntp=0 | credencial=ok
[  1827] boot: FS total=917504 used=16384 livre=901120 | pending.bin=148 B (9 reg) | head=0 | gaps=0
[  2177] boot: hist[7] kind=Epoch ts=1796748675877 rede=1 alimRede=0 offgrid=0 gerador=0 reboot=0 ordem=ok
[  2210] boot: hist total=9 | head=0 | impressos=9 | fora-de-ordem=0
```

- `RELOGIO sem referencia` = nenhuma referencia de relogio ainda: todo carimbo novo sai como
  `SessionMillis`. Depois do primeiro sync a linha passa a `RELOGIO sincronizado - dd/mm/aaaa hh:mm`.
- `build=` e `MD5` mudam a cada compilacao (o banner embute `__DATE__`/`__TIME__`), portanto o exemplo
  acima identifica **um** binario: e assim que um log de bancada fica ligado a imagem exata que o
  produziu. O MD5 do build gravado no fim da Etapa 7 foi `64981dedb8560d7db5e51dc67db01562`.
- `hist[i]` mostra o `kind` e o `ts` que sera publicado (`Epoch` -> `value*1000+subsecond`; qualquer
  outro -> `sem-epoch`, nunca um epoch inventado), mais a checagem de ordem do arquivo inteiro
  (`fora-de-ordem=N`). A listagem e limitada a 16 registros.
- `tempo`/`hist` nao participam de decisao de estado: sao diagnostico, sem rede e sem escrita extra.

- `FIRMWARE_VERSION`, `DEVICE_ID` e `FIRMWARE_STAGE` ficam em `include/config.h`; a decisao definitiva
  de identidade e do `/ota` (nome do asset/repositorio) continua pendente
  (`docs/MIGRATION_DECISIONS.md`, item 6).
- O MAC sai na ordem do esptool/`WiFi.macAddress()`: o efuse guarda o valor little-endian, entao os
  bytes sao emitidos do menos significativo para o mais significativo.
- `FLASH` e o tamanho DETECTADO pelo chip (a unidade de bancada tem 8 MiB, embora a tabela aprovada
  ocupe 4 MiB - ver `docs/HARDWARE_OTA_DECISIONS.md`).
- `BOOT` traduz `esp_reset_reason()`; a classificacao completa (`ResetCause`/`BOOT_REASON_*`) chega
  com as etapas 9/12.

### Bancada do relogio sem Wi-Fi (Etapa 7)

Enquanto nao existe Wi-Fi (Etapa 8), o SNTP iniciado por `TimeSource::begin()` nao completa e todo
carimbo novo sai como `SessionMillis` - que e o comportamento correto. Para exercitar o caminho
pos-sincronizacao na bancada, `include/config.h` tem dois valores que **devem ficar em 0** em campo:

```cpp
constexpr uint32_t BENCH_EPOCH_SEED_S = 1765200000;   // epoch conhecido (2025-12-08 10:20 BRT)
constexpr uint32_t BENCH_EPOCH_SEED_DELAY_MS = 20000; // espera 20 s antes de semear
```

O seed nao altera o `TimeSource`: ele apenas torna `time()` valido, entao `update()` percorre o mesmo
caminho de um sync real (e o banner imprime uma linha `BENCH`). Roteiro para fechar o ultimo item do
aceite - a conversao dos registros **desta** sessao:

1. grave com os dois valores acima (`pio run -t upload --upload-port COMx`); o atraso pode ser maior
   (120 s dao folga para a acao manual) - a janela conta a partir do boot;
2. antes do seed, provoque uma mudanca real em GPIO25/26/32/33 (jumper do GPIO25 ao 3V3 e depois
   solte): cada transicao entra em `pending.bin` como `kind=SessionMillis ts=sem-epoch(millis=...)`;
3. no instante do seed a serial mostra `RELOGIO: sincronizado via semeacao de bancada` e
   `HISTORICO: timestamps de sessao convertidos para Epoch`;
4. o dump seguinte mostra os mesmos registros como `kind=Epoch ts=<epoch em ms>` com `ordem=ok`; a
   conversao tem de bater ao milissegundo com `epoch - (millisNoSync - millisDoEvento) / 1000`;
5. volte os dois valores para **0**, grave de novo e confirme que o banner nao tem linha `BENCH`.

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
`include/`. Compilar e executar:

```text
g++ -std=c++17 -Wall -Wextra -Iinclude test/host/test_logic.cpp -o test/host/test_logic.exe
test/host/test_logic.exe
```

Nesta maquina o unico compilador host funcional e o MinGW `g++` 5.1.0 que o PlatformIO instala (o
`clang++`/`g++` do sistema estao incompletos); ele precisa do proprio `bin` no `PATH` e aceita `c++1z`
em vez de `c++17`:

```powershell
$env:PATH = "$env:USERPROFILE\.platformio\packages\toolchain-gccmingw32\bin;" + $env:PATH
g++ -std=c++1z -Wall -Wextra -Iinclude test/host/test_logic.cpp -o test/host/test_logic.exe
.\test\host\test_logic.exe
```

Resultado atual: **475 verificacoes, 0 falhas** (440 da linha de base + 35 da suite
`testSessionLifecycle()` da Etapa 7). A suite de dimensionamento de `getUpdates()` e
compilada apenas quando `ArduinoJson` esta disponivel no include path do host (`-I<arduinojson>/src`).
Consulte `docs/TRACEABILITY.md` para hashes, escopo e pendencias.
