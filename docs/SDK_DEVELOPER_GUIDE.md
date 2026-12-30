<!-- SPDX-License-Identifier: Apache-2.0 -->
# Guia do Desenvolvedor — SDK Ring 3 (`libjana-posix.a`) — JANA RTOS Workstation

Este guia documenta o fluxo completo ponta a ponta para criar, auditar estaticamente, compilar, assinar, depurar e medir aplicações isoladas em **Ring 3** para o **JANA RTOS Workstation** usando **`libjana-posix.a`**, [`scripts/jana_app_build.py`](../scripts/jana_app_build.py), o **JANA Studio v4** e o runtime vivo no **QEMU / ACRN**.

---

## 1. Arquitetura do SDK Ring 3 e Invariantes Não Negociáveis

O **JANA RTOS Workstation** adota a arquitetura de **microkernel de separação**: a TCB em Ring 0 permanece mínima (escalonamento TSP/multicore, troca de PML4/`CR3`, IDT/LAPIC, IPC estático por capacidades e *Health Monitor*), enquanto aplicações de usuário executam em **partições Ring 3 estáticas** com isolamento espacial estrito por hardware (`PML4` disjunta, `W^X`, `NX`, `SMEP`, `SMAP`).

### 1.1 Componentes do SDK ([`sdk/`](../sdk/))
| Arquivo | Papel |
| :--- | :--- |
| [`sdk/include/jana_sdk.h`](../sdk/include/jana_sdk.h) | Cabeçalho único público: 6 syscalls `int 0x80`, tipos POSIX/RT estáticos (`jana_rt_timespec_t`, `jana_rt_mq_t`, `jana_rt_pid_t`) e protótipo `int jana_app_main(void)` |
| [`sdk/lib/jana_rt_crt0.c`](../sdk/lib/jana_rt_crt0.c) | Startup *freestanding* `_start` → `jana_app_main()` → `jana_sys_exit(rc)` |
| [`sdk/lib/jana_sdk_posix.c`](../sdk/lib/jana_sdk_posix.c) | Wrappers `int 0x80` e helpers determinísticos zero-*heap*/zero-FPU (`clock_gettime`, fila `mq` estática, controlador PID `Q16.16`) |
| [`sdk/jana_slot.ld.in`](../sdk/jana_slot.ld.in) | Template de *linker script* ELF64 **W^X** (`text` `PF_R\|PF_X`, `data` `PF_R\|PF_W`, descartando `.eh_frame`/`.comment`) |
| [`sdk/examples/`](../sdk/examples/) | 4 aplicações de referência: `pid_controller`, `ivshmem_telemetry`, `mq_worker` e `wcet_jitter_bench` |
| [`sdk/fault_probes/`](../sdk/fault_probes/) | 2 sondas negativas Ring 3 (`sibling_invasion.c`, `wx_write_violation.c`) para provar contenção por `#PF` real |

### 1.2 Mapa de Memória de Slots Estáticos (`0..3`)
Cada slot Ring 3 ao vivo ocupa uma janela física/virtual dedicada de **`1 MiB`** (`0x00100000`), mapeada exclusivamente na PML4 do próprio slot e sanitizada integralmente em hardware (`slot_hw_scrubbed=OK`) durante `app uninstall`:

| Slot | Base (`SLOT_PHYS_START + slot * 0x100000`) | `.text` (`PF_R\|PF_X`, `+0x1000`) | `.data/.bss` (`PF_R\|PF_W`, `+0x4000`) | Limite ELF64 no Mailbox |
| :--- | :--- | :--- | :--- | :--- |
| **Slot 0** | `0x04000000` | `0x04001000` | `0x04004000` | `<= 16384` bytes |
| **Slot 1** | `0x04100000` | `0x04101000` | `0x04104000` | `<= 16384` bytes |
| **Slot 2** | `0x04200000` | `0x04201000` | `0x04204000` | `<= 16384` bytes |
| **Slot 3** | `0x04300000` | `0x04301000` | `0x04304000` | `<= 16384` bytes |

