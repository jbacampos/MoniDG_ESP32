# Plano de aproveitamento do processamento paralelo (dual-core) do ESP32

**Status:** variante A **implementada** em 14/12/2026 (build e harness conferidos; ensaio de bancada
pendente — ver seção 7).

**Origem deste documento.** O arquivo `Plano para proc paralelo.txt` (raiz, 12/12/2026) está **vazio**
(0 bytes, `LastWriteTime` = criação) e nunca foi versionado: `*.txt` está no `.gitignore`. Este texto
reconstrói o plano a partir do que ficou registrado no próprio projeto, indicado ao final (seção 9), e
acrescenta a especificação da variante escolhida e o que foi implementado.

---

## 1. Problema medido

O `loop()` é uma única thread cooperativa: ele amostra os quatro GPIOs a cada `INPUT_SAMPLE_MS = 100 ms`
(debounce 150 ms, estabilização 400 ms, máx. 1000 ms — `include/config.h`) e, em seguida, executa **todas**
as chamadas de rede **bloqueantes**.

| Bloqueio | Duração medida | Efeito na aquisição |
|---|---|---|
| Handshake MQTT/TLS do ThingsBoard | 2,8–7,9 s (7.920 ms na bancada) | janela cega por handshake |
| `getUpdates` (TLS novo a cada poll de 20 s) | ~2,3 s; pior ciclo TB+TG **5.798 ms** | ~1 aviso de amostragem atrasada por poll |
| DNS/rota mortos (timeout do lwIP) | 13,3 / 14,0 / 6,9 s → cego **15,4 s** (F1) | `LOOP: maior intervalo = 15444 ms` |
| F6 (poll TG sem "falha lenta", antes da 1.7.3) | **154 s cegos em 273 s (56 %)**, pior 28.118 ms | mitigado por backoff |
| Consulta/instalação do `/ota` | **8.497 ms** (ensaio de 2 h) | 330 avisos ≈ 1 por poll |

**Consequência:** um evento que começa **e termina inteiro** dentro da janela cega **não existe** para o
sistema — sem FALTA, sem RETORNO, sem registro no ThingsBoard. E, quando o evento não termina dentro da
janela, ele é registrado **atrasado e com a hora errada**: o carimbo (`redeFailStarted`/`lastFallTs`/
`powerSince`) é o instante em que o `loop()` desbloqueia, não o instante real da queda. Isso subestima a
"Duração" do RETORNO, o "Estado inalterado por" do `/s` e o `ts` publicado no histórico.

## 2. Arquitetura antes × depois

**Antes (até a 2.0.1):** tudo no `loopTask` do Arduino (núcleo 1, prioridade 1) — amostragem, transições,
LittleFS, MQTT/TLS, Telegram, OTA. O Wi-Fi/lwIP do ESP-IDF roda no núcleo 0.

**Depois (variante A):**

| Núcleo | O que roda | Dono de |
|---|---|---|
| 1 (APP_CPU) | `loop()` do Arduino: Wi-Fi, NTP, ThingsBoard, Telegram, LEDs, LittleFS, OTA | `persisted`, `TbQueue`, `TimeSource` (escrita), notifier |
| 0 (PRO_CPU) | task `aquisicao` (Wi-Fi/lwIP do IDF também vive aqui, em prioridade maior) | `InputMonitor` (único acesso) |

O contrato entre os dois é **uma fila do FreeRTOS** com `{PowerState, Timestamp}`: a task amostra,
confirma o composto e enfileira; o `loop()` drena no início de cada passo, antes de qualquer chamada de
rede. **Nenhum mutex** e nenhum campo persistido novo.

## 3. Variante A — especificação implementada

### 3.1 Constantes (`include/config.h`)

```cpp
constexpr uint8_t  INPUT_TASK_CORE     = 0;    // loop/Arduino e TLS no nucleo 1
constexpr uint8_t  INPUT_TASK_PRIORITY = 2;    // acima do loopTask (1)
constexpr uint16_t INPUT_TASK_STACK    = 2560; // bytes (usStackDepth do ESP-IDF e' em bytes)
constexpr uint8_t  INPUT_QUEUE_DEPTH   = 16;   // transicoes sao raras (2 eventos em 0,7 s no ensaio)
```

### 3.2 Produtor (task `aquisicao`, núcleo 0)

- `vTaskDelayUntil` de `INPUT_SAMPLE_MS` — período fixo, sem jitter acumulado, e o Task WDT nunca é
  acionado (a task dorme a cada volta).
- `inputSample(now)`: mede o intervalo entre amostras (`inputMaxGapMs`, `inputLateSamples`), chama
  `inputs.update(now)` e, **somente** quando `inputs.changed() && inputs.settled()`, publica via
  `inputPublish(inputs.state(), timeSource.now())` — o mesmo gate de antes (nunca um composto misturado).
