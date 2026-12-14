# Decisoes de hardware e OTA — MoniDG_ESP32

- Etapa: 2 — placa e pinagem aprovadas pelo responsavel em 2026-11-28; verificacao eletrica de
  bancada ainda pendente. Etapa 6 — tabela aplicada ao build (`partitions.csv`); ensaio de OTA e
  rollback em placa continua pendente.
- Data: 2026-11-27.
- Escopo: placa, quatro entradas digitais, niveis/inversoes, reset e particionamento OTA/LittleFS.
- Fonte funcional dos sinais: `D:\João\OneDrive\Documentos\Arduino\Monitora_DG\include\config.h` (somente leitura).

## Placa

**Aprovado:** ESP32 DevKit V1 com modulo ESP32-WROOM-32, alvo PlatformIO `esp32dev`, flash SPI de
4 MiB. Esta e a placa informada pelo responsavel pelo projeto. A capacidade de flash deve ser
confirmada na unidade fisica (marcacao do modulo/ensaio); clones DevKit podem variar.

**Medido na unidade fisica (2026-12-08):** o esptool detectou **8 MiB** (`Manufacturer c8`,
`Device 4017`) e o firmware reporta `FLASH : 8192 KiB`. A tabela aprovada de 4 MiB continua correta e
integralmente utilizavel - ela ocupa a metade inferior do chip -, mas 4 MiB ficam reservados e sem uso.
Aproveitar esse espaco (LittleFS maior, slots de app maiores ou uma particao de `coredump`) exige nova
aprovacao de tabela e nao foi feito.

Alimentar a placa pela entrada USB ou por uma fonte regulada adequada ao pino 5V/VIN conforme a
revisao da placa. Todos os sinais externos devem compartilhar GND com o ESP32. GPIOs do ESP32 sao
logica de 3,3 V e **nao toleram 5 V**: entradas de sensores/contatos de campo exigem interface
adequada (optoacoplador, transistor ou divisor dimensionado) se puderem exceder 3,3 V. Nao ligar
sinais de rede eletrica diretamente aos GPIOs.

## Entradas e pinagem aprovada

Os nomes e a ordem abaixo preservam `PowerState` e a configuracao funcional do ESP8266. Os quatro
sinais continuam **normalizados logicamente como active-high**: `true` sempre significa "este estado
esta presente", qualquer que seja o nivel eletrico. A **interface de campo mudou** do rele mecanico
(fechado -> 3,3 V no GPIO) para **optoacopladores PC817C**, que entregam 3,3 V quando **nao** ha tensao
na entrada - ou seja, a interface eletrica e' **ACTIVE-LOW**: 220 V presente -> GPIO LOW -> `true`;
220 V ausente -> GPIO HIGH -> `false`. Por isso **as quatro inversoes estao em `true`** em
`include/config.h`, aplicadas num unico ponto: `inputLogicalLevel()` (`include/input_group.h`), usada
por `InputMonitor::readLevels()`. `PowerState`, o debounce, o snapshot composto, a carencia, o Telegram
e o ThingsBoard continuam operando no nivel normalizado, e `state.bin`/`pending.bin` guardam o estado
logico - sem migracao.

A interface eletrica externa deve fornecer nivel definido nos dois estados (o PC817C precisa da
polarizacao/terminacao que garanta HIGH e LOW reais). Manter `INPUT` sem pull interno: o pull-down
fraco do chip (~45 kOhm) nao vence a saida do modulo e foi descartado por nao acrescentar nada aqui.

| Ordem/estado | GPIO ESP32 | Estado logico `true` | Inversao |
|---|---:|---|---|
| `redeDisponivel` (`PIN_REDE_DISP`) | GPIO25 | rede disponivel | sim (`true`) - nivel LOW |
| `alimentacaoRede` (`PIN_ALIM_REDE`) | GPIO26 | carga alimentada pela rede | sim (`true`) - nivel LOW |
| `alimentacaoOffgrid` (`PIN_ALIM_OFFGRID`) | GPIO32 | carga alimentada pelo off-grid | sim (`true`) - nivel LOW |
| `alimentacaoGerador` (`PIN_ALIM_GERADOR`) | GPIO33 | carga alimentada pelo gerador | sim (`true`) - nivel LOW |

