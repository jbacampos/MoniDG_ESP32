# Etapa 13 - Checklist de integracao e regressao

Objetivo do plano: provar que as 12 etapas funcionam **juntas** - compilacao limpa, reboots, servicos
indisponiveis, nenhuma regressao funcional - e observar o conjunto por um periodo longo.

Convencoes desta lista:

- **PROVADO** - existe evidencia registrada (Serial, Telegram, harness ou logs de bancada).
- **PENDENTE** - ainda nao exercitado; diz exatamente o que falta e quem faz.
- Toda evidencia em placa usa o mesmo aparelho de bancada (dev `DG-01`, MAC `24:62:AB:F0:71:B4`,
  IP `192.168.68.68`).

## 1. Compilacao

| Item | Como | Resultado |
|---|---|---|
| Build limpo (do zero) | `pio run -t clean` + `pio run` | **PROVADO** - 51 s, **0 warnings**, **0 erros**, 1.057.849 B (67,3% do slot), RAM 50.712 B (15,5%) |
| Harness host | `g++ -std=c++1z -Wall -Wextra -Iinclude -I<ArduinoJson>` + executar | **PROVADO** - **545 verificacoes, 0 falhas** |
| Origem intacta | `pio run -e nodemcuv2` no `Monitora_DG` | **PROVADO** - SUCCESS, 511.019 B (48,9%), RAM 48.168 B (58,8%) |

## 2. Reinicios e persistencia

| Cenario | Como verificar | Resultado |
|---|---|---|
| Reinicio comandado (`/reboot`) | comando + aviso de boot + offsets | **PROVADO** (Etapa 10) - reinicia uma vez, nao repete o comando |
| Queda de energia | banner `BOOT: registro #N` + `boot_reason` | **PROVADO** - boots 11..20 e **#24 (09/12 07:44, sessao anterior de 5.104 s)**; estado em LittleFS/NVS sobreviveu, `gaps=0` |
| Boot sem sessao anterior | `Motivo` do aviso | **PROVADO** - `Energizacao` (1) quando nao houve sessao |
| Motivo OTA | `/ota` -> reboot | **PROVADO** - `Atualizacao OTA (/ota)` (9) |
| Relogio apos queda | `RELOGIO: sincronizado via NTP` + conversao do historico | **PROVADO** - boot #24: historico em `SessionMillis` convertido para Epoch no NVS (`ordem=ok`) |

## 3. Servicos indisponiveis

| Cenario | Como verificar | Resultado |
|---|---|---|
| Wi-Fi sem SSID | `TEST_MODE` com SSID inexistente | **PROVADO** (Etapa 8) - `NO_SSID_AVAIL`, retry sem travar o loop |
| Wi-Fi cai e volta | desligar AP / afastar placa | **PROVADO em evento real (09/12 07:44-08:00)** - 2 quedas (`REDE: sem conexao`), reconexao em 4,6 s e 10,5 s, aquisicao continua, `gaps=0` |
| ThingsBoard fora do ar | host/porta inalcancavel | **PROVADO em evento real (09/12)** - DNS de `mqtt.datalog.top` falhou 3x, backoff **10 -> 20 -> 40 s**, reconectou em 2,25 s quando a rede voltou |
| Telegram fora do ar | token/host invalido em build de bancada | **PROVADO em evento real (09/12)** - 5 `CONNECT_FAIL` (`start_ssl_client: -1`, ~2 s cada), recuperados no ciclo seguinte, nenhum comando perdido |
| GitHub sem release | repositorio sem release | **PROVADO** (404 -> `Unknown`, nada instalado) |

## 4. Regressao funcional (o que o aparelho faz)

| Funcao | Evidencia | Resultado |
|---|---|---|
| Amostragem das entradas / estados | `Estado: rede=1 alim=1 offgrid=0 gerador=0` no aviso e no `/s` | **PROVADO** |
| Historico e fila de telemetria | `pending.bin`, `head`, `gaps` nos diagnosticos | **PROVADO** |
| Horario/NTP e janela de sessao | Etapa 7 (democao, mesma sessao, fila pre-sync ao ms) | **PROVADO** |
| Aviso de boot (Model B) | ids 811..896, retencao e linha `OTA: tentativa falhou` | **PROVADO** |
| FALTA/RETORNO com carencia | 15 s de carencia mantendo o instante original | **PROVADO** (Etapa 11) |
| Stickers e linha visual de LEDs | `fallSticker`, `retSticker`, `visualFila` no `TG estado` | **PROVADO** |
| `/s` e `/reboot` | comandos reais no chat de teste | **PROVADO** |
| `/ota` | 1.6.1 -> 1.7.0 (Telegram) e 1.7.0 -> 1.7.1 (GitHub) | **PROVADO** |

## 5. Ensaio prolongado - **PROVADO** (2026-12-08, 19:10:47 -> 21:10:47)

Log: `%TEMP%\soak_e13.txt` (6.268 linhas). Saida de `tools\analisa_ensaio.ps1`:

```text
linhas                           6268
duracao observada (h)            2
banners de boot no log           0
amostragem atrasada (avisos)     332
maior intervalo do loop (ms)     9469
fila com gaps (!=0)              0
erros de VFS/FS                  0
MQTT conectado                   0
MQTT falhas/reconexoes           0
Telegram getUpdates ok=1         316
Telegram getUpdates ok=0         3
heap minimo visto (bytes)        108424
watchdog/panic                   0
```

