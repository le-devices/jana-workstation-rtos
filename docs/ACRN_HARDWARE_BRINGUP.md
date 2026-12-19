<!-- SPDX-License-Identifier: Apache-2.0 -->
# Guia de Bring-Up em Hardware Intel x86_64 e ACRN Hypervisor — JANA RTOS Workstation

Este guia documenta a implantação física do **JANA RTOS Workstation v1.0.0** como **Pre-launched Real-Time VM (`RTVM`)** sobre o **ACRN Hypervisor (Hybrid Scenario)** em conjunto com uma **Service VM Linux Workstation**.

---

## 1. Requisitos de Plataforma Intel e Checklist BIOS/UEFI

### 1.1 Requisitos Mínimos de Hardware (`HLR-SYS-002`, `HLR-SYS-005`, `HLR-PWR-002`)
- Processador **Intel Core (11ª a 13ª geração) / Xeon / Atom** compatível com **ACRN Hypervisor**:
  - **Intel VT-x** + **EPT** (*Extended Page Tables*)
  - **Intel VT-d** (IOMMU) para isolamento DMA e passthrough opcional
  - **Intel RDT / CAT** (*Cache Allocation Technology*, `CLOS`) para isolamento de cache L2/L3 entre Linux e RT-VM
  - **LAPIC Passthrough** para interrupções diretas sem *VM-exit*
- Mínimo de **4 núcleos físicos** recomendados (`pCPU 0..1` para *Service VM* Linux, `pCPU 2..3` exclusivos para **JANA RTOS Workstation**).

### 1.2 Configuração Determinística BIOS/UEFI
1. **Habilitar:** `Intel Virtualization Technology (VT-x)`, `Intel VT-d / IOMMU`, `x2APIC` (conforme perfil ACRN da placa).
2. **Desabilitar (obrigatório para determinismo temporal / CAST-32A):**
   - `Intel Turbo Boost` / `Max Turbo`
   - `Intel Speed Shift (HWP)` e `SpeedStep / EIST` dinâmico (P-state fixo)
   - `Package C-State Limit` → fixar em **`C0`** (permitir apenas *core C-states* limitados `C0`/`C1`/`C1E` via `kernel/power_mgr.c` sob `HLR-PWR-001`..`002`)
   - `Hyper-Threading (SMT)` nos núcleos dedicados à RT-VM (evita interferência entre *siblings*)

---

## 2. Perfis de Cenário ACRN (Modelo Padrão vs. VT-d Opcional)

| Perfil | Arquivo | Armazenamento Principal | Dispositivos VT-d na RT-VM |
| :--- | :--- | :--- | :--- |
| **Padrão (Recomendado)** | [`configs/acrn/hybrid_scenario_reference.xml`](../configs/acrn/hybrid_scenario_reference.xml) | **SSD/NVMe principal na Service VM Linux** (persistência RT-VM não bloqueante via IVSHMEM `hv-land`) | Nenhum (comunicação via IVSHMEM `hv-land` + vUART) |
| **Opcional (Missão Independente)** | [`configs/acrn/hybrid_scenario_vtd_optional.xml`](../configs/acrn/hybrid_scenario_vtd_optional.xml) | **SSD/NVMe principal permanece no Linux** | Ethernet TSN (`ring3_eth.c`), xHCI *allowlist* opcional (`ring3_vtd_io.c`), NVMe secundário bruto opcional (`ring3_nvme.c`) |

> [!IMPORTANT]
> O modelo padrão (**SSD principal controlado exclusivamente pela Service VM Linux**) permanece sempre como configuração oficial de referência (`hybrid_scenario_reference.xml`).

---

## 3. Verificação Pré-Voo Automatizada

Antes de gravar a imagem no alvo físico ou gerar o pacote ACRN, execute no WSL2/Linux:

```bash
make kernel
python3 scripts/acrn_deploy_check.py --hardware-probe
```

Ou via alvo padronizado:

```bash
make release-check
```