### 1.3 Tabela de Syscalls Ring 3 (`int 0x80`) e Helpers `libjana-posix.a`
| Syscall / Helper | Número | Descrição |
| :--- | :--- | :--- |
| `jana_sys_heartbeat(uint64_t word)` | `JANA_SYS_HEARTBEAT` (`3`) | Publica palavra de telemetria/heartbeat de 64 bits no anel do kernel e na timeline `RDTSC` |
| `jana_sys_yield(void)` | `JANA_SYS_YIELD` (`4`) | Cede cooperativamente o restante do quantum ao escalonador TSP |
| `jana_sys_exit(uint32_t code)` | `JANA_SYS_EXIT` (`5`) | Encerra a partição Ring 3 com código de saída (chamado automaticamente por `_start`) |
| `jana_sys_clock_gettime_ns(void)` | `JANA_SYS_CLOCK_NS` (`6`) | Retorna tempo monotônico do kernel em nanossegundos (`uint64_t`) |
| `jana_sys_get_slot_id(void)` | `JANA_SYS_SLOT_ID` (`7`) | Retorna o índice do slot atual (`0..3`) |
| `jana_sys_rdtsc(void)` | `JANA_SYS_RDTSC_SNAP` (`8`) | Lê contador determinístico de ciclos `RDTSC` para medição WCET/jitter |
| `jana_rt_clock_gettime(jana_rt_timespec_t *ts)` | Helper | Converte `jana_sys_clock_gettime_ns()` para `{tv_sec, tv_nsec}` (`JANA_RT_OK` / `JANA_RT_EINVAL`) |
| `jana_rt_mq_init/send/receive(...)` | Helper | Fila de mensagens estática sem *heap* (`JANA_RT_MQ_SLOTS = 8`, `JANA_RT_MQ_MSG_BYTES = 32`) |
| `jana_rt_pid_init/step(...)` | Helper | Controlador PID inteiro em ponto fixo `Q16.16` (zero SSE/FPU) com *anti-windup* e saturação |

### 1.4 Regras Obrigatórias de Código para Partições Ring 3
- **Zero alocação dinâmica (todas as fases):** `malloc`, `calloc`, `realloc`, `free`, `sbrk`, `alloca` e VLAs (`-Wvla`) são estritamente proibidos.
- **Zero ponto flutuante e SIMD:** `float`, `double`, `_Float32`, `_Float64` e registradores `xmm`/`ymm`/`zmm`/`mm`/`x87` são bloqueados pelo compilador (`-mgeneral-regs-only -mno-mmx -mno-sse -mno-sse2 -mno-80387`) e auditados por `objdump -d`. Use aritmética inteira ou ponto fixo `Q16.16`.
- **Pilha estritamente limitada (`-Wstack-usage=1024 -Werror`):** Aloque buffers e structs de estado (`jana_rt_mq_t`, `jana_rt_pid_t`, rings de telemetria) com qualificador `static` em `.data`/`.bss`.
- **Armazenamento padrão preservado:** O SSD/NVMe principal permanece sob controle da *Service VM* Linux; aplicações críticas comunicam-se de forma determinística via syscalls/IVSHMEM sem bloquear em disco.
- **Licenciamento e marca:** Todo arquivo público de aplicação/SDK deve declarar `SPDX-License-Identifier: Apache-2.0` e seguir a nomenclatura `jana_*`/`JANA_*` (**JANA RTOS Workstation**).

---

## 2. Passo a Passo: Criando uma Aplicação Ring 3 Conforme

Crie um arquivo C11 *freestanding* implementando `int jana_app_main(void)` (por exemplo, em um diretório de trabalho local como `/tmp/my_sensor_app/main.c` para manter [`sdk/examples/`](../sdk/examples/) limpo em disco):

