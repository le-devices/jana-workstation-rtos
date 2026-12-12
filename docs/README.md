# Documentação Pública — JANA RTOS Workstation

**SPDX-License-Identifier: Apache-2.0**

O **JANA RTOS Workstation** é um microkernel **POSIX Multicore** (*IEEE 1003.1-2017 / IEEE 1003.13 PSE51 + subconjunto determinístico PSE52*, alinhado a **CAST-32A / AMC 20-193**) *freestanding* para **x86_64**, projetado para operar como **Pre-launched Real-Time VM** sobre o **ACRN Hypervisor (Hybrid Scenario)** em conjunto com uma **Service VM Linux Workstation**.

## Guias Rápidos
- **Boot e Arquitetura x86_64:** `arch/x86_64/boot.S` inicializa paginação estática (1 GiB em páginas de 2 MiB), habilita `CR0.WP`, entra em *Long Mode* e executa `jana_kmain()`. Compatível com Multiboot1, Multiboot2 e PVH ELF Note (`type=18`).
- **Escalonamento Temporal e Multicore (TSP / CAST-32A):** `kernel/tsp_sched.c` implementa o *Major Frame* cíclico estático por núcleo e `kernel/mc_sched.c` coordena a topologia multicore com afinidade exclusiva de partição por núcleo e exclusão mútua entre núcleos formalmente provada.
- **Camada POSIX:** `include/posix/{errno,time,sched,unistd}.h` e `posix/` fornecem a interface POSIX determinística (incluindo `sysconf(_SC_NPROCESSORS_CONF/_ONLN)`) sobre o núcleo verificado e o driver vUART 16550 (`drivers/vuart.c`).
- **Cenário ACRN:** Consulte `configs/acrn/hybrid_scenario_reference.xml` para referência de *CPU pinning*, LAPIC passthrough, Intel CAT e IVSHMEM `hv-land`.

## Pacote de Certificação Comercial (DO-178C / DO-333)
Os artefatos formais completos de certificação (PSAC, HLR, LLR, RTM, modelos TLA+, pacotes de evidência EVA/CBMC/MISRA) são distribuídos separadamente sob licença proprietária no diretório `certification/` para clientes licenciados.