| Item | Meta | Resultado |
|---|---|---|
| Duracao | 2 h sem reiniciar a placa | **PROVADO** - 7.200 s exatos, uptime 116.629 -> 7.302.654 ms |
| Reinicios inesperados | 0 banners novos | **PROVADO** - 0 banners, 0 quedas de carimbo de uptime |
| Heap | sem deriva | **PROVADO** - minimo por faixa de 20 min entre 141.340 B e 144.108 B; global 108.424 B so no inicio (pico de TLS do boot) |
| Fila/FS | `gaps=0`, fila drenando | **PROVADO** - `gaps=0` em 120 diagnosticos; `pending.bin` constante em 4 B (0 reg); 0 erro de VFS |
| Watchdog/panic | 0 | **PROVADO** |
| Maior intervalo do loop | comparar com a origem | **PROVADO (medido 9.469 ms)** - mesma ordem do bloqueio TLS da origem |
| Avisos de amostragem atrasada | contar e correlacionar | **PROVADO** - 332 (~1 por ciclo de `getUpdates`) |
| Telegram | falhas raras e recuperadas | **PROVADO** - 316 ok / 3 falhas (0,94%), todas `start_ssl_client: -1` transitórias |
| ThingsBoard | sem queda de sessao | **PROVADO no Serial** (0 reconexoes, 4 servicos de fila ok=1); entrega real so se confere no TB (heartbeat e' silencioso) |

## 6. Pendencias para encerrar a Etapa 13

Executavel sem depender de mim: **`docs/ETAPA13_ROTEIRO_BANCADA.md`** (passo a passo, com comandos,
resultado esperado e como reverter). Ferramentas de apoio: `tools/captura_serial.ps1` (captura a serial
por N segundos, com `-Reset` opcional) e `tools/analisa_ensaio.ps1` (extrai as metricas de um log).

1. Publicar a release **v1.7.2** com o asset `dist/MoniDG.bin` (nome exato) e conferir com `/ota`.
2. Internet fora do ar (ThingsBoard + Telegram) - roteiro, Fase 3.
3. Wi-Fi fora do ar - roteiro, Fase 4.
4. Queda de energia deliberada - roteiro, Fase 5.
5. Regressao de comandos e entradas - roteiro, Fase 6.
## 7. Achados do evento real de 09/12 (queda de energia + queda de rede)

Log: `%TEMP%\cap_*.txt` (900 s, 07:44:26 -> 07:59:29). Boot #24 (`POWERON_RESET`, sessao anterior de
5.104 s) e, aos ~378 s, uma indisponibilidade de rede que derrubou DNS, Telegram e Wi-Fi por ~90 s.

| # | Achado | Severidade | Situacao |
|---|---|---|---|
| F1 | **Falha de DNS bloqueia o loop por 13-15 s.** `WiFiClientSecure::connect()` resolve o nome por `hostByName()` e, sem internet, espera o timeout do lwIP: as 3 tentativas de TB custaram **13,3 s / 14,0 s / 6,9 s** e cegaram a amostragem por **15,4 s / 14,0 s / 7,0 s** (`LOOP: maior intervalo = 15444 ms`). Bem pior que a falha de TLS (~2 s) e que o bloqueio em operacao normal (~9,5 s). O core 2.0.17 **nao** tem `WiFi.setDnsTimeout()`. | **P2** | aberto - decidir mitigacao |
| F2 | **2 linhas `[E][vfs]` a cada esvaziamento da fila.** `resetQueueKeepingHeader()` faz `tbQueue.reset()` (remove) + `tbQueue.begin()` (o `open()` falha e loga antes de recriar o cabecalho). Funcional, mas e' ruido em todo boot (sempre ha 1 registro de boot a publicar). | P3 | aberto - correcao simples (truncar com "w" e gravar o cabecalho numa operacao) |
| F3 | Ruido do driver: `E wifi:sta is connecting, return error` + `[E][WiFiSTA.cpp] begin(): connect failed!` quando o retry chama `WiFi.disconnect(false)` + `WiFi.begin()` com uma tentativa anterior em curso. Nao atrapalhou a reconexao. | P3 | aberto - opcional |
| F4 | `E esp_core_dump_flash: No core dump partition found!` no boot: a tabela de particoes aprovada nao tem particao de coredump. Inofensivo; um coredump ajudaria a diagnosticar panic. | informativo | decisao da Etapa 14 (mudar a tabela exige regravar tudo) |
| F5 | `ssl_code` mudou de 48 para 49 depois da queda; e' o ultimo codigo interno do core (`lastError()`) e nao teve efeito: todas as chamadas voltaram `http=200`. | informativo | sem acao |

Mitigacoes propostas para F1 (a decidir):
(a) apos uma falha de conexao que **durou mais de ~5 s** (sinal de rede morta/DNS), saltar o backoff
direto para o teto de 60 s - menos janelas cegas por minuto (de ~52% para ~21% do tempo);
(b) so tentar TB quando houver sinal recente de rede boa (ex.: ultimo `getUpdates` OK);
(c) aceitar e documentar como paridade de comportamento com a origem.

