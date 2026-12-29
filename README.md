<!-- SPDX-License-Identifier: Apache-2.0 -->
# JANA RTOS Workstation — Safety-Critical POSIX Time-and-Space Partitioned RTOS

**JANA RTOS Workstation** é um **microkernel de separação** (*Separation Microkernel*) RTOS **POSIX Multicore** *freestanding* (**IEEE 1003.1-2017 / IEEE 1003.13 PSE51 + subconjunto determinístico PSE52**, alinhado ao perfil **FACE Safety Base**) para arquitetura **x86_64**, desenvolvido sob metodologia **Spec-Driven Development (SDD)** com foco em certificação **DO-178C DAL-A + DO-333 (Métodos Formais) + CAST-32A / AMC 20-193 (Multicore)** e arquitetura **Time and Space Partitioning (TSP / ARINC 653 Sup. 5)**.

### Pilares Arquiteturais Primários
- **Microkernel de Separação:** TCB mínima em Ring 0 (escalonamento TSP/multicore, troca de PML4/CR3, roteamento de interrupções/LAPIC, IPC estático por capacidades e *Health Monitor*), com aplicações, serviços e drivers isolados em partições Ring 3.
- **Zero Alocação Dinâmica (Todas as Fases):** Proibição absoluta de *heap*, `malloc`/`free`/`alloca` ou VLAs em boot ou runtime — toda a memória é estaticamente dimensionada e pré-alocada.
- **Isolamento Extremo entre Aplicações:** Espaços de endereçamento PML4 disjuntos (`NX`/`SMEP`/`SMAP`), zero memória compartilhada implícita por padrão, IPC exclusivamente via canais estáticos por capacidades, sanitização de contexto/TLB na troca de partição e isolamento de cache via Intel CAT + alinhamento de 64 bytes.
- **Shell de Manutenção e Diagnóstico em Ring 3:** Partição de manutenção isolada (M2+) para debug fino determinístico e gestão `install`/`uninstall` de aplicações em **slots estáticos pré-alocados** (sem *heap*) sob modo `MAINTENANCE`, com sanitização integral de RAM e PML4 na desinstalação.
- **IDE Completa de Desenvolvimento (JANA Studio — M6 / v4):** Ambiente integrado na *Service VM* Linux/host (`HLR-IDE-001`..`004`) reunindo editor SDD/C11/ACSL/TLA+ com autocomplete (`clangd`/fallback), *hover*, *go-to-definition*, **Find Implementation**, **Find References**, busca global de símbolos/structs (`Ctrl+K`) e save seguro, **Wizard "New Ring 3 App"** (4 templates C11 *freestanding* zero-*heap*/zero-FPU conformes a `cppcheck` MISRA e `clang-tidy` com carga em memória no editor ou execução 1-clique no QEMU vivo sem poluir `sdk/examples/`), **Visualizador SVG ao vivo de `RDTSC` Jitter** (`min`/`avg`/`p50`/`p99`/`max`/`jitter` por slot), **Board Multi-Slot 0..3 ao vivo + Exportação de Relatório de Sessão JSON com SHA-256**, painel de provas formais (`wp_tool.py`, EVA, CBMC, TLC, MISRA, MC/DC, rastreabilidade), visualizador gráfico de *Major Frames* TSP/Multicore, Health Monitor ao vivo (`kernel/hm.c` + decodificação simbólica de `RIP` via `addr2line`/`nm`), depurador interativo ao vivo com **Run/Pause/Continue/Step Over/Step Into/Step Out**, **Data Watchpoints**, **timeline de execução**, streaming **SSE** (`/api/debug/stream`), inspeção ao vivo de **threads POSIX (`PTHREAD_PRIO_PROTECT` + semáforos)** e **filas (`mq_*`, SPSC, IVSHMEM, `shm_open`/capacidades)**, além de variáveis/arrays/hex dump, terminal do Shell Ring 3 e deploy via IVSHMEM em slots estáticos.

O sistema foi projetado para operar como **Pre-launched Real-Time VM** no **ACRN Hypervisor (Hybrid Scenario)** em conjunto com uma **Service VM Linux Workstation**, comunicando-se via **IVSHMEM (`hv-land`)** e **vUART**.

