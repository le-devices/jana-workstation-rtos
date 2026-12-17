# Documentação Pública — JANA RTOS Workstation

**SPDX-License-Identifier: Apache-2.0**

O **JANA RTOS Workstation** é um microkernel **POSIX Multicore** (*IEEE 1003.1-2017 / IEEE 1003.13 PSE51 + subconjunto determinístico PSE52*, alinhado a **CAST-32A / AMC 20-193**) *freestanding* para **x86_64**, projetado para operar como **Pre-launched Real-Time VM** sobre o **ACRN Hypervisor (Hybrid Scenario)** em conjunto com uma **Service VM Linux Workstation**.

## Guias Rápidos
- **Boot e Arquitetura x86_64:** `arch/x86_64/boot.S` inicializa paginação estática (1 GiB em páginas de 2 MiB), configura descritores GDT Ring 0/Ring 3 e slot TSS64, habilita `CR0.WP` e entra em *Long Mode*. `arch/x86_64/cpu.h` e `smp.c` habilitam `IA32_EFER.NXE`, `CR4.SMEP`/`SMAP` e descritores SMP por núcleo alinhados a 64 bytes (`INIT-SIPI-SIPI`/IPI). Compatível com Multiboot1, Multiboot2 e PVH ELF Note (`type=18`).
- **Escalonamento Temporal, Espacial e Multicore (TSP / CAST-32A):** `kernel/tsp_sched.c` implementa o *Major Frame* cíclico estático por núcleo, `kernel/mc_sched.c` coordena a topologia multicore com afinidade exclusiva e exclusão mútua entre núcleos, `kernel/space_part.c` impõe espaços PML4 disjuntos W^X/NX e capacidades direcionais de IPC, e `kernel/spsc_ring.c` provê anel SPSC *lock-free* inter-núcleo.
- **Camada POSIX:** `include/posix/{errno,fcntl,mqueue,sys/mman,time,sched,unistd,pthread,semaphore}.h` e `posix/` fornecem a interface POSIX PSE51/PSE52 determinística (`clock_*`, `clock_nanosleep`, `sched_get_priority_*`, `sysconf`, `write`, `close`, `pthread_create`, `PTHREAD_PRIO_PROTECT`, `sem_*`, `shm_open`, `mmap`, `munmap`, `mq_*`) formalmente verificada sem *heap*.
- **IVSHMEM `hv-land` & Loader Estático:** `drivers/ivshmem.c` (probe PCI BAR0/1/2), `kernel/ivshmem_ipc.c` (fila SPSC bidirecional RTOS ↔ Linux não bloqueante) e `kernel/slot_loader.c` (validação ELF64 W^X + portão `OPERATIONAL`/`MAINTENANCE` + sanitização integral em `uninstall`).
- **Shell de Manutenção em Ring 3:** `shell/jana_shell.c` implementa parser/executor/despachante determinístico sem *heap* (`help`, `status`, `ps`, `cores`, `clock`, `sched`, `mode`, `app list|status|install|start|stop|uninstall`) fora da TCB Ring 0.
- **Cenário ACRN:** Consulte `configs/acrn/hybrid_scenario_reference.xml` para referência de *CPU pinning*, LAPIC passthrough, Intel CAT e IVSHMEM `hv-land`.
- **Melhoria Contínua e Lições Aprendidas (Kaizen):** Consulte [`docs/LESSONS_LEARNED.md`](LESSONS_LEARNED.md) para os padrões verificados, anti-padrões proibidos e evoluções de engenharia acumulados nos Milestones 1, 2 e 3 (consulta obrigatória antes de cada novo milestone conforme [`AGENTS.md`](../AGENTS.md)).

## Pacote de Certificação Comercial (DO-178C / DO-333)
Os artefatos formais completos de certificação (PSAC, HLR, LLR, RTM, modelos TLA+, pacotes de evidência EVA/CBMC/MISRA) são distribuídos separadamente sob licença proprietária no diretório `certification/` para clientes licenciados.