```c
/**
 * @file main.c
 * @brief Minimal Ring 3 periodic heartbeat application for JANA RTOS Workstation.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "jana_sdk.h"

#define APP_HB_TAG_PREFIX    0x48454C4F00000000ULL /* "HELO" */
#define APP_SLOT_SHIFT       24U
#define APP_SLOT_MASK        0xFFULL
#define APP_SEQ_MASK         0x00FFFFFFULL

int jana_app_main(void)
{
    static uint64_t g_seq = 0ULL;
    uint64_t slot_id = jana_sys_get_slot_id();
    jana_rt_timespec_t ts;

    for (;;) {
        uint64_t word = 0ULL;

        ts.tv_sec = 0;
        ts.tv_nsec = 0;
        (void)jana_rt_clock_gettime(&ts);
        g_seq += 1ULL;
        word = APP_HB_TAG_PREFIX
             | ((slot_id & APP_SLOT_MASK) << APP_SLOT_SHIFT)
             | (g_seq & APP_SEQ_MASK);
        (void)jana_sys_heartbeat(word);
        jana_sys_yield();
    }
}
```

Boas práticas já aplicadas no exemplo acima (exigidas por [`.clang-tidy`](../.clang-tidy) e `cppcheck`):
- Constantes nomeadas com `#define` (evita `readability-magic-numbers`);
- Declarações isoladas (uma variável por linha, `readability-isolate-declaration`);
- Chaves obrigatórias em todos os blocos `if`/`for`/`while` (`readability-braces-around-statements`);
- Conversões explícitas de largura e sinal (`-Wconversion -Wsign-conversion`);
- Descarte explícito `(void)` para retornos ignorados intencionalmente.

---

## 3. Verificação Estática (Zero-Heap, Zero-FPU, MISRA `cppcheck` & `clang-tidy`)

Antes de gerar o ELF64, audite o código-fonte do SDK e da sua aplicação.

### 3.1 Lint Oficial do SDK (`make sdk-lint`)
```bash
make sdk-lint
```
O alvo `sdk-lint` no [`Makefile`](../Makefile):
1. Cria um diretório temporário via `mktemp -d` passado a `--cppcheck-build-dir` e removido via `trap` na saída — garantindo **zero arquivos `*.dump` residuais** na árvore do repositório;
2. Detecta automaticamente o modo de repositório:
   - **Com `certification/` presente:** executa `cppcheck --addon=certification/verification/misra/misra.json --suppressions-list=certification/verification/misra/cppcheck_suppressions.txt --error-exitcode=1`;
   - **Modo Open-Source-Only (sem `certification/`):** ativa automaticamente `--suppress=missingIncludeSystem --suppress=unusedFunction --suppress=unmatchedSuppression --error-exitcode=1` (garantindo compatibilidade com Cppcheck 2.13+ quando supressões inline `misra-c2012-*` existem sem `--addon=misra.json`);
3. Executa `clang-tidy` usando [`.clang-tidy`](../.clang-tidy) (`WarningsAsErrors: '*'`) sobre `sdk/lib/jana_rt_crt0.c`, `sdk/lib/jana_sdk_posix.c` e todos os `sdk/examples/*/main.c`.

### 3.2 Verificando uma Aplicação Customizada via CLI ou API
Para auditar um arquivo avulso `/tmp/my_sensor_app/main.c` com os mesmos critérios:

```bash
tmpdir="$(mktemp -d)"
cppcheck --enable=all --check-level=exhaustive --std=c11 --platform=unix64 \
  --inline-suppr -D__CPPCHECK__ --cppcheck-build-dir="${tmpdir}" \
  --suppress=missingIncludeSystem --suppress=unusedFunction --suppress=unmatchedSuppression --error-exitcode=1 \
  -Isdk/include /tmp/my_sensor_app/main.c
rm -rf "${tmpdir}"

clang-tidy /tmp/my_sensor_app/main.c -- -std=c11 -Isdk/include
```

Via JANA Studio v4 (`ide/studio_v4.py`), o endpoint `POST /api/studio/wizard/lint` aplica automaticamente:
- Scanner de chamadas proibidas de *heap* (`malloc`, `calloc`, `realloc`, `free`, `sbrk`, `alloca`);
- Scanner de tipos FPU proibidos (`float`, `double`, `_Float32`, `_Float64`);
- `cppcheck` (com MISRA quando `certification/` está presente ou fallback *open-source-only* sem `certification/`, em `TemporaryDirectory` com zero `*.dump`);
- `clang-tidy` estrito (`WarningsAsErrors: '*'`).

