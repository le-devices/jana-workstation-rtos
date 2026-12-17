#!/usr/bin/env python3
"""
JANA RTOS Workstation - Validador Estático de Perfis XML ACRN Hybrid Scenario (Milestone 5).
@req HLR-SYS-002, HLR-SYS-005, HLR-PWR-002, HLR-IO-001, HLR-IO-002, HLR-SYS-007
SPDX-License-Identifier: Apache-2.0
"""

from __future__ import annotations

import pathlib
import sys
import xml.etree.ElementTree as ET

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
REF_XML = REPO_ROOT / "configs" / "acrn" / "hybrid_scenario_reference.xml"
VTD_XML = REPO_ROOT / "configs" / "acrn" / "hybrid_scenario_vtd_optional.xml"
ALLOWED_CSTATES = {"C0", "C1", "C1E"}


def _text(node: ET.Element | None, path: str) -> str:
    if node is None:
        return ""
    found = node.find(path)
    return found.text.strip() if (found is not None and found.text is not None) else ""


def validate_profile(xml_path: pathlib.Path, require_vtd_pci: bool) -> list[str]:
    errors: list[str] = []
    if not xml_path.exists():
        return [f"{xml_path}: arquivo XML não encontrado"]

    tree = ET.parse(xml_path)
    root = tree.getroot()
    if root.tag != "acrn-config":
        errors.append(f"{xml_path.name}: elemento raiz deve ser <acrn-config>")
        return errors

    # 1. Intel CAT / RDT
    if _text(root, "./hv/FEATURES/RDT/RDT_ENABLED") != "y":
        errors.append(f"{xml_path.name}: RDT_ENABLED deve ser 'y'")
    clos_nodes = root.findall("./hv/FEATURES/RDT/CLOS_MASK")
    if len(clos_nodes) < 2:
        errors.append(f"{xml_path.name}: mínimo de 2 CLOS_MASK (Linux vs RT-VM) obrigatório")
    else:
        masks = [int((c.text or "0").strip(), 0) for c in clos_nodes[:2]]
        if masks[0] == 0 or masks[1] == 0 or (masks[0] & masks[1]) != 0:
            errors.append(f"{xml_path.name}: CLOS_MASK devem ser não nulos e disjuntos ({masks})")

    # 2. Fixed P-state / C-state capping (HLR-PWR-002)
    pm = root.find("./hv/FEATURES/POWER_MANAGEMENT")
    if pm is None:
        errors.append(f"{xml_path.name}: seção <POWER_MANAGEMENT> ausente")
    else:
        if _text(pm, "HWP_ENABLED") != "n":
            errors.append(f"{xml_path.name}: HWP_ENABLED deve ser 'n'")
        if _text(pm, "TURBO_ENABLED") != "n":
            errors.append(f"{xml_path.name}: TURBO_ENABLED deve ser 'n'")
        if _text(pm, "RTVM_FIXED_PSTATE_LOCKED") != "y":
            errors.append(f"{xml_path.name}: RTVM_FIXED_PSTATE_LOCKED deve ser 'y'")
        if _text(pm, "RTVM_MAX_CSTATE") not in ALLOWED_CSTATES:
            errors.append(f"{xml_path.name}: RTVM_MAX_CSTATE inválido para CAT/RT")
        if _text(pm, "PACKAGE_CSTATE_LIMIT") != "C0":
            errors.append(f"{xml_path.name}: PACKAGE_CSTATE_LIMIT deve ser 'C0'")

    # 3. IVSHMEM hv-land
    if _text(root, "./hv/FEATURES/IVSHMEM/IVSHMEM_ENABLED") != "y":
        errors.append(f"{xml_path.name}: IVSHMEM_ENABLED deve ser 'y'")
    if _text(root, "./hv/FEATURES/IVSHMEM/IVSHMEM_REGION/NAME") != "hv:/jana_ipc_shm":
        errors.append(f"{xml_path.name}: IVSHMEM_REGION/NAME deve ser 'hv:/jana_ipc_shm'")
    iv_size_str = _text(root, "./hv/FEATURES/IVSHMEM/IVSHMEM_REGION/IVSHMEM_SIZE")
    try:
        if int(iv_size_str, 0) <= 0:
            errors.append(f"{xml_path.name}: IVSHMEM_SIZE deve ser positivo")
    except ValueError:
        errors.append(f"{xml_path.name}: IVSHMEM_SIZE inválido ('{iv_size_str}')")
    iv_vms = {
        _text(v, "VM_NAME")
        for v in root.findall("./hv/FEATURES/IVSHMEM/IVSHMEM_REGION/IVSHMEM_VMS/IVSHMEM_VM")
    }
    if not {"JANA_RTOS", "ACRN_Service_VM"}.issubset(iv_vms):
        errors.append(f"{xml_path.name}: IVSHMEM deve conectar JANA_RTOS e ACRN_Service_VM")

    # 4. VMs: CPU pinning, LAPIC passthrough & VT-d separation
    vms = root.findall("./vm")
    rt_vm = next((v for v in vms if _text(v, "load_order") == "PRE_LAUNCHED_VM"), None)
    svc_vm = next((v for v in vms if _text(v, "load_order") == "SERVICE_VM"), None)
    if rt_vm is None or svc_vm is None:
        errors.append(f"{xml_path.name}: exige PRE_LAUNCHED_VM e SERVICE_VM")
        return errors

    if _text(rt_vm, "vm_type") != "RTVM":
        errors.append(f"{xml_path.name}: RT-VM deve ter vm_type=RTVM")
    if _text(rt_vm, "lapic_passthrough") != "y":
        errors.append(f"{xml_path.name}: RT-VM deve habilitar lapic_passthrough='y'")
    if _text(rt_vm, "./os_config/kern_type") != "KERNEL_ELF":
        errors.append(f"{xml_path.name}: RT-VM deve usar kern_type=KERNEL_ELF")
    hpa_size_str = _text(rt_vm, "./memory/hpa_region/size_hpa")
    try:
        if int(hpa_size_str, 0) <= 0:
            errors.append(f"{xml_path.name}: RT-VM memory/hpa_region/size_hpa deve ser > 0")
    except ValueError:
        errors.append(f"{xml_path.name}: RT-VM size_hpa inválido ('{hpa_size_str}')")

    rt_pcpu_list = [_text(p, "pcpu_id") for p in rt_vm.findall("./cpu_affinity/pcpu")]
    svc_pcpu_list = [_text(p, "pcpu_id") for p in svc_vm.findall("./cpu_affinity/pcpu")]
    rt_pcpus = set(rt_pcpu_list)
    svc_pcpus = set(svc_pcpu_list)
    if (
        not rt_pcpu_list
        or not svc_pcpu_list
        or "" in rt_pcpus
        or "" in svc_pcpus
        or len(rt_pcpus) != len(rt_pcpu_list)
        or len(svc_pcpus) != len(svc_pcpu_list)
        or (rt_pcpus & svc_pcpus)
    ):
        errors.append(f"{xml_path.name}: pCPUs entre RT-VM e Service VM inválidos, duplicados ou não disjuntos")
    for p in rt_vm.findall("./cpu_affinity/pcpu"):
        if _text(p, "real_time_vcpu") != "y":
            errors.append(f"{xml_path.name}: pCPU da RT-VM deve marcar real_time_vcpu='y'")

    rt_clos = {_text(p, "clos") for p in rt_vm.findall("./cpu_affinity/pcpu")}
    svc_clos = {_text(p, "clos") for p in svc_vm.findall("./cpu_affinity/pcpu")}
    if not rt_clos or not svc_clos or "" in rt_clos or "" in svc_clos or (rt_clos & svc_clos):
        errors.append(f"{xml_path.name}: CLOS da RT-VM e Service VM devem ser não vazios e disjuntos")

    if require_vtd_pci:
        rt_devs = rt_vm.findall("./pci_devs/pci_dev")
        svc_devs = svc_vm.findall("./pci_devs/pci_dev")
        if not rt_devs or not svc_devs:
            errors.append(f"{xml_path.name}: perfil VT-d exige dispositivos PCIe explícitos em ambas as VMs")
        rt_bdf_list = [_text(d, "bdf") for d in rt_devs]
        svc_bdf_list = [_text(d, "bdf") for d in svc_devs]
        rt_grp_list = [_text(d, "vtd_iommu_group") for d in rt_devs]
        svc_grp_list = [_text(d, "vtd_iommu_group") for d in svc_devs]
        rt_bdfs = set(rt_bdf_list)
        svc_bdfs = set(svc_bdf_list)
        rt_grps = set(rt_grp_list)
        svc_grps = set(svc_grp_list)
        if (
            "" in rt_bdfs
            or "" in svc_bdfs
            or "" in rt_grps
            or "" in svc_grps
            or len(rt_bdfs) != len(rt_bdf_list)
            or len(svc_bdfs) != len(svc_bdf_list)
            or len(rt_grps) != len(rt_grp_list)
            or len(svc_grps) != len(svc_grp_list)
            or (rt_bdfs & svc_bdfs)
            or (rt_grps & svc_grps)
        ):
            errors.append(f"{xml_path.name}: BDFs ou grupos VT-d IOMMU ausentes, duplicados ou sobrepostos")
        for d in rt_devs:
            if not _text(d, "ring3_driver_partition"):
                errors.append(f"{xml_path.name}: dispositivo VT-d na RT-VM deve apontar partição Ring 3")

    return errors


def main() -> int:
    errs: list[str] = []
    errs.extend(validate_profile(REF_XML, require_vtd_pci=False))
    errs.extend(validate_profile(VTD_XML, require_vtd_pci=True))
    if errs:
        for e in errs:
            print(f"[ACRN-XML ERROR] {e}", file=sys.stderr)
        return 1
    print(
        "[ACRN-XML] Perfis hybrid_scenario_reference.xml (padrão) e "
        "hybrid_scenario_vtd_optional.xml (VT-d) válidos (CAT, pinning, P/C-state, IVSHMEM, LAPIC, VT-d)."
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