- `inputPublish()` usa `xQueueSend(..., 0)` (nunca bloqueia). Fila cheia → evento descartado e **contado**
  em `inputQueueDropped` (na prática inalcançável).
- O `Timestamp` é capturado **na confirmação**, preservando `TsKind`/`subsecond`: antes do NTP continua
  `SessionMillis` (resolvido depois por `TimeSource::resolve()`), nunca um epoch inventado.

### 3.3 Consumidor (`loop()`, núcleo 1)

- `serviceInputEvents()` é chamado no topo do `loop()`, **antes** de `wifi.update()` e de qualquer rede.
- Para cada evento, na ordem: `printPower("Transicao confirmada", ...)` → gate
  `samePowerState(state, persisted.power)` → `handleTransition(state, ts)` (que faz `saveState()`, fila do
  ThingsBoard, espelho visual e notificação) → `bootNoticeAbandoned = false`.
- `indicators.update(persisted.power)` continua no `loop()`, na cadência de 100 ms.

### 3.4 `/s`, faixa do aviso de boot e espelho

Passaram a ler `persisted.power` (o estado **confirmado**) em vez de `inputs.state()`: com a task no outro
núcleo, a leitura direta do `InputMonitor` deixaria de ser single-owner. Na prática é o mesmo dado — a
fila é drenada antes dos comandos e do aviso — e é a mesma fonte que o espelho dos LEDs e a faixa do chat
já usavam.

### 3.5 Contingência

Se `xQueueCreate` ou `xTaskCreatePinnedToCore` falharem (heap), o firmware **não fica sem aquisição**: o
`loop()` volta a chamar `inputSample()` no bloco de 100 ms e a entrega é direta (`inputPublish` sem fila).
O diagnóstico mostra `modo=loop (contingencia)`.

### 3.6 Diagnóstico

A cada `STORAGE_DIAG_MS`, três linhas:

```
AQUISICAO: maior intervalo entre amostras = 102ms (nominal 100ms, atrasos=0, filaPerdida=0, modo=task nucleo 0)
AQUISICAO: stack livre (minimo) = <livre> B de 2560 B
LOOP: maior intervalo do loop = 7920ms (bloqueio de rede)
```

- `AQUISICAO` (intervalo) é medido **na task** e é a evidência de aceite da aquisição.
- `AQUISICAO` (stack) é o `uxTaskGetStackHighWaterMark` da task, em bytes: prova que 2,5 KiB tem folga.
- `LOOP` mede o bloqueio de rede (o número que antes saía no diagnóstico de amostragem).
- O antigo `AVISO: amostragem atrasada` deixou de existir; atrasos viram `atrasos=N`.

### 3.7 O que não muda

Debounce/estabilização/gate do composto, carência de 15 s e `redeFailGrace` (F32), FALTA/RETORNO,
coalescência de 2 s da faixa, at-least-once do ThingsBoard, fence de ambiente, comandos e OTA. **Nenhum
campo persistido novo** (`state.bin`/`pending.bin` com o mesmo layout) — rollback = revert de um commit.

## 4. Variante B — rede no segundo núcleo (não adotada)

A variante estrutural registrada na Etapa 9 (e deferida para a 13) moveria a **pilha de rede** para uma
task no outro núcleo. O que ela exigiria:

1. Contrato de posse do `PersistedState` (hoje lido/escrito pelo loop e pelo notifier) — mutex ou
   serialização por fila com dono alternado.
2. Serialização de **toda** escrita em LittleFS (`state.bin`, `pending.bin`, fila TB) numa única tarefa.
3. `TbQueue` com `head`/commit explícitos entre a tarefa de rede e o loop, sem perder o at-least-once.
4. Cliente TLS/Telegram com dono único e resultados por fila (`telegram.cpp` é síncrono e chamado inline).
5. Máquina de fases do notifier (`tgPhase`, `tgPending`, stickers), hoje só segura por ser monothread.
6. `wifi.update()` e `timeSource.update()` num lugar só.

Fases sugeridas se um dia for adiante: **B1** connect/publish do TB em task; **B2** `getUpdates` em task;
**B3** passos do notifier — cada uma com fila, dono explícito e o ensaio de 2 h. Ganho **incremental**
sobre a A: apenas tirar do loop o bloqueio restante (o loop já não perde eventos); custo/risco muito
maiores. Só se justifica se o loop precisar ficar responsivo para outra coisa (por exemplo OTA paralela).

## 5. Variante C — não fazer (mitigações)