O validador verifica:
- Cabeçalhos **Multiboot1** (`0x1BADB002`), **Multiboot2** (`0xE85250D6`) e nota **PVH** (`Xen` / `0x00000012`) nos primeiros 8 KiB de `build/jana-rtos.elf`;
- Política estrita **W^X** (`0` segmentos `RWE`), **`0` símbolos indefinidos** (`nm -u`) e **`0` instruções SSE/MMX/FPU** (`objdump -d`);
- Validade de ambos os perfis XML ACRN (`validate_acrn_xml.py`): `CLOS_MASK` disjuntas, `pCPU` pinning exclusivo, `<POWER_MANAGEMENT>` travado sem HWP/Turbo, `IVSHMEM hv-land` e separação IOMMU VT-d.

---

## 4. Implantação no Hypervisor ACRN e Service VM Linux

1. **Gerar binários ACRN** usando o ACRN Configurator com `configs/acrn/hybrid_scenario_reference.xml` (ou `hybrid_scenario_vtd_optional.xml`) e o `board.xml` extraído do Board Inspector da placa-mãe.
2. **Copiar o kernel da RT-VM:**
   - Posicione `build/jana-rtos.elf` no caminho configurado em `<os_config><kern_mod>` (ex.: `/boot/jana-rtos.elf`).
   - Certifique-se de que o SHA-256 coincide com o manifesto gerado por `python3 scripts/build_release_manifest.py`.
3. **Configurar a Service VM Linux Workstation:**
   - Kernel Linux compilado com `CONFIG_ACRN_HSM=y` e módulo `uio_ivshmem`.
   - Verificar presença dos dispositivos:
     - `/dev/acrn_hsm`
     - `/dev/uio0` (memória compartilhada **IVSHMEM `hv-land`** `hv:/jana_ipc_shm`)
     - `/dev/ttyS1` (ou vUART designado para o **Shell de Manutenção em Ring 3**)
4. **Compilar e conectar o peer Linux e o JANA Studio:**
   ```bash
   make studio-native
   ./build/ide/jana_linux_peer --dev /dev/uio0 status
   make studio
   ```
   Abra **JANA Studio** em `http://127.0.0.1:8765` (executando integralmente no Linux — zero *footprint* na TCB em Ring 0 do RTOS).

---

## 5. Checklist de Aceitação HIL (Hardware-in-the-Loop)

- [ ] **Boot Determinístico:** RT-VM inicia antes da Service VM Linux e emite `[JANA] SELFTEST PASS` na vUART.
- [ ] **Proteções de Hardware:** Confirmar `[JANA] HW WP=1 NXE=1 SMEP=1 SMAP=1 SMP=64B_ALIGNED GDT+TSS64=OK`.
- [ ] **Isolamento Intel CAT (`CLOS`):** Medir *jitter* de tick na RT-VM sob carga intensa de compilação/GPU no Linux; validar ausência de perda de *deadline*.
- [ ] **Segurança de Energia (`HLR-PWR-001`..`003`):** Confirmar `fixed_pstate_locked=1`, `RTVM_MAX_CSTATE <= C1E` e `PACKAGE_CSTATE_LIMIT=C0`.
- [ ] **Deploy em Slot Estático (`HLR-SHELL-003`/`005`):** Confirmar negação de `app install` em `OPERATIONAL`, instalação assinada em `MAINTENANCE` e `scrub_zero=OK` após `app uninstall`.
- [ ] **Resiliência à Falha do Linux (`HLR-IO-003`):** Congelar/reiniciar a Service VM Linux e confirmar transição `ONLINE -> LOST -> SAFE_DEGRADED` no Health Monitor sem interromper o *Major Frame* TSP (e continuidade TX/RX se `ring3_eth.c` VT-d estiver habilitado).
- [ ] **Evidência WCET em Alvo Real:** Coletar medições físicas de tempo de execução (*High-Water Mark*) para complementar a análise estática em `certification/docs/06-wcet-analysis.md`.