---

## 4. Compilação, Verificação Binária W^X e Assinatura ELF64

O construtor oficial [`scripts/jana_app_build.py`](../scripts/jana_app_build.py) compila `build/sdk/libjana-posix.a`, instancia [`sdk/jana_slot.ld.in`](../sdk/jana_slot.ld.in) para o endereço do slot escolhido (`0..3`), compila e linka a aplicação com as `FREESTANDING_CFLAGS` de [`ide/sdd_lsp.py`](../ide/sdd_lsp.py), valida todas as propriedades binárias e assina o ELF64 usando `build/ide/jana_shell_bridge --sign-elf`.

### 4.1 Compilar Todos os Exemplos Oficiais
```bash
make sdk-build
# Equivalente a:
python3 scripts/jana_app_build.py --all --slot 0
```

### 4.2 Compilar e Assinar uma Aplicação Específica ou Arquivo Customizado
```bash
# Exemplo built-in no Slot 0
python3 scripts/jana_app_build.py --app pid_controller --slot 0

# Arquivo C11 customizado no Slot 1 (endereços .text=0x04101000, .data=0x04104000)
python3 scripts/jana_app_build.py --app my_sensor_app --src /tmp/my_sensor_app/main.c --slot 1

# Forçar recompilação de build/sdk/libjana-posix.a
python3 scripts/jana_app_build.py --app wcet_jitter_bench --slot 0 --force
```

### 4.3 Garantias Verificadas Automaticamente em Cada Build
Para cada ELF gerado em `build/sdk/apps/<app>_slot<N>.elf` (e seu metadado `.sig.json`), `scripts/jana_app_build.py` falha imediatamente se qualquer invariante for violado:
1. **Tamanho no mailbox:** `elf_size <= 16384` bytes;
2. **Símbolos resolvidos:** `nm -u <elf>` estritamente vazio (`undefined_symbols == 0`);
3. **Zero FPU/SIMD:** `objdump -d <elf>` com `0` ocorrências de `%xmm*`, `%ymm*`, `%zmm*`, `%mm0..7` (`simd_instructions == 0`);
4. **Conformidade W^X e assinatura cruzada Python/C:** calcula `integrity_tag_hex` em Python (`ide/deploy_flow.py`) e valida correspondência bit-a-bit com `build/ide/jana_shell_bridge --sign-elf <elf> --slot <N>`, exigindo `slot_fit_ok == true` e `wx_verified == true`.

### 4.4 Executando as Suítes Automatizadas do SDK
```bash
make sdk-test   # Pipeline 1-clique + 4 apps no QEMU vivo + timeline RDTSC (tests/test_sdk_pipeline.py)
make m13-test   # Ataques negativos ELF64 ao vivo (Slot 1 vs Slot 0) + lint SDK (tests/test_m13_security_and_sdk_lint.py)
```

---

## 5. Usando o JANA Studio v4 ("New Ring 3 App" Wizard, SVG RDTSC & Board 0..3)

O **JANA Studio v4** ([`ide/server.py`](../ide/server.py), [`ide/studio_v4.py`](../ide/studio_v4.py), [`ide/web/`](../ide/web/)) opera 100% offline na *Service VM* Linux/host com **zero footprint na TCB Ring 0**.

### 5.1 Iniciar o JANA Studio v4
```bash
make studio
# Abre servidor local em http://127.0.0.1:8765
# Para self-check rápido sem manter servidor ativo:
python3 ide/server.py --check
```

### 5.2 Fluxo do Wizard "New Ring 3 App"
1. Na aba **Shell & Deploy / Studio v4**, abra o **New Ring 3 App Wizard** (`GET /api/studio/wizard/templates`) e escolha um dos 4 templates C11 *freestanding* zero-*heap*/zero-FPU:
   - `periodic_heartbeat` — loop periódico com `CLOCK_MONOTONIC`, `slot_id` e heartbeat determinístico;
   - `pid_loop` — controlador PID em ponto fixo `Q16.16` com `libjana-posix.a`;
   - `mq_pipeline` — produtor/consumidor em fila `jana_rt_mq_t` com checksum determinístico;
   - `wcet_probe` — sonda de orçamento de ciclos `RDTSC` (`min`/`max`/`avg`).