**Linha de Base Consolidada (`v1.7.0` — Milestones 1 a 15 pré-hardware + Milestone 16 `v1.8.0` + Milestone 17 `v1.9.0` + Milestone 18 `v1.10.0`):** Todos os **22 estágios `[1/6]`..`[6q/6]`** aprovados sequencialmente (incluindo prova DO-333 uncached `--sequential --clean-wp` com `22404/22404` obrigações ACSL do zero em `876.21s`), `0` alarmes EVA, `0 of 11006` CBMC, `10/10` TLA+/TLC, `1901/1901` asserções host + Masking MC/DC, `53/53` HLRs, qualificação DO-330 TQL-5 (`14/14`, `7/7` mutantes), kit HIL Intel/ACRN com **benchmark IVSHMEM C puro zero-`fork/exec` (`--mode bench`, `CLOCK_MONOTONIC_RAW`, resolução sub-microssegundo)**, SDK Ring 3 MISRA/`clang-tidy` com **[Guia Completo do Desenvolvedor (`docs/SDK_DEVELOPER_GUIDE.md`)](docs/SDK_DEVELOPER_GUIDE.md)**, **CI automatizado *open-source* via GitHub Actions (`.github/workflows/ci.yml`)**, JANA Studio v4 e **operação 100% limpa open-source-only** (sem `certification/`) + rejeição de arquivos não listados/`*.dump`/*symlinks* em manifesto público `Apache-2.0` e SBOM CycloneDX 1.5.

---

## Licenciamento e Fronteira Comercial (Open Source vs. Pacote de Certificação)

O **JANA RTOS Workstation** adota separação explícita entre o software *open source* e o pacote comercial de certificação:

- **Código-Fonte do RTOS (`Apache-2.0` — `le-devices/jana-workstation-rtos`):** Todo o núcleo, camada POSIX, drivers, boot x86_64, scripts de build, testes de unidade, [docs/README.md](docs/README.md) e [docs/LESSONS_LEARNED.md](docs/LESSONS_LEARNED.md) são licenciados sob **Apache License, Version 2.0** (ver [LICENSE](LICENSE) e [NOTICE](NOTICE)).
- **Pacote Restrito de Certificação (`le-devices/jana-workstation-certification`, em `certification/`):** Os artefatos para facilitação de certificação de clientes (PSAC, HLR, LLR, RTM, especificação formal TLA+, drivers EVA, harnesses CBMC, regras MISRA e auditoria de rastreabilidade) são mantidos no repositório privado separado `le-devices/jana-workstation-certification` (ignorado pelo `.gitignore` público e clonável em `certification/` por usuários autorizados) sob licença proprietária (`certification/LICENSE-PROPRIETARY.txt`), **não** cobertos pela licença Apache-2.0.

---

## Arquitetura Alvo (ACRN Hybrid Scenario)

- **Hypervisor ACRN**: Isolamento estático de CPUs (*CPU pinning*), RAM dedicada, LAPIC passthrough e Intel CAT (Cache Allocation Technology).
- **Pre-launched RT-VM (JANA RTOS Workstation POSIX)**: Inicializa diretamente no boot via ELF64/Multiboot sem BIOS/UEFI, executando partições temporais determinísticas com interface POSIX para aplicações críticas.
- **Service VM (Linux Workstation)**: Controla GPU, rede, NVMe e UI gráfica; troca dados determinísticos com o RTOS via memória compartilhada `ivshmem` (`/dev/uioX` no Linux, exposta como `shm_open`/`mmap`/`mq_*` no RTOS) e console/telemetria via `vUART`.

---

## Estrutura do Repositório

```text
jana-rtos/
├── LICENSE                         # Apache License 2.0 (código-fonte do RTOS)
├── NOTICE                          # Fronteira explícita excluindo certification/
├── .github/workflows/ci.yml        # GitHub Actions CI público open-source (M18: build, MC/DC, lint, SBOM, QEMU, Studio v4)
├── docs/
│   ├── README.md                   # Documentação pública de arquitetura e uso (Apache-2.0)
│   ├── ACRN_HARDWARE_BRINGUP.md    # Guia de bring-up físico Intel x86_64 + ACRN Hybrid Scenario (M7)
│   ├── SDK_DEVELOPER_GUIDE.md      # Guia completo do desenvolvedor SDK Ring 3 libjana-posix.a, Studio v4, GDB e benchmark (M18)
│   └── LESSONS_LEARNED.md          # Memória técnica Kaizen (M1..M18: padrões, anti-padrões e evoluções)
├── configs/acrn/                   # Perfis ACRN Hybrid Scenario XML (referência padrão + VT-d opcional)
├── include/jana/                   # Contratos internos C11 + especificações ACSL (TSP, Espaço, HM, Power, IVSHMEM, Drivers Ring 3 VT-d, Slot Loader, POSIX, Shell)
├── include/posix/                  # Headers padrão POSIX freestanding (errno.h, fcntl.h, mqueue.h, sys/mman.h, time.h, sched.h, unistd.h, pthread.h, semaphore.h)
├── kernel/                         # Núcleo do RTOS (tsp_sched.c, mc_sched.c, space_part.c, spsc_ring.c, ivshmem_ipc.c, slot_loader.c, hm.c, power_mgr.c verificados, kmain.c)
├── posix/                          # Camada POSIX determinística formalmente verificada (posix_time.c, posix_pthread.c, posix_ipc.c, posix_io.c, posix_api.c)
├── shell/                          # Partição isolada de Shell de Manutenção Ring 3 formalmente verificada (jana_shell.c)
├── arch/x86_64/                    # Bootstrap Long Mode (Multiboot1/2 + PVH, LAPIC MMIO), GDT/TSS64 graváveis por núcleo, IDT + syscall int 0x80 & transição Ring 3 iretq (isr.S/idt.c), HAL WP/NXE/SMEP/SMAP/HLT e SMP LAPIC
├── drivers/                        # Drivers vUART, PCI IVSHMEM e partições isoladas Ring 3 VT-d (ring3_eth.c, ring3_vtd_io.c, ring3_nvme.c)
├── ide/                            # JANA Studio v4 (M6..M14): IDE Python stdlib + UI offline HTML/JS + bridges nativas + qemu_live.py + sdk_builder.py + studio_v4.py (zero TCB Ring 0)
├── sdk/                            # SDK Freestanding Ring 3 (M9..M12): libjana-posix.a, jana_slot.ld.in, 4 exemplos (incl. wcet_jitter_bench) e 2 fault_probes #PF
├── tests/                          # Testes host + gcov/MC-DC + JANA Studio + release readiness + QEMU Live E2E + SDK pipeline + M10 #PF/GDB + M11 DO-330/SBOM + M12 HIL/WCET + M13 SEC/LINT + M14 Studio v4 + M16 IVSHMEM C-Bench + M17 OSS/Clean-WP + M18 CI/SDK Guide
├── scripts/                        # Setup WSL2, validador ACRN XML, pre-flight deploy, auditoria board/XML Day 1 (acrn_board_audit.py), stress CAST-32A (hil_cast32a_stress.py), manifesto público, SBOM CycloneDX 1.5 (build_sbom.py), qemu_live_runner.py e pipeline (build_and_verify.py, wp_tool.py)
├── Makefile                        # Alvos padronizados de build, provas formais e análise estática
├── Dockerfile                      # Ambiente reprodutível com todo o toolchain de verificação
└── certification/                  # [RESTRITO / PROPRIETÁRIO] Pacote de Certificação DO-178C / DO-333 para clientes
    ├── LICENSE-PROPRIETETARY.txt
    ├── docs/                       # PSAC, HLR, LLR, Formal Spec, Coding Standard, RTM, WCET, MC/DC, SAS v1.7.0/v1.9.0 (08), DO-330 TQP/TAS (09/10) e SOI-1..4 (11)
    ├── specs/tla/                  # Especificações formais em TLA+ (TspScheduler, MulticoreTspScheduler, SpscRing, SpaceIsolation, IvshmemIpc, SlotLifecycle, HealthMonitor, PowerManager, Ring3NetDriver, Ring3StorageVtd)
    ├── verification/               # Drivers Frama-C EVA, harness CBMC e regras MISRA cppcheck
    └── scripts/                    # Auditoria de rastreabilidade (check_traceability.py), qualificação TQL-5 (run_tool_qualification.py) e bundle SHA-256 (generate_evidence_bundle.py)
```

---

## Quickstart (WSL2 Ubuntu)

### 1. Instalar ferramentas opcionais no WSL2 (uma única vez)
O ambiente WSL2 já conta com `gcc`, `python3`, `frama-c` (WP + EVA) e `z3`. Para habilitar `make`, `cppcheck`, `clang-tidy`, `cbmc`, `qemu-system-x86_64` e `java` (TLC):

```bash
bash scripts/setup-wsl.sh
```

### 2. Executar o pipeline completo de build e verificação formal
```bash
python3 scripts/build_and_verify.py
```

Ou via `make` (após rodar `setup-wsl.sh`):
```bash
make verify
make verify-clean
make verify-seq
make qemu
make qemu-live
make e2e-qemu
make sdk-build
make sdk-test
make isolation-test
make sbom
make tql5-qual
make m11-test
make hil-audit
make hil-stress
make ivshmem-bench
make m12-test
make sdk-lint
make m13-test
make m14-test
make m16-test
make m17-test
make cppcheck-oss
make m18-test
make studio-test
make studio
make release-check
make evidence-bundle
```
