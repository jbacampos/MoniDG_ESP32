# Pendencias e decisoes para producao - MoniDG_ESP32

Documento curto da ultima rodada (12/12/2026, achado **F37** - ver `docs/ETAPA13_CHECKLIST.md` secao 21).
Ele existe para nao depender dos tres relatorios de revisao (`*.txt`, nao versionados) nem das secoes
historicas do checklist.

## 1. Antes de gravar a imagem de campo (bloqueante)

| Item | Estado / acao |
|---|---|
| `TEST_MODE` (`include/config.h`) | **`true` no repositorio**. Mudar para `false` ANTES do build de producao. Na primeira inicializacao em producao o `env.tag` nao casa e o firmware descarta (com log `ENV: ambiente mudou ...`) a fila do ThingsBoard e os ids/offset do Telegram do ambiente de teste - e' o fence funcionando, nao um defeito |
| `GITHUB_OTA_TOKEN` (`include/secrets.h`) | Token real configurado. Ele autentica SOMENTE `api.github.com` (limite de 60 req/h sem ele); o CDN do asset recebe a requisicao **sem** o cabecalho (F37a). O arquivo nao e' versionado |
| Release 2.0.0 | **Pendente**: `pio run`, copiar `%PLATFORMIO_WORKSPACE%\build\esp32dev\firmware.bin` para `dist\MoniDG.bin`, gravar **uma vez por USB** e conferir o banner (versao/SLOT/MD5) antes de publicar a release com o asset `MoniDG.bin` |
| `BENCH_FEATURES` | `false` no repositorio (correto para campo): nao ha caminho `http://` no OTA nem semeacao de relogio |
| `BENCH_EPOCH_SEED_S` / `BENCH_OTA_URL` | `0` / `""`; sem efeito com `BENCH_FEATURES = false` |
| `<SECRETS>` locais | `include/secrets.h` nao vai para o git; `include/secrets.h.example` tem apenas placeholders |

## 2. Riscos aceitos (documentados, nao corrigidos)

| Risco | Por que ficou assim |
|---|---|
| **`/ota force` nao verifica o binario contra a tag** (sem SHA-256/digest; o asset e' publicado manualmente) | A confirmacao em dois passos (F37e) impede o downgrade acidental, e o `Update` valida a imagem, mas nao que o `FIRMWARE_VERSION` do binario case com a `tag_name`. Aceito para um repositorio de um unico responsavel; conferir o banner/`/s` depois da atualizacao |
| **Espelho fisico dos LEDs e servicos de rede durante o TLS** (~2,3 s por `getUpdates`, 13-15 s em DNS/rota mortos) | A **aquisicao ja' nao e' cega**: a variante A foi implementada em 14/12/2026 (task FreeRTOS no nucleo 0, `docs/PLANO_PROCESSAMENTO_PARALELO.md`), com a transicao entregue ao loop e o instante real carimbado. O que continua no loop e' o **espelho dos LEDs** e a publicacao: durante um bloqueio de ate' 15 s os LEDs do painel podem ficar defasados e o aviso so' sai quando a rede/loop voltam - o evento, porem, nao se perde e ja' esta' registrado com a hora certa |
| **ThingsBoard at-least-once**: ate' 15 registros podem ser republicados apos um reboot (`TB_HEAD_SAVE_EVERY = 16`) | Politica de confiabilidade deliberada |
| **Respostas de `/s` e `/help`** | Um unico slot de REENVIO (RAM): se o envio falhar de forma transitoria, o texto e' reenviado com o mesmo backoff dos avisos. Se o reenvio tambem falhar ate' um erro fatal, a resposta e' descartada com log (o comando nao volta) |
| **Manutencao dos stickers de 36 h** nunca exercitada ao vivo | Exigiria 36 h de bancada; a politica e o fluxo de rede estao cobertos pelo harness e pelos ensaios de delecao/edicao |
| **`/ota force` e a janela de 30 s** | Decisao de produto: um segundo comando explicito dentro de `TELEGRAM_OTA_FORCE_CONFIRM_MS`; um reboot desarma (RAM) |

## 3. Pendencias de validacao

- **Harness host**: as suites novas/alteradas (`/ota force ok`, textos invalidos, `otaForceConfirmValid`)
  foram COMPILADAS (`-c`, g++ do ESP32, C++17, sem avisos) mas nao EXECUTADAS: esta maquina nao tem
  compilador de host (o `clang++` 18.1.8 nao acha `stdio.h`; o MinGW que o README citava nao esta mais
  instalado). Rodar `.\tools\test_host.ps1` numa maquina com MinGW/MSVC e registrar o total.
- **`/ota` real (1.8.0)**: exercitar uma release de verdade - observar no Serial
  `OTA: http=302 hop=0 origem=api`, `OTA: http=200 hop=1 origem=cdn` (sem token no salto),
  `OTA VER: corpo=... declarado=... resultado=ok` e o tempo total da consulta (nao deve encostar nos 15 s).
- **`/ota force` em dois passos**: `/ota force` deve responder com as duas versões (instalada e
  publicada) pedindo confirmação e **não** reiniciar; `/ota force ok` depois de 30 s deve responder que o
  pedido expirou.
- **Variante A (aquisicao em task no nucleo 0)**: build e harness ja' conferidos (abaixo); falta o ensaio
  de bancada com as tres janelas cegas de antes (handshake do TB, DNS morto e `/ota`) confirmando
  `AQUISICAO: maior intervalo entre amostras` ≤ ~120 ms e um pulso curto DENTRO da janela registrado no
  ThingsBoard com o instante real. Depois disso, repetir o ensaio de 2 h (secao 25 do checklist).

## 4. Artefatos locais (nao versionados)

- `dist/MoniDG.bin`, `MoniDG.zip`: saida de build/release; regerar `dist/MoniDG.bin` a cada versao.
- `*.txt` na raiz (tres relatorios de revisao, notas e roteiros): ignorados por `*.txt`; o conteudo util
  ja' esta consolidado no checklist. Arquivar fora do repositorio quando nao forem mais necessarios.
- `Esquema.pptx`: **nao versionado** por decisao (o esquema eletrico fica fora do repositorio; `*.pptx`
  esta no `.gitignore`). O arquivo foi removido do indice com `git rm --cached` e continua apenas no disco
  local - ao clonar o repositorio ele nao vem.
- `analysis/tools`: `tools/captura_serial.ps1` (captura da serial) e `tools/analisa_ensaio.ps1`
  (metricas do ensaio) continuam uteis na bancada; `tools/test_host.ps1` e' o runner do harness.