2. Informe `app_name`, `slot_id` (`0..3`) e `hb_tag` (1–4 caracteres alfanuméricos) e gere o código (`POST /api/studio/wizard/generate`). Por padrão `save_to_disk` é `false`: o código carrega em buffer virtual no editor SDD sem poluir `sdk/examples/`.
3. Valide com **Lint** (`POST /api/studio/wizard/lint`) — confirma 0 violações de *heap*/FPU, `cppcheck` PASS e `clang-tidy` PASS.
4. Execute com **1-Click Run in QEMU** (`POST /api/studio/wizard/run`, ou `POST /api/sdk/custom-run` para código livre do editor, ou `POST /api/sdk/one-click` para exemplos built-in).

### 5.3 Visualizador SVG `RDTSC`, Board Multi-Slot `0..3` & Relatório de Sessão
- **Timeline & SVG `RDTSC` Jitter (`GET /api/qemu/live/timeline`):** plota amostras `RDTSC` por slot (`#38bdf8`, `#4ade80`, `#fbbf24`, `#c084fc`) com linhas de referência `p50` e `p99` e resumo `min`/`avg`/`p50`/`p99`/`max`/`jitter`.
- **Board Multi-Slot `0..3` & Health Monitor (`GET /api/qemu/live/telemetry`):** mostra lado a lado estado (`EMPTY`/`INSTALLED`/`RUNNING`), `steps`, `yields`, `preempts`, `faults`, `faulted`, último `heartbeat` e estado do Health Monitor (`HEALTHY`/`RESTARTING`/`STOPPED`/`ISOLATED`).
- **Relatório de Sessão Verificável (`POST /api/studio/session-report` ou `GET /api/studio/session-report?download=1`):** exporta JSON estruturado (`schema: jana-studio-session-report/v1`) selado com `report_sha256`.

### 5.4 Suítes de Verificação do Studio
```bash
make studio-test   # IDE completa: LSP/clangd, ACRN XML, codegen, WP/EVA/TLC, debugger, shell (tests/test_ide_studio.py)
make m14-test      # Studio v4: Wizard, SVG RDTSC, Multi-Slot 0..3 Board, Session Report (tests/test_m14_studio_v4.py)
```

---

## 6. Depuração ao Vivo no JANA Studio e QEMU GDB Stub

### 6.1 Subir o Runtime Vivo no QEMU (SMP + vUART TCP + IVSHMEM BAR2 + GDB)
```bash
# Modo interativo (Ctrl+C encerra)
make qemu-live
# Equivalente com portas explícitas:
python3 scripts/qemu_live_runner.py --smp 2 --vuart-port 4444 --gdb-port 1234

# Smoke test ponta a ponta automatizado (vUART + IVSHMEM + Ring 3 ELF64 + GDB)
python3 scripts/qemu_live_runner.py --smoke-test
```

### 6.2 Ciclo Manual no Shell Ring 3 via vUART
Com o QEMU vivo conectado (ou via `POST /api/qemu/live/shell` no JANA Studio) e um ELF64 assinado já depositado no *mailbox* IVSHMEM (`0x2000`, por exemplo via `POST /api/sdk/one-click`, `POST /api/sdk/custom-run` ou `POST /api/studio/wizard/run`), os comandos de manutenção controlam o ciclo de vida dos slots:

```text
mode maint
app install 0
app start 0
status
trace
hm
memmap
app stop 0
app uninstall 0
mode op
```
Na desinstalação, confirme a presença de `slot_hw_scrubbed=OK` (sanitização integral de RAM/PML4 do slot) e o retorno ao modo `OPERATIONAL`.