Manter apenas o que já está em vigor: amostrar antes da rede, `setHandshakeTimeout`, backoff com "falha
lenta" → 60 s (`include/tb_backoff.h`, F1/F6/F15) e o diagnóstico. Era o estado até 14/12/2026, com o
risco declarado em `docs/PENDENCIAS_PRODUCAO.md` — e com janelas cegas de 11,5 % (normal) a 56 % (DNS
morto) que a variante A fecha.

## 6. Critério de aceite

Uma versão só é aceita quando, na bancada:

1. `AQUISICAO: maior intervalo entre amostras` ≤ **~120 ms** nos três cenários que antes cegavam o loop:
   (a) handshake do ThingsBoard (2,8–7,9 s), (b) DNS/rota mortos (~15 s), (c) consulta do `/ota` (~8,5 s).
2. Um pulso curto **inteiramente dentro** da janela de bloqueio (contato aberto e fechado durante o
   handshake) gera **FALTA + RETORNO** no ThingsBoard e no chat, com o instante real (erro ≤ ~250 ms =
   100 ms de amostragem + 150 ms de debounce).
3. `LOOP: maior intervalo do loop` continua mostrando o bloqueio de rede (é evidência, não regressão).
4. `AQUISICAO: stack livre (minimo)` > 1 KiB (folga sobre a stack de 2,5 KiB).
5. Nenhuma mudança em `state.bin`/`pending.bin` (`sizeof(PersistedState)` = 1.644 B) e nenhuma migração.
6. Ensaio de 2 h: 0 reinícios/WDT, heap mínimo estável, `filaPerdida=0` e pior intervalo de amostragem
   ~100–120 ms (contra os 8.497 ms medidos na Etapa 13).

## 7. Validação

| Item | Resultado |
|---|---|
| `pio run` (build limpo) | **SUCCESS**, 0 warnings |
| Flash | **1.074.133 B de 1.572.864 B (68,3 %)** — +2.604 B sobre a 2.0.0 |
| RAM estática | **52.336 B de 327.680 B (16,0 %)** — +688 B sobre a 2.0.0 |
| Heap no boot | stack da task (2.560 B) + fila (16 × 12 B), alocadas no `setup()` |
| Harness host | compila com o g++ do ESP32 (`-c`, C++17), **sem avisos**; execução pendente (F37l: sem compilador de host nesta máquina) |
| Bancada (janelas, pulso, 2 h) | **pendente** — roteiro na seção 6 |

`FIRMWARE_VERSION` continua **2.0.1**: o bump é decisão de release (o `/ota` só instala versão posterior;
gravar por USB e publicar a release são passos separados).

## 8. Riscos e rollback

| Risco | Mitigação |
|---|---|
| Núcleo 0 compartilhado com Wi-Fi/lwIP (prioridade 23) → jitter de poucos ms em tráfego intenso | aceitável (< 5 ms); alternativa: fixar no núcleo 1 com prioridade 2 (preempta o loop a cada tick) — basta trocar `INPUT_TASK_CORE` |
| Fila cheia durante um bloqueio > 16 transições | impossível na prática; descarte contado em `filaPerdida` (nunca corrompe estado) |
| Corrida em `TimeSource` (a task lê `synced_`/`epochAtSync_`, escritos pelo loop) | benigna: o pior caso é o evento sair como `SessionMillis`, que é o comportamento antes do NTP; `resolve()` converte depois |
| Stack insuficiente na task | 2,5 KiB, sem `printf` dentro da task, com o mínimo livre publicado no diagnóstico |
| Falha de criação de fila/task | contingência: a amostragem volta ao loop (`modo=loop (contingencia)`) |
| Regressão de comportamento | lógica de negócio intacta e nenhum campo persistido novo; rollback = revert de um commit (sem migração) |

## 9. Onde este plano estava registrado

- `docs/MIGRATION_DECISIONS.md` (Etapa 9): "a passagem da rede para uma task FreeRTOS no segundo núcleo
  fica para a Etapa 13, com o ensaio prolongado".
- `docs/TRACEABILITY.md` (Etapa 9, limitações): "a solução estrutural (rede numa task FreeRTOS no segundo
  núcleo, com o estado protegido) fica registrada para a Etapa 13".
- `docs/PENDENCIAS_PRODUCAO.md` (riscos aceitos): "a correção estrutural (isolar apenas `InputMonitor` em
  task FreeRTOS) foi analisada e não adotada agora".
- Relatório de revisão `Gemini-4-Neon … .txt`, item **A1** (não versionado): a especificação da variante
  mínima (`vTaskDelayUntil` 100 ms, stack 2 KiB, prioridade 2, `xQueueCreate(16, ...)`, ~40–50 linhas).
- `Plano conversão.txt`: "Rede em task FreeRTOS (elimina o bloqueio do handshake) e ensaio prolongado —
  Etapa 13".
- Medições: `docs/ETAPA13_CHECKLIST.md` (F1, F6, F15, seção 25) e `README.md`.