GPIO25/26/32/33 sao GPIOs de entrada/saida utilizaveis e nao sao pinos de strapping de boot do
ESP32 classico. Nao usar GPIO6–11 (flash), GPIO0/2/5/12/15 (strapping), GPIO1/3 (UART de
programacao/log) ou GPIO34–39 (somente entrada, sem pull interno) para esta alocacao. Os pinos
propostos nao incorporam resistores de pull nem isolacao; o circuito real ainda precisa ser
verificado contra ruido, tensao, polaridade e falha/desconexao dos sensores.

## LEDs indicadores

Quatro LEDs no painel espelham o estado de energia. Sao saidas (GPIO16..19) que seguem o `PowerState`
CONFIRMADO - o mesmo publicado no Telegram/ThingsBoard -, nunca a leitura instantanea dos GPIOs.

| LED | GPIO | Acende quando |
|---|---:|---|
| `PIN_LED_REDE_DISP` | GPIO16 | `redeDisponivel` |
| `PIN_LED_ALIM_REDE` | GPIO17 | `alimentacaoRede` |
| `PIN_LED_ALIM_OFFGRID` | GPIO18 | `alimentacaoOffgrid` |
| `PIN_LED_ALIM_GERADOR` | GPIO19 | `alimentacaoGerador` |

- GPIO16/17 sao os antigos U2RXD/U2TXD e nao tem funcao de boot; o firmware nao usa a UART2. Em modulo
  WROVER (com PSRAM) eles pertencem a PSRAM - a placa aprovada e' WROOM, sem PSRAM.
- Cada LED exige **resistor serie** proprio: ~12 mA e' o maximo recomendado por GPIO no ESP32.
- `LED_INDICATORS_ACTIVE_HIGH` (`include/config.h`) seleciona a montagem: `true` = anodo no GPIO (acende
  em HIGH); `false` = catodo no GPIO, anodo em 3V3 (acende em LOW).
- O LED acompanha o estado MEDIDO: apaga no instante da queda, enquanto o aviso de FALTA do Telegram so
  sai depois da carencia de 15 s (mesmo criterio do `/s` e do historico do ThingsBoard).

**Reset/boot:** EN/RESET reinicia o chip; GPIOs retomam a amostragem no boot, e o estado inicial
so deve ser aceito apos a estabilizacao/debounce definidos pela logica portavel. Nao ha reset de
aplicacao associado a qualquer um dos quatro sinais. GPIO0 (BOOT) permanece livre para gravacao;
nao adicionar circuito externo que o mantenha baixo durante reset. Brownout/watchdog/reset externo
nao apagam LittleFS nem a fila persistente. Firmware nao deve formatar LittleFS automaticamente em
falha de montagem.

## Esquema de particoes aplicado

Tabela para flash de **4 MiB** (offsets em hexadecimal, tamanhos alinhados a 4 KiB), implementada em
`partitions.csv` desde a Etapa 6. `app0`/`app1` permitem manter a imagem ativa enquanto a nova e
gravada na outra particao; `otadata` seleciona o slot de boot. A aplicacao deve caber em 1,5 MiB em
ambos os slots. LittleFS tem 896 KiB, superior ao orcamento aproximado de 512 KiB da fila ThingsBoard
legado, alem de estado e metadados.

| Nome | Tipo/subtipo ESP-IDF | Offset | Tamanho | Uso |
|---|---|---:|---:|---|
| `nvs` | data / nvs | `0x9000` | `0x5000` (20 KiB) | configuracao NVS |
| `otadata` | data / ota | `0xE000` | `0x2000` (8 KiB) | selecao/estado OTA |
| `app0` | app / ota_0 | `0x10000` | `0x180000` (1,5 MiB) | slot OTA A |
| `app1` | app / ota_1 | `0x190000` | `0x180000` (1,5 MiB) | slot OTA B |
| `spiffs` | data / spiffs | `0x310000` | `0x0E0000` (896 KiB) | `state.bin`, fila e arquivos LittleFS |
| `coredump` | data / 0x03 | `0x3F0000` | `0x010000` (64 KiB) | core dump de um panic (ocupou a antiga reserva final; nenhum offset anterior mudou) |

**Nome e subtipo `spiffs` (nao `littlefs`)**: no core Arduino 2.0.17
(`libraries/LittleFS/src/LittleFS.h`) `LittleFSFS::begin()` monta por padrao a particao de label
`"spiffs"`, e o gerador de tabela do ESP-IDF 4.4 mapeia o subtipo `spiffs` para `0x82`. Uma particao
chamada `littlefs` nao seria encontrada e, como o firmware nunca formata automaticamente, o
dispositivo operaria sem persistencia. Este e o mesmo arranjo do `MoniRes_ESP32`.