### 6.3 Depuração Interativa no Studio e via GDB CLI
- **No JANA Studio:**
  - Use `POST /api/debug/attach-qemu-live` para conectar ao GDB stub vivo do QEMU, ler registradores x86_64 (`rip`, `rsp`, `eflags`, `cs`, `ss`) e resolver simbolicamente o endereço `RIP` contra `build/jana-rtos-live.elf` (`addr2line`/`nm`, o ELF efetivamente inicializado por `make qemu-live`).
  - Para inspeção passo a passo com **Run/Pause/Continue/Step Over/Step Into/Step Out**, **Data Watchpoints**, threads POSIX (`PTHREAD_PRIO_PROTECT` + semáforos) e filas (`mq_*`/SPSC/IVSHMEM), utilize `POST /api/debug/start`, `POST /api/debug/control`, `POST /api/debug/breakpoint`, `POST /api/debug/watchpoint` e o stream SSE `GET /api/debug/stream`.
  - Para decodificar endereços de falha capturados no Health Monitor, utilize `POST /api/hm/resolve-rip`.
- **Via GDB CLI diretamente contra o stub QEMU (`make qemu-live`):**
  ```bash
  gdb build/jana-rtos-live.elf
  (gdb) target remote 127.0.0.1:1234
  (gdb) add-symbol-file build/sdk/apps/pid_controller_slot0.elf
  (gdb) info registers rip rsp cs ss eflags
  (gdb) x/16i $rip
  (gdb) continue
  ```

### 6.4 Testando Isolamento `#PF` Multi-Slot
Para comprovar em runtime vivo que uma falha `#PF` no Slot 1 (tentativa de leitura em slot irmão ou escrita em segmento `.text` W^X) é contida pelo *Health Monitor* sem afetar o Slot 0 (`pid_controller`):
```bash
make isolation-test
```
Ou via endpoint `POST /api/sdk/isolation-proof` (`{"probe": "sibling_invasion"}` ou `{"probe": "wx_write_violation"}`).

---

## 7. Benchmark WCET/Jitter (`wcet_jitter_bench`) & IVSHMEM (`jana_linux_peer --mode bench`)

### 7.1 Medição de WCET e Jitter de Preempção em Ring 3 (`wcet_jitter_bench`)
[`sdk/examples/wcet_jitter_bench/main.c`](../sdk/examples/wcet_jitter_bench/main.c) executa uma carga determinística de controle PID `Q16.16` + hash FNV-1a em Ring 3 (zero *heap*, zero FPU/SSE) e publica 4 métricas em ciclos `RDTSC` no formato de heartbeat `0x5743` (`"WC"`):
- `kind=1`: `exec_min` (menor duração da carga em ciclos `RDTSC`);
- `kind=2`: `exec_max` (WCET observado da carga);
- `kind=3`: `exec_avg` (média acumulada);
- `kind=4`: `preempt_jitter` (variação do intervalo de retorno através da fronteira de preempção/yield).

### 7.2 Benchmark IVSHMEM C Puro Zero-`fork/exec` (`jana_linux_peer --mode bench`)
`build/ide/jana_linux_peer` (compilado por `make studio-native` a partir de [`ide/native/jana_linux_peer.c`](../ide/native/jana_linux_peer.c)) mapeia a região IVSHMEM com um único `mmap`, executa `N` *round-trips* Linux→RTOS→Linux medidos com `CLOCK_MONOTONIC_RAW` (fallback `CLOCK_MONOTONIC`), ordena com `heapsort` iterativo (zero alocação dinâmica) e reporta `min`/`p50`/`p95`/`p99`/`max`/`mean`/`jitter` em `ns` e `us`.

**Teste local em memória compartilhada (sem QEMU, resolução sub-microssegundo):**
```bash
make studio-native
SHM=/tmp/jana_ivshmem_demo.bin

./build/ide/jana_linux_peer --dev "${SHM}" --mode init --create
./build/ide/jana_linux_peer --dev "${SHM}" --mode rtos-echo-loop --samples 220 --timeout-ms 5000 --poll-us 0 &
ECHO_PID=$!
./build/ide/jana_linux_peer --dev "${SHM}" --mode bench --samples 200 --warmup 20 --timeout-ms 5000 --poll-us 0
wait "${ECHO_PID}"
rm -f "${SHM}"
```

