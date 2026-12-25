# Roteiro de bancada - Etapa 13 (para executar quando possivel)

Tudo o que falta para fechar a Etapa 13 esta aqui, na ordem. Cada fase tem: **o que fazer**, **o que
esperar** e **o que anotar**. Tempo total aproximado: **1 h 15 min** (fora o ensaio de 2 h, que roda
sozinho).

Pre-requisitos:

- Placa na USB (porta `COM3`) e nenhum outro programa usando a serial (feche o *monitor* da PlatformIO).
- Terminal na pasta do projeto: `cd "D:\João\OneDrive\Documentos\Arduino\MoniDG_ESP32"`.
- Acesso ao GitHub (site) e ao chat de teste no Telegram.
- Acesso ao roteador (para as fases 3 e 4).

Ferramentas criadas para este roteiro:

| Ferramenta | Para que serve |
|---|---|
| `tools\captura_serial.cmd` | captura a serial por N segundos (`-Reset` reinicia a placa antes). **Use o `.cmd`**: ele contorna a ExecutionPolicy sem mudar a politica da maquina e detecta a porta automaticamente (a CH340 desta bancada ja' apareceu como COM3 e COM8) |
| `tools\analisa_ensaio.cmd` | extrai as metricas de um log de ensaio |
| `docs\ETAPA13_CHECKLIST.md` | tabela onde o resultado de cada fase e' marcado |

---

## Fase 0 - Checagens iniciais (5 min)

```powershell
cd "D:\João\OneDrive\Documentos\Arduino\MoniDG_ESP32"
git status --porcelain              # tem que estar vazio
git log --oneline -1                # c25c6e3 (ou mais novo)
Get-Item dist\MoniDG.bin            # 1.070.688 B - binario pronto para publicar
Test-Path "$env:TEMP\soak_e13.done" # True = ensaio terminou
```

**Anotar**: versao instalada na placa (mande `/s` no chat: deve dizer `Firmware: 1.7.9`).

> **Faixa com largura normal (14/12/2026)**: a faixa termina num **caractere invisivel** (U+2063,
> `LED_BAND_TAIL` em `include/visual_line.h`) para a bolha nao ficar menor que as outras mensagens quando os
> quatro LEDs estao apagados. Nao aparece no chat, nao e' espaco e nao muda a leitura da linha - se voce
> copiar o texto da faixa, os ultimos bytes sao esse separador invisivel (ver secao 26 do checklist).
>
> **1.8.0 (retrocesso dos achados F34/F35/F36)**: a faixa de estado voltou a ser **uma mensagem nova por
> transicao**, com **notificacao** - o Telegram nao notifica uma EDICAO, e o operador precisa ver a mudanca.
> Consequencias praticas no chat:
>
> - cada transicao confirmada vira uma mensagem com a faixa (LEDs), e **as faixas anteriores ficam no chat**
>   como historico; nada e' editado no lugar e nada e' apagado por causa de uma faixa nova;
> - transicoes muito proximas (ex.: o offgrid desliga e 2 s depois o gerador entra) produzem **uma unica**
>   faixa, com o estado final (janela `VISUAL_BAND_COALESCE_MS` = 2 s);
> - a faixa do aviso FALTA/RETORNO mostra o **snapshot do evento** (desde a 2.1.6, achado F40): o estado
>   congelado na CONFIRMACAO - fim da carencia para a FALTA (ATS ja' assentado), instante da volta para o
>   RETORNO. Se a rede voltar enquanto o aviso esta' saindo, o "FALTOU LUZ!" continua com `rede=0` na faixa
>   e o retorno vem no aviso seguinte (era o defeito medido em 25/12/2026: faixa verde/azul num aviso de
>   queda); a faixa do aviso de boot continua sendo o estado do boot;
> - a reducao dos 36 h continua substituindo o texto do aviso antigo e **leva junto a faixa que viajava nele**
>   (o aviso antigo e' historico e pode perder a faixa; nada e' republicado);
> - a retencao do aviso de boot (um aviso no chat) continua igual: o aviso do boot anterior e' apagado.
> - **2.2.0 (achado F41)**: um so' bot, dois chats. O **grupo principal** recebe so' FALTA/RETORNO, a faixa
>   de transicao e a reducao dos 36 h; o **chat ADMIN** (mesmo bot) recebe o aviso de boot e todas as
>   respostas a comandos. Comando no grupo (qualquer membro, inclusive "/s@Bot") recebe so' a recusa
>   "Este grupo nao aceita comandos administrativos" (uma por lote) e nao executa nada. Com o ADMIN
>   igual ao principal ou nao configurado, vale o comportamento antigo (tudo no principal). Se o ADMIN
>   falhar por destino (bot nao iniciado/bloqueado/removido), o Serial mostra `ADMIN INACESSIVEL` e o
>   principal assume comandos e boot **ate' reiniciar**;
>
> O diagnostico `TG estado` **nao tem mais** a coluna `faixa=` (nao ha' mais mensagem-ancora); `espelho=` e
> `visualMsg=` continuam, e `visualMsg` e' o id da ULTIMA faixa publicada. Se o chat ganhar uma faixa repetida
> logo apos um `transporte=AMBIGUO`, isso e' esperado e registrado (a repeticao criaria uma segunda mensagem
> igual, entao ela nao acontece).
>
> **1.7.9 (achado F36)**: o diagnostico ganhou `espelho=` (estado da ultima faixa publicada; `-` = nenhuma
> nesta sessao). E' ele que prova que a transicao seguinte a um aviso **atualizou** a faixa: no ensaio de
> 10/12/2026 o ultimo RETORNO deixou a faixa velha porque o espelho ainda era o da faixa avulsa anterior.
>
> **1.7.8 (achado F34)**: o aviso de queda nao espera mais a exclusao do sticker de RETORNO anterior
> (`DEL_RET` agora sai DEPOIS de `FALTA concluida`). Se o chat ganhar uma faixa repetida, o ensaio falhou:
> anote o trecho com `transporte=AMBIGUO`.

---

## Fase 1 - Publicar a release v1.7.7 (10 min, no site do GitHub)

1. Abra `https://github.com/jbacampos/MoniDG_ESP32/releases/new`.
2. **Tag**: `v1.7.7` (criar a tag no publish, target `main`).
3. **Titulo**: `MoniDG 1.7.7 - /ota force, /help e aviso de boot por ambiente`.
4. **Descricao** (sugestao): `/ota force` reinstala a release publicada mesmo igual ou anterior (a
   comparacao de versao e' dispensada, mas a tag tem de ser valida e trazer o asset); novo `/help | /h`
   listando os comandos no molde do MoniRes; o aviso de boot passa a ser de tres linhas em producao
   (`MoniDG reiniciado` / `Motivo:` / `Firmware:`) e mantem o banner completo no modo de teste; e o `/s`
   passa a mostrar o que saiu do banner (motivo do boot, execucao anterior, rede, heap, hora e os quatro
   estados). A 1.7.5 e a 1.7.6 nao foram publicadas: esta release as substitui.
5. **Anexe o arquivo** `dist\MoniDG.bin` - o nome do anexo tem que ser **exatamente `MoniDG.bin`**.
6. Marque **Set as the latest release**. **Nao** deixe como *draft* nem marque *pre-release* (o firmware
   ignora os dois).
7. **Publish release**.

Conferir pela linha de comando:

```powershell
$r = Invoke-RestMethod 'https://api.github.com/repos/jbacampos/MoniDG_ESP32/releases/latest' -Headers @{ 'User-Agent'='MoniDG' }
"tag=$($r.tag_name) draft=$($r.draft) prerelease=$($r.prerelease)"
$r.assets | ForEach-Object { "$($_.name) = $($_.size) B" }
```

**Esperado**: `tag=v1.7.5 draft=False prerelease=False` e `MoniDG.bin = 1068016 B`.

> Opcional e recomendado: **apague o asset da v1.7.1** (ou a release inteira). Aquela imagem nao tem a
> correcao do `Accept` e, se for instalada, deixa o aparelho sem conseguir baixar atualizacoes futuras.

**Teste no aparelho**: mande `/ota` no chat.

**Esperado**: `MoniDG já está atualizado.` / `Versão: 1.7.5` - **sem** reiniciar (a placa ja esta na
1.7.5). Se aparecer "Nova versao disponivel", a tag publicada esta a frente da versao gravada: regrave
`dist\MoniDG.bin` por USB e repita.

## Fase 2 - Fechar o ensaio de 2 h e extrair as metricas (5 min)

Se o ensaio ainda estiver rodando (`Test-Path "$env:TEMP\soak_e13.done"` = `False`), espere terminar ou
encerre antes:

```powershell
Get-CimInstance Win32_Process -Filter "Name='pwsh.exe'" |
   Where-Object { $_.CommandLine -like '*soak_e13*' } |
   ForEach-Object { Stop-Process -Id $_.ProcessId -Force }
```

Se a captura morreu (queda de energia ou o PC desligou), refaca:

```powershell
Start-Process '.\tools\captura_serial.cmd' -ArgumentList '-Seconds','7200','-Out',"$env:TEMP\soak_e13.txt" -WindowStyle Hidden
```

Extrair as metricas:

```powershell
.\tools\analisa_ensaio.cmd
```

**Esperado** (2 h de ensaio):

| Metrica | Meta |
|---|---|
| `banners de boot no log` | **0** (nenhum reinicio) |
| `watchdog/panic` | **0** |
| `fila com gaps (!=0)` | **0** |
| `erros de VFS/FS` | **0** |
| `Telegram getUpdates ok=1` | ~360 (um a cada 20 s); `ok=0` deve ser raro |
| `heap minimo visto` | acima de ~100.000 B, sem cair ao longo do ensaio |
| `maior intervalo do loop` | ~9.500 ms (bloqueio de rede, igual a origem) |

**Anotar**: cole a saida inteira do script em `docs\ETAPA13_CHECKLIST.md` (secao 5) e marque os itens.

> Observacao ja registrada: aparece **1 aviso de "amostragem atrasada" por ciclo de `getUpdates`**
> (~20 s). E' o bloqueio da chamada HTTPS do Telegram, o mesmo comportamento da origem. Anote a
> contagem final; se o numero for muito maior que `duracao_horas * 180`, investigue.

---

## Fase 3 - Internet fora do ar (ThingsBoard + Telegram) (25 min)

Este teste derruba **ThingsBoard, Telegram e NTP de uma vez**, sem mexer no codigo: o Wi-Fi continua, a
internet nao.

1. Inicie a captura (15 min):

   ```powershell
   .\tools\captura_serial.cmd -Seconds 900 -Out "$env:TEMP\cap_sem_internet.txt"
   ```

2. **Desligue a internet do roteador** (cabo do WAN/modem ou opcao "desativar internet" no painel),
   **mantendo o Wi-Fi ligado**. Anote a hora.
3. Espere **5 min**. O aparelho deve continuar amostrando e mantendo o historico local.
4. **Religue a internet**. Espere mais **5 min** para a recuperacao.
5. Analise:

   ```powershell
   Select-String -Path "$env:TEMP\cap_sem_internet.txt" -Pattern 'TB: |getUpdates|MQTT|reconect|falh' |
      Select-Object -Last 40 | ForEach-Object { $_.Line }
   ```

**Esperado**:

- falhas de MQTT/Telegram com **backoff crescente**, sem travar o loop. Com a internet fora, a primeira
  tentativa de TB falha em ~13-14 s (o `hostByName()` espera o timeout do lwIP) e o log mostra
  **`TB: falha lenta (...; DNS/rota); proxima tentativa em 60000ms`**: as tentativas seguintes ficam
  espaçadas de 60 s (antes desta correção eram 5/10/20/40 s, cegando o loop a cada ~25 s);
- o **poll do Telegram** também espaça (correção F6): aparece **`TG POLL: falha lenta (conexao 14040ms de
  15500ms; DNS/rota); proximo poll em 60000ms`** a cada ~74 s (14 s de chamada + 60 s de espera) em vez de
  tentar a cada 20 s e cegar o loop por 14 s em cada tentativa; o numero de "conexao" e' o tempo gasto no
  DNS/handshake - e' ele, e **nao** a duracao total, que decide o salto (correção F17: uma resposta lenta
  do servidor apenas dobra 20 -> 40 s);
- os **retries da notificação** também saltam ao teto (correção F15): `TG: retry fase=del_old tentativa=N
  em=60000ms error_code=0 conexao=14040ms (falha lenta; DNS/rota)` em vez da curva 3/6/12/24 s - antes, uma
  FALTA durante a queda levava **121 s** para sair e cada retry cegava o loop por 14 s. Com o link **vivo**
  e uma resposta perdida (`NO_DATA_TIMEOUT`), a linha mostra `conexao=~2000ms` **sem** o rotulo de falha
  lenta e o retry e' de 3 s (correção F17);
- **FALTA e RETORNO os dois no chat** (correção F11): se a energia cair e voltar inteira durante a
  indisponibilidade, ao reconectar saem as **duas** mensagens, cada uma com o instante original do seu
  evento (`TG estado` mostra `redePend=`/`segundo=1` enquanto o par está na fila);
- nenhum reinicio (`banners de boot no log` = 0);
- `pending.bin` crescendo durante a queda (telemetria enfileirada);
- depois de religar: reconexao, drenagem da fila (`pending.bin=0 reg`) e nenhuma perda (`gaps=0`).

**Anotar**: hora da queda, hora da volta, tempo ate reconectar, `gaps` final.

## Fase 4 - Wi-Fi fora do ar (15 min, opcional mas recomendado)

1. Captura: `.\tools\captura_serial.cmd -Seconds 600 -Out "$env:TEMP\cap_sem_wifi.txt"`.
2. **Desligue o Wi-Fi 2.4 GHz** do roteador (a placa nao tem 5 GHz). Espere **3 min**. Religue.
3. Espere **5 min**.

**Esperado**: `NO_SSID_AVAIL` (ou `WL_NO_SSID_AVAIL`) com retry, **sem** reiniciar a placa, e reconexao
automatica ao voltar (sem nova gravacao). O monitoramento local continua (a faixa dos LEDs no fim de cada
aviso e no fim do aviso de boot).

---

## Fase 5 - Queda de energia deliberada (5 min)

1. Captura: `.\tools\captura_serial.cmd -Seconds 240 -Out "$env:TEMP\cap_queda_energia.txt"`.
2. Com a placa operando normalmente, **desligue a energia** (tirar da tomada/USB). Espere **30 s**.
3. **Religue** e deixe capturar ate o fim (o ultimo boot fica no log).

**Esperado** no log, depois de religar:

```text
BOOT: registro #N | execucao anterior: sim (0s, heap ..., rssi 0)
STATE: ... | boot_reason=1 (Energizacao)
```

e, no Telegram, o aviso `MoniDG reiniciado (dev DG-01, boot #N)` com `Motivo: Energizacao`, `Rodou: ...`
da sessao anterior e, no **FIM**, a faixa dos LEDs do estado atual (a linha `Estado: rede=..` nao existe mais -
achado F36); o Serial mostra `TG estado: ... espelho=<estado> visualMsg=<id do aviso>` e o aviso de boot
ANTERIOR sai com `TG: notificacao de boot anterior apagada` (a faixa anterior **nao** e' apagada: as faixas
ficam no chat). A fila e o historico devem estar intactos (`gaps=0`).

**Anotar**: numero do boot antes/depois, `Rodou` reportado, `gaps`.

---

## Fase 6 - Regressao de comandos e entradas (15 min)

Com a captura aberta (`.\tools\captura_serial.cmd -Seconds 900 -Out "$env:TEMP\cap_regressao.txt"`):

| Acao | Esperado |
|---|---|
| `/help` (e `/h`) no chat | lista com `Comandos disponíveis`, `Operacionais` / `Administrativos`, `/help | /h`, `/s`, `/reboot`, `/ota`, `/ota force`; Serial `TG UPD ITEM chat=MATCH class=HELP` e `TG: ajuda /help enviada resultado=OK` |
| `/s` no chat | `MoniDG DG-01 \| boot #N`, `Firmware: 1.7.9`, `Motivo:`, `Rodou antes:`, `Uptime:`, `Rede:`, `Heap:`, `Hora:`, `Energia:`, `Estado: rede=.. alim=.. offgrid=.. gerador=..` |
| `/reboot` no chat | aviso "Comando /reboot recebido", reinicia **uma vez** e nao repete o comando |
| `/ota` no chat | `MoniDG já está atualizado.` + `Versão instalada: X` + `Versão publicada no GitHub: Y` (2.1.4+); publicada anterior diz que e' anterior; invalida/rascunho/pre-lancamento diz que nao e' instalavel - sem reiniciar |
| `/ota force` no chat | **só depois de publicar a v1.7.7**: `Reinstalando a versão publicada: 1.7.7 (instalada: 1.7.7). Reiniciando para atualizar.` e reinicia (Serial: `Comando /ota force recebido`, `OTA: reinstalando ...`, `OTA VER: ... force=1`). Com a `latest` ainda na 1.7.3 o force instalaria a **1.7.3** (downgrade real) - é o comportamento pedido, mas exige nova gravação por USB depois |
| `/ota lixo` no chat | **nada acontece** (comando invalido; o Serial mostra `class=NONE`) |
| Regressao do replay (F38/F39, 2.1.3+) | `/s` duas vezes -> 2 respostas e **nenhuma repeticao** nos 3 polls seguintes (~66 s); Serial `TG: offset persistido A -> B`. **Power-cycle logo apos um `/s`**: no boot seguinte o `/s` **nao** repete. `/reboot` reinicia uma vez so'. Se aparecer `TG UPD ITEM comando ignorado (replay/alinhamento)`, o anti-replay segurou um lote reentregue - anotar. **Offset de outro bot (F39)**: subir com offset herdado a frente do stream -> Serial `TG UPD REALIGN` no primeiro poll e o comando pendente responde uma vez |
| Jumper GPIO25 -> 3V3 por **10 s** e soltar | **nada** no Telegram (carencia de 15 s) e nenhum LED de FALTA |
| Jumper GPIO25 -> 3V3 por **40 s** | aviso **FALTA** com o **instante do inicio** (nao o do fim) e sticker de falta; a faixa dos LEDs vai **na MESMA mensagem** do aviso (2.1.6/F40: com o **snapshot do evento**, congelado no fim da carencia) e a fila visual espera a sequencia (`TG: LEDs aguardando o aviso da queda`) |
| Queda que volta **durante o envio** do aviso (F40, 2.1.6+) | `FALTOU LUZ!` com a faixa do **snapshot da queda** (`rede=0`, Serial `TG: snapshot evento valido=1 rede=0 ...` no `inicio FALTA`), `A LUZ VOLTOU!` com a faixa da volta em seguida e **nenhuma faixa avulsa entre os dois**; reboot entre o sticker e o texto nao troca a faixa (vem do campo persistido) |
| Soltar o jumper | aviso **RETORNO** com a **duração da queda** (`⏳ Queda: 0m 40s`) e a faixa na mesma mensagem; a transicao seguinte tem de gerar uma **mensagem nova** com a faixa (`TG: LEDs enviados ... id=<novo>`, com notificacao) e o `espelho=` acompanha; `TG estado` mostra `fallSticker`/`retSticker` novos; depois do apagamento do sticker, o texto simplificado mantém a duração (`💡Energia voltou em ... após 0m 40s`) |
| `/s` de novo | `Estado: ... rede=0` (ou o estado que o jumper representa) |

**Anotar**: ids das mensagens, `fallSticker`, `retSticker`, `visualFila` (aparecem na linha `TG estado`).

---

## Fase 7 - Fechar a Etapa 13 (10 min)

1. Preencha `docs\ETAPA13_CHECKLIST.md`: troque **PENDENTE** por **PROVADO** (com a data e o numero
   observado) ou registre a divergencia.
2. Cole a saida de `.\tools\analisa_ensaio.cmd` na secao 5 do checklist.
3. Se algo divergiu, **nao** "conserte" a documentacao: anote o que aconteceu.
4. Commit:

   ```powershell
   git add -A
   git commit -m "test(etapa13): ensaio, indisponibilidade de servicos e regressao executados"
   ```

5. Me avise (ou peca) para consolidar em `docs\TRACEABILITY.md` (secao Etapa 13) e seguir para a
   **Etapa 14** (encerramento).

---

## Anexo A - Padroes para conferir no log

| O que | Padrao |
|---|---|
| reinicio | `MoniDG_ESP32 - ` |
| motivo do boot | `boot_reason=` |
| rede/MQTT | `TB: ` / `MQTT` / `reconect` |
| Telegram | `getUpdates fim ok=` |
| fila | `pending.bin=` / `gaps=` |
| bloqueio do loop | `LOOP: maior intervalo do loop` (rede) / `AQUISICAO: maior intervalo entre amostras` (aquisicao; 14/12/2026+) |
| poll do Telegram | `TG POLL: falha lenta` + `conexao Nms de Mms` (só na 1.7.3+; `conexao` na 1.7.6+) |
| retry da notificacao | `TG: retry ... em=Nms ... conexao=Nms (falha lenta; DNS/rota)` (só na 1.7.4+; `conexao` na 1.7.6+) |
| filtro do espelho de estado | `TG: LEDs aguardando o aviso da queda (graca=/fase=/fila=)` (só na 1.7.6+) |
| fila de avisos FALTA/RETORNO | `TG estado: ... redePend=` / `segundo=` / `TG: proximo aviso na fila` |
| snapshot da queda | `TG: snapshot da queda dispensado (nada pendente` / `coalescido` (na 1.7.7+ o snapshot entra quando a fila esta vazia - achado F33) |
| veredito de transporte | `... transporte=CONFIRMADO/AMBIGUO/NAO_ENVIADO` e `TG DIAG: ... resultado AMBIGUO` (só na 1.7.8+) |
| faixa de estado no aviso | `FALTOU LUZ!` + a faixa na **mesma** mensagem, com os LEDs do **momento do envio** (1.8.0); as transicoes seguintes publicam mensagens novas (`TG: LEDs enviados ... id=N`) |
| faixa de uma transicao | `TG: LEDs enviados rede=.. alim_rede=.. offgrid=.. gerador=.. id=N` - mensagem NOVA, com notificacao; as faixas anteriores ficam no chat (1.8.0) |
| aviso de boot com a faixa | o aviso termina na faixa (`🟢 🔵 ⚪ ⚪`), sem `Estado:`; `TG estado: ... espelho=<estado> visualMsg=<id do aviso>` e `TG: notificacao de boot anterior apagada` (só o AVISO anterior sai; a faixa anterior fica) |
| espelho do chat | `TG estado: ... espelho=1100` (estado da ultima faixa publicada; `-` = nenhuma nesta sessao) |
| coalescencia da faixa | duas transicoes em menos de `VISUAL_BAND_COALESCE_MS` (2 s) produzem UMA faixa com o estado final (1.8.0) |
| faixa levada pela reducao | a reducao dos 36 h substitui o texto do aviso e leva a faixa junto; NADA e' republicado (1.8.0) |
| exclusao adiada do RETORNO | `TG: DEL_RET inicio id=N` **depois** de `FALTA concluida` e `TG estado: ... retApagar=N` (só na 1.7.8+) |
| duracao da queda | `TG: TEXT_RET duracao da queda=` e `Queda:` na mensagem (só na 1.7.5+) |
| texto simplificado | `TG: sticker: texto simplificado id=N resultado=0 (com duracao)` |
| pior heap | `minfree=` / `\| min ` |
| comandos | `Comando /s recebido` / `/reboot` / `/ota` / `/ota force recebido` / `/help recebido` |
| classificacao do comando | `TG UPD ITEM chat=MATCH class=STATUS/HELP/OTA_FORCE/NONE` (só na 1.7.7+) |
| resposta do /help | `TG: ajuda /help enviada resultado=OK id=N` (só na 1.7.7+) |
| resposta do /s | `TG: status /s enviado resultado=OK id=N` + as linhas `Motivo:` / `Rodou antes:` / `Rede:` |

## Anexo B - Como reverter qualquer coisa

| Situacao | Reversao |
|---|---|
| Gravou um build de teste e quer o oficial | `pio run -t upload` (o firmware do repo, 1.7.7) |
| Alterou `include\secrets.h` | `Copy-Item include\secrets.h.bak include\secrets.h` (faca o `.bak` antes) |
| Quer conferir o que mudou | `git status` / `git diff` |
| Liberar a porta serial | fechar a janela da captura, ou `Stop-Process -Id <pid>` |
| OTA de bancada ligado sem querer | `BENCH_OTA_URL` fica `""` no `include\config.h` (valor do repositorio) |
| Modo de bancada sem efeito | `BENCH_FEATURES` fica `false` no `include\config.h`; sem o flag os atalhos de bancada (seed do relogio e `BENCH_OTA_URL`) sao compilados fora |


## Anexo C - Registro (preencher a mao)

| Data | Fase | Resultado | Observacoes |
|---|---|---|---|
| 09/12 | 1 - release **v1.7.3** publicada | OK | asset `1.065.072 B`; `/ota` instalou (placa em `app1` com o MD5 do asset) |
| 08/12 | 2 - ensaio 2 h | OK | `soak_e13.txt`: 0 reinicios, 332 avisos de atraso, 316 `ok=1` / 3 falhas, `gaps=0` |
| 09/12 08:24-08:39 e 10:32-10:40 | 3 - sem internet | OK | TB e poll do Telegram saltam ao teto (60 s; F6 provado: `TG POLL: falha lenta` a cada 74 s), recuperou sozinho, `gaps=0`; achados F15/F11 corrigidos na 1.7.4 (reexecutar para confirmar) |
| 09/12 09:17-10:08 | 4 - sem Wi-Fi | OK | 4 quedas (0,2 / 199,8 / 101,9 / 52,9 s), `NO_SSID_AVAIL`, reconexao automatica, fila 0 -> 9 registros e drenada, `gaps=0` |
| 09/12 10:57-11:01 | 5 - queda de energia | OK | boot #38 `boot_reason=1`, estado/fila preservados, aviso `id=1001`, NTP + historico convertidos, LEDs `id=1002`, `gaps=0` |
| 09/12 08:57-09:04 | 6 - comandos/entradas | OK | `/s` (933, 947), `/reboot` (boot #30), `/ota` (ja atualizado), carencia de 15 s descartando a queda transitoria, FALTA/RETORNO com stickers 940/941/943/944 |
| 09/12 | 1 - release **v1.7.4** publicada | **NAO PUBLICADA** | superada pela 1.7.5 antes de publicar (asset `1.066.112 B`, F11+F15) |
| 09/12 | 1 - release **v1.7.5** publicada | **NAO PUBLICADA** | superada pela 1.7.6 depois da validacao em placa (asset `1.068.016 B`, duracao da queda) |
| 09/12 13:27 e 13:30 | 6 - regressao (build 1.7.5) | **falhou em dois pontos** | (a) o espelho `⚪ ⚪ 🟡 ⚪` entrou no chat ~20 s antes do "FALTOU LUZ!" (achado **F16**); (b) `deleteMessage` com `NO_DATA_TIMEOUT` de 8 s foi tratado como DNS morto e a FALTA saiu com `total=76609ms` (achado **F17**). Corrigidos na 1.7.6 |
| 09/12 | 1 - release **v1.7.6** publicada | **NAO PUBLICADA** | superada pela 1.7.7 antes de publicar (asset `1.068.320 B`, F16+F17) |
| 09/12 | 1 - release **v1.7.7** publicada | **PENDENTE** | asset `dist\MoniDG.bin` = 1.070.688 B (`/ota force`, `/help`, aviso de boot por ambiente, `/s` ampliado); tag `v1.7.7` |
| 09/12 | 6 - comandos na 1.7.7 | **PENDENTE** | conferir `/help`, `/s` com as linhas novas, `/ota` (ja atualizado) e `/ota force` (reinstala e reinicia); com `TEST_MODE = false`, o aviso de boot de tres linhas |
| 09/12 | 3 e 6 - reexecutar na 1.7.6 | **PENDENTE** | conferir `TG: LEDs aguardando o aviso da queda`, a ordem aviso -> LEDs, e o retry de 3 s (sem rotulo de falha lenta) quando a conexao foi rapida |