LittleFS fica como particao de dados separada dos slots de app, portanto uma atualizacao OTA normal
nao a substitui. A tabela reserva NVS e metadados OTA, dois slots de mesmo tamanho e dados
persistentes; nao habilitar criptografia de flash/secure boot como parte desta decisao.

### Verificacao aritmetica

- Inicio de `nvs` ate fim: `0x9000 + 0x5000 = 0xE000`.
- `otadata`: `0xE000 + 0x2000 = 0x10000`.
- `app0`: `0x10000 + 0x180000 = 0x190000`.
- `app1`: `0x190000 + 0x180000 = 0x310000`.
- LittleFS: `0x310000 + 0x0E0000 = 0x3F0000`; `coredump` `0x3F0000 + 0x010000 = 0x400000` (a antiga
  reserva final passou a ser a particao de core dump, sem mover nenhum offset anterior).
- Soma das particoes: 20 KiB + 8 KiB + 1536 KiB + 1536 KiB + 896 KiB + 64 KiB = 4060 KiB;
  os 36 KiB restantes ficam antes do primeiro offset (`0x0000`–`0x8FFF`).

## Pendencias de verificacao fisica

Pinagem e escolha de placa aprovadas pelo responsavel; permanecem estas verificacoes antes de uso em
campo:

1. identificacao/capacidade de flash da unidade fisica;
2. associacao dos quatro fios aos nomes e polaridade eletrica, incluindo tensao maxima e comportamento
   em sensor desconectado;
3. tamanho maximo de firmware aceitavel, validado por build, menor que 1,5 MiB — parcialmente
   verificado na Etapa 6 (426.817 B, 27,1% do slot), faltando o build completo com TLS/MQTT/Telegram;
4. tabela de particoes testada com upload, OTA, rollback/boot e persistencia LittleFS antes de uso
   em campo - **upload e persistencia verificados em 2026-12-08** (ver "Verificacao de bancada da
   particao de dados"); OTA/rollback seguem pendentes.

**Bloqueio remanescente:** nao ativar tabela OTA/LittleFS nem usar em campo ate capacidade real de
flash, tamanho do firmware e interface eletrica estarem verificados.

### Verificacao de build (Etapa 6)

- `pio run`: SUCCESS com a tabela aplicada - flash 426.817 B de 1.572.864 B (slot de 1,5 MiB) e RAM
  26.996 B de 327.680 B (8,2%).
- `pio run -t buildfs`: SUCCESS; `littlefs.bin` com 917.504 B, exatamente os 896 KiB da particao, o que
  prova que a tabela e localizada e dimensionada pelo `mklittlefs`.
- `partitions.bin` gerado e decodificado: `nvs` `0x009000`/20 KiB, `otadata` `0x00E000`/8 KiB, `app0`
  `0x010000`/1536 KiB (subtipo `0x10`), `app1` `0x190000`/1536 KiB (subtipo `0x11`) e `spiffs`
  `0x310000`/896 KiB (subtipo `0x82`), sem sobreposicao.
- Estado do bloqueio: a tabela esta aplicada ao build, mas o conjunto nao deve ir a campo antes do
  ensaio de OTA/rollback em placa e da verificacao da interface eletrica. O paragrafo anterior
  ("Bloqueio remanescente") descreve o estado da Etapa 2 e foi superado por esta secao.

### Verificacao de bancada da particao de dados (2026-12-08)

- Unidade fisica: ESP32-D0WDQ6 rev. v1.0, MAC `24:62:ab:f0:71:b4`, flash de **8 MiB** detectada pelo
  esptool na COM8 (`Manufacturer c8`, `Device 4017`) - o item 1 das pendencias fica atendido para esta
  unidade, com a observacao de que a tabela usa 4 MiB dos 8 MiB disponiveis.
- `pio run -t upload`: 427.184 B em `0x10000` (slot `app0`), hash verificado.
- `pio run -t uploadfs`: apagou e gravou `0x310000`-`0x3EFFFF` com 917.504 B (896 KiB), hash
  verificado - a regiao reservada pela tabela e realmente alcancavel pela gravacao.
- Boot na serial: `FS total=917504 used=16384 livre=901120`, sem mensagem de falha de montagem;
  `state.bin` foi gravado e relido entre resets, confirmando `LittleFS.begin()` na particao `spiffs`.
- Pendente: OTA/rollback real, corte de energia durante `append`/rename, falta de espaco e
  comportamento com montagem falha.