**Hardware físico Intel/ACRN (`/dev/uio0` com driver `uio_ivshmem`):**
No Linux *Service VM*, o BAR0 de controle costuma ocupar `map 0` e a RAM compartilhada BAR2 ocupa `map 1` — informe `--uio-map 1`:
```bash
./build/ide/jana_linux_peer --dev /dev/uio0 --uio-map 1 --mode bench \
  --samples 1000 --warmup 50 --timeout-ms 5000 --poll-us 0
```

### 7.3 Harness de Estresse CAST-32A / AMC 20-193 (`scripts/hil_cast32a_stress.py`)
[`scripts/hil_cast32a_stress.py`](../scripts/hil_cast32a_stress.py) combina `wcet_jitter_bench` no Slot 0, medição IVSHMEM `--ivshmem-mode c-bench` (padrão) e carga concorrente de CPU + memória/LLC na *Service VM*, comparando Fase A (*Baseline*) vs. Fase B (*Stressed*):

```bash
# Benchmark IVSHMEM rápido no QEMU Live (50 amostras por fase)
make ivshmem-bench

# Stress harness padrão no QEMU Live (8 amostras)
make hil-stress

# Relatório JSON + Markdown customizado no QEMU Live
python3 scripts/hil_cast32a_stress.py --target qemu-live \
  --samples 100 --cpu-workers 1 --mem-mb 8 \
  --out-json build/hil_report.json --out-md build/hil_report.md

# Execução em hardware físico Intel/ACRN (Service VM Linux -> Pre-launched RT-VM)
python3 scripts/hil_cast32a_stress.py --target acrn-hw \
  --uio-dev /dev/uio0 --uio-map 1 --samples 1000 \
  --cpu-workers 2 --mem-mb 64 --stress-cpus 0,1 \
  --max-ivshmem-p99-us 50.0 --max-interference-ratio 2.0
```

Antes do *bring-up* físico em placa Intel/ACRN, execute também a auditoria de placa/XML e as suítes automatizadas:
```bash
make hil-audit   # scripts/acrn_board_audit.py --local-probe
make m12-test    # Board Audit + wcet_jitter_bench + CAST-32A stress (tests/test_hil_day1_and_wcet.py)
make m16-test    # Pure-C --mode bench + boundaries + CAST-32A (tests/test_m16_ivshmem_bench.py)
```

---

## 8. CI Open-Source (GitHub Actions) & Checklist Antes de Abrir PR

O repositório público executa automaticamente [`.github/workflows/ci.yml`](../.github/workflows/ci.yml) em cada `push` e `pull_request` para `main` (modo *open-source-only*, sem `certification/`), cobrindo dois jobs paralelos:
1. **`build-static-release`:** `make kernel studio-native`, testes unitários no host + `gcov`/MC-DC (`>=95%` linhas, `>=85%` condições), `make clang-tidy`, `make cppcheck-oss`, `make sdk-build`, `make sdk-lint`, `validate_acrn_xml.py`, `acrn_deploy_check.py --hardware-probe`, `make release-check`, `make sbom`, `make m11-test`, checagens M17 de arquivos não listados/`*.dump`/*symlinks* e `make m18-test`.
2. **`qemu-runtime-and-studio`:** `make qemu`, `make e2e-qemu`, `make sdk-test`, `make isolation-test`, `make m12-test`, `make m13-test`, `make m16-test`, `make studio-test` e `make m14-test` (JANA Studio v4).

### Checklist Local Rápido Antes de Contribuir
```bash
make kernel studio-native
make test
make clang-tidy
make cppcheck-oss
make sdk-build
make sdk-lint
make release-check
make sbom
make m18-test
```
Verifique também:
- Nenhum arquivo residual `*.dump` no diretório de trabalho;
- Todos os arquivos públicos novos possuem `SPDX-License-Identifier: Apache-2.0`;
- Nenhuma referência de marca legada nem vazamento de artefatos de `certification/`;
- Para mudanças em módulos verificados do kernel/POSIX/shell/drivers, execute a suíte formal completa `make verify-seq` (`python3 scripts/build_and_verify.py --sequential`) ou `make verify-clean` (`--clean-wp`) e consulte [`docs/LESSONS_LEARNED.md`](LESSONS_LEARNED.md).
