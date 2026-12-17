#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""
JANA Studio — Visual ACRN Hybrid Scenario XML Topology Assistant.
@req HLR-IDE-001, HLR-SYS-002, HLR-SYS-005, HLR-PWR-002, HLR-SYS-007
@llr LLR-IDE-002
"""

from __future__ import annotations

import pathlib
import sys
import tempfile
import xml.etree.ElementTree as ET
import xml.sax.saxutils as xml_utils
from typing import Any

from ide import REPO_ROOT

SCRIPTS_DIR = REPO_ROOT / "scripts"
if str(SCRIPTS_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPTS_DIR))

import validate_acrn_xml  # noqa: E402

REF_XML_REL = "configs/acrn/hybrid_scenario_reference.xml"
VTD_XML_REL = "configs/acrn/hybrid_scenario_vtd_optional.xml"


def _txt(node: ET.Element | None, path: str, default: str = "") -> str:
    if node is None:
        return default
    el = node.find(path)
    if el is not None and el.text is not None:
        return el.text.strip()
    return default


def _parse_int(raw: str, default: int = 0) -> int | None:
    val = raw.strip()
    if not val:
        return default
    try:
        return int(val, 0)
    except ValueError:
        return None


def _xe(val: Any) -> str:
    return xml_utils.escape(str(val))


def parse_acrn_xml_to_model(xml_text: str, profile_name: str = "custom.xml", require_vtd: bool = False) -> dict[str, Any]:
    root = ET.fromstring(xml_text)
    if root.tag != "acrn-config":
        raise ValueError("Root XML tag must be <acrn-config>")

    clos_masks = [(el.text or "").strip() for el in root.findall("./hv/FEATURES/RDT/CLOS_MASK")]
    pm = root.find("./hv/FEATURES/POWER_MANAGEMENT")
    iv = root.find("./hv/FEATURES/IVSHMEM/IVSHMEM_REGION")
    iv_vms = [
        {"vm_name": _txt(v, "VM_NAME"), "vbdf": _txt(v, "VBDF")}
        for v in root.findall("./hv/FEATURES/IVSHMEM/IVSHMEM_REGION/IVSHMEM_VMS/IVSHMEM_VM")
    ]

    vms = root.findall("./vm")
    rt_vm = next((v for v in vms if _txt(v, "load_order") == "PRE_LAUNCHED_VM"), None)
    svc_vm = next((v for v in vms if _txt(v, "load_order") == "SERVICE_VM"), None)

    rt_pcpus = [
        {
            "pcpu_id": _parse_int(_txt(p, "pcpu_id", ""), -1),
            "real_time_vcpu": _txt(p, "real_time_vcpu") == "y",
            "clos": _parse_int(_txt(p, "clos", ""), -1),
        }
        for p in (rt_vm.findall("./cpu_affinity/pcpu") if rt_vm is not None else [])
    ]
    svc_pcpus = [
        {
            "pcpu_id": _parse_int(_txt(p, "pcpu_id", ""), -1),
            "clos": _parse_int(_txt(p, "clos", ""), -1),
        }
        for p in (svc_vm.findall("./cpu_affinity/pcpu") if svc_vm is not None else [])
    ]

    rt_pci = [
        {
            "bdf": _txt(d, "bdf"),
            "role": _txt(d, "role"),
            "req": _txt(d, "req"),
            "vtd_iommu_group": _txt(d, "vtd_iommu_group"),
            "msix": _txt(d, "msix") == "y",
            "ring3_driver_partition": _txt(d, "ring3_driver_partition"),
        }
        for d in (rt_vm.findall("./pci_devs/pci_dev") if rt_vm is not None else [])
    ]
    svc_pci = [
        {
            "bdf": _txt(d, "bdf"),
            "role": _txt(d, "role"),
            "vtd_iommu_group": _txt(d, "vtd_iommu_group"),
        }
        for d in (svc_vm.findall("./pci_devs/pci_dev") if svc_vm is not None else [])
    ]

    with tempfile.NamedTemporaryFile("w", suffix=".xml", encoding="utf-8", delete=False) as tf:
        tf.write(xml_text)
        tmp_path = pathlib.Path(tf.name)
    try:
        errors = validate_acrn_xml.validate_profile(tmp_path, require_vtd_pci=require_vtd)
    finally:
        tmp_path.unlink(missing_ok=True)

    return {
        "profile_name": profile_name,
        "default_storage_model": "linux-service-vm-primary-nvme-with-ivshmem-hv-land",
        "require_vtd_pci": require_vtd,
        "valid": len(errors) == 0,
        "errors": errors,
        "hv": {
            "rdt_enabled": _txt(root, "./hv/FEATURES/RDT/RDT_ENABLED") == "y",
            "cdp_enabled": _txt(root, "./hv/FEATURES/RDT/CDP_ENABLED") == "y",
            "clos_masks": clos_masks,
            "power_management": {
                "hwp_enabled": _txt(pm, "HWP_ENABLED") == "y",
                "turbo_enabled": _txt(pm, "TURBO_ENABLED") == "y",
                "rtvm_fixed_pstate_locked": _txt(pm, "RTVM_FIXED_PSTATE_LOCKED") == "y",
                "rtvm_max_cstate": _txt(pm, "RTVM_MAX_CSTATE", "C1E"),
                "package_cstate_limit": _txt(pm, "PACKAGE_CSTATE_LIMIT", "C0"),
            },
            "ivshmem": {
                "enabled": _txt(root, "./hv/FEATURES/IVSHMEM/IVSHMEM_ENABLED") == "y",
                "name": _txt(iv, "NAME"),
                "size_mb": _parse_int(_txt(iv, "IVSHMEM_SIZE", "2"), 0),
                "vms": iv_vms,
            },
        },
        "rt_vm": {
            "name": _txt(rt_vm, "name", "JANA_RTOS"),
            "vm_type": _txt(rt_vm, "vm_type", "RTVM"),
            "lapic_passthrough": _txt(rt_vm, "lapic_passthrough") == "y",
            "start_hpa": _txt(rt_vm, "./memory/hpa_region/start_hpa", "0x100000000"),
            "size_hpa_mb": _parse_int(_txt(rt_vm, "./memory/hpa_region/size_hpa", "256"), 0),
            "kern_type": _txt(rt_vm, "./os_config/kern_type", "KERNEL_ELF"),
            "kern_load_addr": _txt(rt_vm, "./os_config/kern_load_addr", "0x100000"),
            "kern_entry_addr": _txt(rt_vm, "./os_config/kern_entry_addr", "0x100000"),
            "pcpus": rt_pcpus,
            "pci_devs": rt_pci,
        },
        "service_vm": {
            "name": _txt(svc_vm, "name", "ACRN_Service_VM"),
            "pcpus": svc_pcpus,
            "pci_devs": svc_pci,
        },
    }


def generate_acrn_xml_from_model(model: dict[str, Any]) -> dict[str, Any]:
    """Generate ACRN Hybrid Scenario XML from visual topology model and validate via validate_acrn_xml.py."""
    hv = model.get("hv", {})
    pm = hv.get("power_management", {})
    iv = hv.get("ivshmem", {})
    rt = model.get("rt_vm", {})
    svc = model.get("service_vm", {})

    clos_masks = hv.get("clos_masks", ["0x0ff", "0xf00"])
    if len(clos_masks) < 2:
        clos_masks = ["0x0ff", "0xf00"]

    rt_pcpus = rt.get("pcpus", [{"pcpu_id": 2, "real_time_vcpu": True, "clos": 1}, {"pcpu_id": 3, "real_time_vcpu": True, "clos": 1}])
    svc_pcpus = svc.get("pcpus", [{"pcpu_id": 0, "clos": 0}, {"pcpu_id": 1, "clos": 0}])
    rt_pci = rt.get("pci_devs", [])
    svc_pci = svc.get("pci_devs", [])
    require_vtd = bool(model.get("require_vtd_pci", False) or rt_pci)

    lines = [
        '<?xml version="1.0" encoding="utf-8"?>',
        "<!--",
        "  JANA RTOS Workstation - ACRN Hybrid Scenario generated by JANA Studio",
        "  SPDX-License-Identifier: Apache-2.0",
        "  Rastreabilidade: HLR-IDE-001, HLR-SYS-002, HLR-SYS-005, HLR-PWR-002",
        "-->",
        "<acrn-config>",
        "  <hv>",
        "    <FEATURES>",
        "      <RDT>",
        f"        <RDT_ENABLED>{'y' if hv.get('rdt_enabled', True) else 'n'}</RDT_ENABLED>",
        f"        <CDP_ENABLED>{'y' if hv.get('cdp_enabled', False) else 'n'}</CDP_ENABLED>",
    ]
    for mask in clos_masks:
        lines.append(f"        <CLOS_MASK>{_xe(mask)}</CLOS_MASK>")
    lines.extend(
        [
            "      </RDT>",
            "      <POWER_MANAGEMENT>",
            f"        <HWP_ENABLED>{'y' if pm.get('hwp_enabled', False) else 'n'}</HWP_ENABLED>",
            f"        <TURBO_ENABLED>{'y' if pm.get('turbo_enabled', False) else 'n'}</TURBO_ENABLED>",
            f"        <RTVM_FIXED_PSTATE_LOCKED>{'y' if pm.get('rtvm_fixed_pstate_locked', True) else 'n'}</RTVM_FIXED_PSTATE_LOCKED>",
            f"        <RTVM_MAX_CSTATE>{_xe(pm.get('rtvm_max_cstate', 'C1E'))}</RTVM_MAX_CSTATE>",
            f"        <PACKAGE_CSTATE_LIMIT>{_xe(pm.get('package_cstate_limit', 'C0'))}</PACKAGE_CSTATE_LIMIT>",
            "      </POWER_MANAGEMENT>",
            "      <IVSHMEM>",
            f"        <IVSHMEM_ENABLED>{'y' if iv.get('enabled', True) else 'n'}</IVSHMEM_ENABLED>",
            "        <IVSHMEM_REGION>",
            f"          <NAME>{_xe(iv.get('name', 'hv:/jana_ipc_shm'))}</NAME>",
            f"          <IVSHMEM_SIZE>{int(iv.get('size_mb', 2))}</IVSHMEM_SIZE>",
            "          <IVSHMEM_VMS>",
            "            <IVSHMEM_VM>",
            f"              <VM_NAME>{_xe(rt.get('name', 'JANA_RTOS'))}</VM_NAME>",
            "              <VBDF>00:08.0</VBDF>",
            "            </IVSHMEM_VM>",
            "            <IVSHMEM_VM>",
            f"              <VM_NAME>{_xe(svc.get('name', 'ACRN_Service_VM'))}</VM_NAME>",
            "              <VBDF>00:08.0</VBDF>",
            "            </IVSHMEM_VM>",
            "          </IVSHMEM_VMS>",
            "        </IVSHMEM_REGION>",
            "      </IVSHMEM>",
            "    </FEATURES>",
            "  </hv>",
            '  <vm id="0">',
            "    <load_order>PRE_LAUNCHED_VM</load_order>",
            f"    <name>{_xe(rt.get('name', 'JANA_RTOS'))}</name>",
            f"    <vm_type>{_xe(rt.get('vm_type', 'RTVM'))}</vm_type>",
            f"    <lapic_passthrough>{'y' if rt.get('lapic_passthrough', True) else 'n'}</lapic_passthrough>",
            "    <cpu_affinity>",
        ]
    )
    for p in rt_pcpus:
        lines.extend(
            [
                "      <pcpu>",
                f"        <pcpu_id>{int(p['pcpu_id'])}</pcpu_id>",
                f"        <real_time_vcpu>{'y' if p.get('real_time_vcpu', True) else 'n'}</real_time_vcpu>",
                f"        <clos>{int(p.get('clos', 1))}</clos>",
                "      </pcpu>",
            ]
        )
    lines.extend(
        [
            "    </cpu_affinity>",
            "    <memory>",
            "      <hpa_region>",
            f"        <start_hpa>{_xe(rt.get('start_hpa', '0x100000000'))}</start_hpa>",
            f"        <size_hpa>{int(rt.get('size_hpa_mb', 256))}</size_hpa>",
            "      </hpa_region>",
            "    </memory>",
            "    <os_config>",
            f"      <name>{_xe(rt.get('name', 'JANA_RTOS'))}</name>",
            f"      <kern_type>{_xe(rt.get('kern_type', 'KERNEL_ELF'))}</kern_type>",
            "      <kern_mod>jana_rtos_mod</kern_mod>",
            f"      <kern_load_addr>{_xe(rt.get('kern_load_addr', '0x100000'))}</kern_load_addr>",
            f"      <kern_entry_addr>{_xe(rt.get('kern_entry_addr', '0x100000'))}</kern_entry_addr>",
            "    </os_config>",
            '    <console_vuart id="0"><base>0x3F8</base></console_vuart>',
            '    <communication_vuart id="1"><base>0x2F8</base><target_vm_id>1</target_vm_id><target_uart_id>1</target_uart_id></communication_vuart>',
        ]
    )
    if rt_pci:
        lines.append("    <pci_devs>")
        for d in rt_pci:
            lines.extend(
                [
                    "      <pci_dev>",
                    f"        <bdf>{_xe(d.get('bdf', ''))}</bdf>",
                    f"        <role>{_xe(d.get('role', 'CRITICAL_DEVICE'))}</role>",
                    f"        <req>{_xe(d.get('req', 'HLR-IO-001'))}</req>",
                    f"        <vtd_iommu_group>{_xe(d.get('vtd_iommu_group', ''))}</vtd_iommu_group>",
                    f"        <msix>{'y' if d.get('msix', True) else 'n'}</msix>",
                    f"        <ring3_driver_partition>{_xe(d.get('ring3_driver_partition', 'ring3_drv'))}</ring3_driver_partition>",
                    "      </pci_dev>",
                ]
            )
        lines.append("    </pci_devs>")
    lines.extend(
        [
            "  </vm>",
            '  <vm id="1">',
            "    <load_order>SERVICE_VM</load_order>",
            f"    <name>{_xe(svc.get('name', 'ACRN_Service_VM'))}</name>",
            "    <cpu_affinity>",
        ]
    )
    for p in svc_pcpus:
        lines.extend(
            [
                "      <pcpu>",
                f"        <pcpu_id>{int(p['pcpu_id'])}</pcpu_id>",
                f"        <clos>{int(p.get('clos', 0))}</clos>",
                "      </pcpu>",
            ]
        )
    lines.extend(
        [
            "    </cpu_affinity>",
            '    <communication_vuart id="1"><base>0x2F8</base><target_vm_id>0</target_vm_id><target_uart_id>1</target_uart_id></communication_vuart>',
        ]
    )
    if svc_pci:
        lines.append("    <pci_devs>")
        for d in svc_pci:
            lines.extend(
                [
                    "      <pci_dev>",
                    f"        <bdf>{_xe(d.get('bdf', ''))}</bdf>",
                    f"        <role>{_xe(d.get('role', 'WORKSTATION_DEVICE'))}</role>",
                    f"        <vtd_iommu_group>{_xe(d.get('vtd_iommu_group', ''))}</vtd_iommu_group>",
                    "      </pci_dev>",
                ]
            )
        lines.append("    </pci_devs>")
    lines.extend(["  </vm>", "</acrn-config>", ""])
    xml_out = "\n".join(lines)

    with tempfile.NamedTemporaryFile("w", suffix=".xml", encoding="utf-8", delete=False) as tf:
        tf.write(xml_out)
        tmp_path = pathlib.Path(tf.name)
    try:
        errors = validate_acrn_xml.validate_profile(tmp_path, require_vtd_pci=require_vtd)
    finally:
        tmp_path.unlink(missing_ok=True)

    return {
        "valid": len(errors) == 0,
        "errors": errors,
        "require_vtd_pci": require_vtd,
        "xml": xml_out,
    }


def get_profiles_summary() -> dict[str, Any]:
    ref_path = REPO_ROOT / REF_XML_REL
    vtd_path = REPO_ROOT / VTD_XML_REL
    profiles: list[dict[str, Any]] = []
    if ref_path.exists():
        profiles.append(
            parse_acrn_xml_to_model(ref_path.read_text(encoding="utf-8"), profile_name=REF_XML_REL, require_vtd=False)
        )
    if vtd_path.exists():
        profiles.append(
            parse_acrn_xml_to_model(vtd_path.read_text(encoding="utf-8"), profile_name=VTD_XML_REL, require_vtd=True)
        )
    return {
        "default_profile": REF_XML_REL,
        "default_storage_policy": "Principal SSD/NVMe owned by Linux Service VM; RTOS uses exclusive RAM + IVSHMEM hv-land",
        "profiles": profiles,
    }
