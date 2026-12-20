#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""
JANA RTOS Workstation — Intel/ACRN Day 1 Hardware Readiness Audit & Board XML Diff Tool (Milestone 12).
@req HLR-SYS-002, HLR-SYS-005, HLR-PWR-002, HLR-IO-001, HLR-IO-002, HLR-SYS-007
@llr LLR-BOOT-002, LLR-BOOT-003, LLR-ARCH-003

Audits physical Intel/ACRN target readiness (VT-x/EPT, VT-d/DMAR/IOMMU, Intel RDT/CAT CLOS,
P-state/C-state determinism, SMT/pCPU topology, PCI BDFs & storage policy, ACRN runtime)
from:
  1. Live read-only Linux host probe (--local-probe, default)
  2. Offline synthetic JSON hardware fixture (--fixture <path.json>)
  3. Offline ACRN Board Inspector XML (--board-xml <board.xml>)

Generates structured JSON + Markdown reports and concrete ACRN Scenario XML guidance/diff
against configs/acrn/hybrid_scenario_reference.xml (default: Linux Service VM owns main SSD)
or configs/acrn/hybrid_scenario_vtd_optional.xml (--vtd-optional).
"""

from __future__ import annotations

import argparse
import difflib
import json
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET
from typing import Any

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
SCRIPTS_DIR = REPO_ROOT / "scripts"
if str(SCRIPTS_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPTS_DIR))

import validate_acrn_xml  # noqa: E402

ALLOWED_RTVM_CSTATES = {"C0", "C1", "C1E"}
DEFAULT_STORAGE_POLICY = "Linux Service VM owns main SSD; NVMe/xHCI VT-d strictly optional"


def _norm_iommu_group(val: Any) -> str:
    """Normalize an IOMMU group identifier without dropping valid group 0."""
    if val is None:
        return ""
    s = str(val).strip()
    return s


def _safe_int(val: Any, default: int = 0) -> int:
    if val is None:
        return default
    try:
        return int(str(val).strip(), 0)
    except (ValueError, TypeError):
        return default


def _normalize_cstate_name(raw: str) -> str:
    """Normalize Linux cpuidle / BIOS C-state names (e.g. 'POLL'->'C0', 'C1E-ADL'->'C1E')."""
    s = (raw or "").strip().upper()
    if not s or s == "UNKNOWN":
        return "unknown"
    if s == "POLL":
        return "C0"
    m = re.match(r"^(C\d+E?)(?:[-_].*)?$", s)
    if m:
        return m.group(1)
    return s


def _decode_acrn_pci_bdf(bus_addr: str, dev_addr: str) -> str:
    """Decode ACRN Board Inspector v3.x <bus address> + <device address> into BB:DD.F."""
    bus_num = _safe_int(bus_addr, 0) & 0xFF
    dval = _safe_int(dev_addr, -1)
    if dval < 0:
        return ""
    # ACRN v3.x encodes device address as (dev << 16) | func (e.g. 0x00020000 -> dev 2, func 0)
    # or (bus << 16) | (dev << 11) | (func << 8) in some versions; handle standard ACPI _ADR (dev<<16|func)
    dev = (dval >> 16) & 0x1F
    func = dval & 0x7
    return f"{bus_num:02x}:{dev:02x}.{func}"


def _read_text_safe(path: pathlib.Path) -> str:
    try:
        if path.exists():
            return path.read_text(encoding="utf-8", errors="ignore").strip()
    except OSError:
        pass
    return ""


def _classify_pci_desc(desc: str, class_hex: str = "") -> str:
    low = desc.lower()
    if class_hex.startswith("0x0108") or "non-volatile memory" in low or "nvme" in low:
        return "nvme"
    if class_hex.startswith("0x0200") or "ethernet" in low:
        return "ethernet"
    if class_hex.startswith("0x0c03") or "xhci" in low or "usb controller" in low:
        return "xhci"
    if class_hex.startswith("0x0300") or "vga" in low or "display controller" in low or "graphics" in low:
        return "gpu"
    if class_hex.startswith("0x0106") or "sata" in low or "ahci" in low:
        return "sata"
    return "other"


def _probe_pci_devices() -> tuple[list[dict[str, Any]], dict[str, list[str]]]:
    iommu_groups: dict[str, list[str]] = {}
    bdf_to_group: dict[str, str] = {}
    iommu_root = pathlib.Path("/sys/kernel/iommu_groups")
    if iommu_root.exists():
        for grp_dir in sorted(iommu_root.iterdir(), key=lambda p: int(p.name) if p.name.isdigit() else 999999):
            devs_dir = grp_dir / "devices"
            if not devs_dir.is_dir():
                continue
            bdfs: list[str] = []
            for dev in sorted(devs_dir.iterdir()):
                short_bdf = dev.name[5:] if dev.name.startswith("0000:") else dev.name
                bdfs.append(short_bdf)
                bdf_to_group[short_bdf] = grp_dir.name
            if bdfs:
                iommu_groups[grp_dir.name] = bdfs

    pci_devices: list[dict[str, Any]] = []
    lspci_desc: dict[str, str] = {}
    if shutil.which("lspci"):
        try:
            proc = subprocess.run(["lspci", "-nn"], text=True, capture_output=True, timeout=10)
            if proc.returncode == 0:
                for line in proc.stdout.splitlines():
                    m = re.match(r"^(?:[0-9a-fA-F]{4}:)?([0-9a-fA-F]{2}:[0-9a-fA-F]{2}\.[0-7])\s+(.+)$", line.strip())
                    if m:
                        lspci_desc[m.group(1).lower()] = m.group(2).strip()
        except Exception:
            pass

    pci_root = pathlib.Path("/sys/bus/pci/devices")
    if pci_root.exists():
        for dev in sorted(pci_root.iterdir()):
            short_bdf = (dev.name[5:] if dev.name.startswith("0000:") else dev.name).lower()
            cls_hex = _read_text_safe(dev / "class").lower()
            desc = lspci_desc.get(short_bdf, f"PCI device class={cls_hex or 'unknown'}")
            role = _classify_pci_desc(desc, cls_hex)
            pci_devices.append(
                {
                    "bdf": short_bdf,
                    "class": cls_hex,
                    "role": role,
                    "desc": desc,
                    "iommu_group": bdf_to_group.get(short_bdf, ""),
                }
            )
    elif lspci_desc:
        for bdf, desc in sorted(lspci_desc.items()):
            pci_devices.append(
                {
                    "bdf": bdf,
                    "class": "",
                    "role": _classify_pci_desc(desc),
                    "desc": desc,
                    "iommu_group": bdf_to_group.get(bdf, ""),
                }
            )

    return pci_devices, iommu_groups


def probe_local_hardware() -> dict[str, Any]:
    """Read-only probe of local Linux/WSL2 host for Intel/ACRN hardware readiness."""
    cpu_flags: set[str] = set()
    vmx_flags: set[str] = set()
    cpu_model = "unknown"
    logical_cpus = 0
    core_pairs: set[tuple[str, str]] = set()
    phys_id = "0"
    core_id = "0"
    proc_id = "0"
    physical_pcpus: list[int] = []
    seen_core_keys: set[tuple[str, str]] = set()

    cpuinfo = pathlib.Path("/proc/cpuinfo")
    if cpuinfo.exists():
        blocks = cpuinfo.read_text(encoding="utf-8", errors="ignore").split("\n\n")
        for blk in blocks:
            if not blk.strip():
                continue
            kv: dict[str, str] = {}
            for line in blk.splitlines():
                if ":" in line:
                    k, v = line.split(":", 1)
                    kv[k.strip()] = v.strip()
            if "processor" in kv:
                logical_cpus += 1
                proc_id = kv["processor"]
                phys_id = kv.get("physical id", "0")
                core_id = kv.get("core id", proc_id)
                key = (phys_id, core_id)
                core_pairs.add(key)
                if key not in seen_core_keys and proc_id.isdigit():
                    seen_core_keys.add(key)
                    physical_pcpus.append(int(proc_id))
            if cpu_model == "unknown" and "model name" in kv:
                cpu_model = kv["model name"]
            if not cpu_flags and "flags" in kv:
                cpu_flags.update(kv["flags"].split())
            if not vmx_flags and "vmx flags" in kv:
                vmx_flags.update(kv["vmx flags"].split())

    if not physical_pcpus and logical_cpus > 0:
        physical_pcpus = list(range(logical_cpus))

    smt_active_str = _read_text_safe(pathlib.Path("/sys/devices/system/cpu/smt/active"))
    if smt_active_str in {"0", "1"}:
        smt_enabled: bool | None = smt_active_str == "1"
    elif logical_cpus > 0 and len(core_pairs) > 0:
        smt_enabled = logical_cpus > len(core_pairs)
    else:
        smt_enabled = None

    cmdline = _read_text_safe(pathlib.Path("/proc/cmdline"))
    dmar_present = pathlib.Path("/sys/firmware/acpi/tables/DMAR").exists()

    # Intel RDT / CAT detection (never fabricate CLOS/CBM when resctrl is unmounted)
    cat_flag = bool({"cat_l3", "cat_l2"} & cpu_flags)
    clos_count = 0
    cbm_len = 0
    resctrl_mounted = False
    for cache_lvl in ("L3", "L2"):
        resctrl_info = pathlib.Path(f"/sys/fs/resctrl/info/{cache_lvl}")
        if resctrl_info.exists():
            resctrl_mounted = True
            cat_flag = True
            nc = _read_text_safe(resctrl_info / "num_closids")
            cm = _read_text_safe(resctrl_info / "cbm_mask")
            if nc.isdigit():
                clos_count = int(nc)
            if cm:
                try:
                    cbm_len = bin(int(cm, 16)).count("1")
                except ValueError:
                    pass
            if clos_count > 0:
                break

    # P-state / Turbo / HWP / C-state detection
    no_turbo = _read_text_safe(pathlib.Path("/sys/devices/system/cpu/intel_pstate/no_turbo"))
    turbo_enabled: bool | None = None
    if no_turbo in {"0", "1"}:
        turbo_enabled = no_turbo == "0"

    hwp_dyn = _read_text_safe(pathlib.Path("/sys/devices/system/cpu/intel_pstate/hwp_dynamic_boost"))
    hwp_enabled: bool | None = None
    if hwp_dyn in {"0", "1"}:
        hwp_enabled = hwp_dyn == "1"
    elif "hwp" in cpu_flags and "intel_pstate=disable" not in cmdline:
        hwp_enabled = True

    governors: set[str] = set()
    cpu_sys = pathlib.Path("/sys/devices/system/cpu")
    if cpu_sys.exists():
        for gov_p in cpu_sys.glob("cpu[0-9]*/cpufreq/scaling_governor"):
            g = _read_text_safe(gov_p)
            if g:
                governors.add(g)

    max_cstate = "unknown"
    m_cs = re.search(r"intel_idle\.max_cstate=(\d+)", cmdline)
    if m_cs:
        c_idx = int(m_cs.group(1))
        max_cstate = "C0" if c_idx == 0 else (f"C1" if c_idx == 1 else f"C{c_idx}")
    else:
        cstate_names: list[str] = []
        idle_dir = pathlib.Path("/sys/devices/system/cpu/cpu0/cpuidle")
        if idle_dir.exists():
            state_dirs = sorted(
                idle_dir.glob("state[0-9]*"),
                key=lambda p: _safe_int(p.name[5:], 9999),
            )
            for st in state_dirs:
                dis = _read_text_safe(st / "disable")
                name = _read_text_safe(st / "name")
                if name and dis != "1":
                    cstate_names.append(_normalize_cstate_name(name))
        if cstate_names:
            max_cstate = cstate_names[-1]

    pci_devices, iommu_groups = _probe_pci_devices()
    uio_devs = sorted(str(p) for p in pathlib.Path("/dev").glob("uio*")) if pathlib.Path("/dev").exists() else []
    board_name = _read_text_safe(pathlib.Path("/sys/devices/virtual/dmi/id/board_name")) or "local-host"

    return {
        "source": "local-probe",
        "board_name": board_name,
        "cpu_model": cpu_model,
        "cpu_flags": sorted(cpu_flags | vmx_flags),
        "physical_cores": sorted(set(physical_pcpus)),
        "logical_cpus": logical_cpus,
        "smt_enabled": smt_enabled,
        "vmx_supported": "vmx" in cpu_flags,
        "ept_supported": ("ept" in cpu_flags) or ("ept" in vmx_flags),
        "x2apic_supported": "x2apic" in cpu_flags,
        "vtd_dmar_present": dmar_present,
        "iommu_groups": iommu_groups,
        "kernel_cmdline": cmdline,
        "rdt_cat_supported": cat_flag,
        "resctrl_mounted": resctrl_mounted,
        "cat_clos_count": clos_count,
        "cat_cbm_len": cbm_len,
        "hwp_enabled": hwp_enabled,
        "turbo_enabled": turbo_enabled,
        "scaling_governors": sorted(governors),
        "max_cstate_detected": max_cstate,
        "package_cstate_limit": "C0" if "processor.max_cstate=1" in cmdline else "unknown",
        "ram_high_regions": [{"start_hpa": "0x100000000", "size_mib": 1024}],
        "pci_devices": pci_devices,
        "acrn_hsm_present": pathlib.Path("/dev/acrn_hsm").exists(),
        "uio_devices": uio_devs,
        "acrnctl_available": shutil.which("acrnctl") is not None,
    }


def load_board_xml_snapshot(board_xml_path: pathlib.Path) -> dict[str, Any]:
    """Parse an ACRN Board Inspector XML (v3.x or v2.x/normalized) into a hardware snapshot."""
    tree = ET.parse(board_xml_path)
    root = tree.getroot()
    board_name = root.attrib.get("board", board_xml_path.stem)

    def _txt(xpath: str) -> str:
        n = root.find(xpath)
        return n.text.strip() if (n is not None and n.text) else ""

    cpu_model = _txt("./CPU_BRAND") or _txt("./processors/model") or "Intel ACRN Target"
    flags_text = _txt("./CPU_FLAGS") or _txt("./processors/flags")
    cpu_flags = sorted(set(flags_text.split())) if flags_text else []

    # Physical cores & logical CPUs:
    # 1. ACRN v3.x Board Inspector: <processors><die><core><thread><cpu_id>
    # 2. Normalized <processors>/<pcpu>
    # 3. ACRN v2.x <CPU_PROCESSOR_INFO>
    phys_cores: list[int] = []
    logical_cpus = 0
    inferred_smt: bool | None = None
    core_nodes = root.findall("./processors//core")
    if core_nodes:
        max_threads_per_core = 0
        for core_el in core_nodes:
            threads = core_el.findall("./thread")
            max_threads_per_core = max(max_threads_per_core, len(threads))
            core_cpu_ids: list[int] = []
            for th in threads:
                cid_txt = (th.findtext("cpu_id") or th.attrib.get("cpu_id") or "").strip()
                if cid_txt.isdigit():
                    core_cpu_ids.append(int(cid_txt))
            logical_cpus += len(core_cpu_ids) if core_cpu_ids else len(threads)
            if core_cpu_ids:
                phys_cores.append(min(core_cpu_ids))
            elif core_el.attrib.get("id", "").isdigit():
                phys_cores.append(int(core_el.attrib["id"]))
        if max_threads_per_core > 0:
            inferred_smt = max_threads_per_core > 1
    if not phys_cores:
        for p in root.findall("./processors/pcpu"):
            cid = p.attrib.get("id") or (p.text.strip() if p.text else "")
            if cid.isdigit():
                phys_cores.append(int(cid))
    if not phys_cores:
        cpu_info_txt = _txt("./CPU_PROCESSOR_INFO")
        if cpu_info_txt:
            phys_cores = sorted({int(x) for x in re.findall(r"\b(\d+)\b", cpu_info_txt)})
    phys_cores = sorted(set(phys_cores))
    if logical_cpus == 0:
        logical_cpus = len(phys_cores)

    # CLOS / CAT info (supports ACRN v3.x <caches><cache><capability id="CAT">, <l3_cat>, and v2.x <CLOS_INFO>)
    clos_info_txt = _txt("./CLOS_INFO")
    cat_supported = ("cat_l3" in cpu_flags) or ("cat_l2" in cpu_flags) or ("L3" in clos_info_txt) or ("L2" in clos_info_txt)
    clos_count = 0
    cbm_len = 0
    m_clos = re.search(r"clos\s*max\s*:\s*(\d+)", clos_info_txt, re.IGNORECASE)
    if m_clos:
        clos_count = int(m_clos.group(1))
    m_mask = re.search(r"mask\s*max\s*:\s*(0x[0-9a-fA-F]+)", clos_info_txt, re.IGNORECASE)
    if m_mask:
        cbm_len = bin(int(m_mask.group(1), 16)).count("1")

    # ACRN v3.x <caches><cache level="3|2"><capability id="CAT">
    v3_cat_candidates: list[tuple[int, int, int]] = []
    for cache_el in root.findall("./caches/cache"):
        lvl = _safe_int(cache_el.attrib.get("level"), 0)
        for cap_el in cache_el.findall("./capability"):
            if (cap_el.attrib.get("id") or "").upper() in {"CAT", "L3_CAT", "L2_CAT"}:
                c_num = _safe_int(cap_el.findtext("clos_number"), 0)
                c_len = _safe_int(cap_el.findtext("capacity_mask_length"), 0)
                v3_cat_candidates.append((lvl, c_num, c_len))
    if v3_cat_candidates:
        # Prefer L3 CAT over L2 CAT
        v3_cat_candidates.sort(key=lambda t: t[0], reverse=True)
        _, v3_clos, v3_cbm = v3_cat_candidates[0]
        cat_supported = True
        if v3_clos > 0:
            clos_count = v3_clos
        if v3_cbm > 0:
            cbm_len = v3_cbm

    clos_node = root.find("./caches/l3_cat")
    if clos_node is not None:
        cat_supported = True
        if clos_node.attrib.get("clos_count", "").isdigit():
            clos_count = int(clos_node.attrib["clos_count"])
        if clos_node.attrib.get("cbm_len", "").isdigit():
            cbm_len = int(clos_node.attrib["cbm_len"])

    # IOMMU / DMAR (v2.x <IOMMU_INFO>, normalized <iommu>, v3.x <dmar> / <acpi_tables> / <capability id="VT-d">)
    iommu_txt = _txt("./IOMMU_INFO")
    v3_dmar = (
        (root.find(".//dmar") is not None)
        or any((t.attrib.get("id") or "").upper() == "DMAR" for t in root.findall(".//acpi_tables/table"))
        or any((c.attrib.get("id") or "").upper() in {"VT-D", "VTD", "DMAR"} for c in root.findall(".//capability"))
    )
    dmar_present = ("DMAR" in iommu_txt.upper()) or (_txt("./iommu/dmar_present").lower() in {"y", "true", "1"}) or v3_dmar

    # Power / BIOS flags
    bios_pm = root.find("./power_policy")
    hwp_enabled: bool | None = None
    turbo_enabled: bool | None = None
    smt_enabled: bool | None = inferred_smt
    max_cstate = "unknown"
    pkg_cstate = "unknown"
    if bios_pm is not None:
        if "hwp_enabled" in bios_pm.attrib:
            hwp_enabled = bios_pm.attrib["hwp_enabled"].lower() in {"y", "true", "1"}
        if "turbo_enabled" in bios_pm.attrib:
            turbo_enabled = bios_pm.attrib["turbo_enabled"].lower() in {"y", "true", "1"}
        if "smt_enabled" in bios_pm.attrib:
            smt_enabled = bios_pm.attrib["smt_enabled"].lower() in {"y", "true", "1"}
        max_cstate = bios_pm.attrib.get("max_cstate", "unknown")
        pkg_cstate = bios_pm.attrib.get("package_cstate_limit", "unknown")

    # High memory regions (normalized <high_region> or ACRN v3.x <memory><range start=... size=...>)
    ram_regions: list[dict[str, Any]] = []
    for reg in root.findall("./memory/high_region"):
        start_hpa = reg.attrib.get("start_hpa", "0x100000000")
        size_mib = _safe_int(reg.attrib.get("size_mib"), 512)
        ram_regions.append({"start_hpa": start_hpa, "size_mib": size_mib})
    if not ram_regions:
        for rng in root.findall("./memory/range"):
            start_val = _safe_int(rng.attrib.get("start"), 0)
            size_bytes = _safe_int(rng.attrib.get("size"), 0)
            if size_bytes == 0 and rng.attrib.get("end"):
                end_val = _safe_int(rng.attrib.get("end"), 0)
                if end_val >= start_val:
                    size_bytes = end_val - start_val + 1
            if start_val >= 0x100000000 and size_bytes >= (256 * 1024 * 1024):
                ram_regions.append({"start_hpa": hex(start_val), "size_mib": size_bytes // (1024 * 1024)})
    if not ram_regions:
        ram_regions.append({"start_hpa": "0x100000000", "size_mib": 1024})

    # PCI devices (normalized <pci_devices>, ACRN v3.x <devices><bus type="pci"><device>, or v2.x <PCI_DEVICE>)
    pci_devices: list[dict[str, Any]] = []
    iommu_groups: dict[str, list[str]] = {}
    for pd in root.findall("./pci_devices/pci_dev"):
        bdf = pd.attrib.get("bdf", "").lower()
        desc = pd.attrib.get("desc", "")
        cls_hex = pd.attrib.get("class", "").lower()
        role = pd.attrib.get("role") or _classify_pci_desc(desc, cls_hex)
        grp = _norm_iommu_group(pd.attrib.get("iommu_group"))
        if bdf:
            pci_devices.append({"bdf": bdf, "class": cls_hex, "role": role, "desc": desc, "iommu_group": grp})
            if grp != "":
                iommu_groups.setdefault(grp, []).append(bdf)
    if not pci_devices:
        for bus_el in root.findall("./devices//bus"):
            if (bus_el.attrib.get("type") or "").lower() != "pci":
                continue
            bus_addr = bus_el.attrib.get("address", "0x0")
            for dev_el in bus_el.findall("./device"):
                bdf = (dev_el.attrib.get("bdf") or _decode_acrn_pci_bdf(bus_addr, dev_el.attrib.get("address", ""))).lower()
                cls_hex = (dev_el.findtext("class") or dev_el.attrib.get("class") or "").strip().lower()
                desc = (dev_el.findtext("description") or dev_el.attrib.get("description") or "").strip()
                grp = _norm_iommu_group(dev_el.findtext("iommu_group") or dev_el.attrib.get("iommu_group"))
                if bdf:
                    pci_devices.append(
                        {
                            "bdf": bdf,
                            "class": cls_hex,
                            "role": _classify_pci_desc(desc, cls_hex),
                            "desc": desc or f"PCI device {bdf}",
                            "iommu_group": grp,
                        }
                    )
                    if grp != "":
                        iommu_groups.setdefault(grp, []).append(bdf)
    pci_txt = _txt("./PCI_DEVICE")
    if pci_txt and not pci_devices:
        for line in pci_txt.splitlines():
            m = re.match(r"^\s*(?:[0-9a-fA-F]{4}:)?([0-9a-fA-F]{2}:[0-9a-fA-F]{2}\.[0-7])\s+(.+)$", line)
            if m:
                bdf = m.group(1).lower()
                desc = m.group(2).strip()
                pci_devices.append({"bdf": bdf, "class": "", "role": _classify_pci_desc(desc), "desc": desc, "iommu_group": ""})

    return {
        "source": f"board-xml:{board_xml_path}",
        "board_name": board_name,
        "cpu_model": cpu_model,
        "cpu_flags": cpu_flags,
        "physical_cores": phys_cores,
        "logical_cpus": logical_cpus,
        "smt_enabled": smt_enabled,
        "vmx_supported": ("vmx" in cpu_flags) or (_txt("./capabilities/vmx").lower() in {"y", "true", "1"}),
        "ept_supported": ("ept" in cpu_flags) or (_txt("./capabilities/ept").lower() in {"y", "true", "1"}),
        "x2apic_supported": ("x2apic" in cpu_flags) or (_txt("./capabilities/x2apic").lower() in {"y", "true", "1"}),
        "vtd_dmar_present": dmar_present,
        "iommu_groups": iommu_groups,
        "kernel_cmdline": _txt("./kernel_cmdline"),
        "rdt_cat_supported": cat_supported,
        "cat_clos_count": clos_count,
        "cat_cbm_len": cbm_len,
        "hwp_enabled": hwp_enabled,
        "turbo_enabled": turbo_enabled,
        "scaling_governors": [_txt("./power_policy/governor")] if _txt("./power_policy/governor") else [],
        "max_cstate_detected": max_cstate,
        "package_cstate_limit": pkg_cstate,
        "ram_high_regions": ram_regions,
        "pci_devices": pci_devices,
        "acrn_hsm_present": False,
        "uio_devices": [],
        "acrnctl_available": False,
    }


def compute_disjoint_clos_masks(cbm_len: int) -> tuple[str, str]:
    """Compute non-zero bitwise-disjoint Intel CAT CLOS masks (CLOS 0 Linux, CLOS 1 RT-VM)."""
    width = max(2, min(32, int(cbm_len) if cbm_len > 0 else 12))
    rt_bits = max(1, width // 3)
    linux_bits = max(1, width - rt_bits)
    linux_mask = (1 << linux_bits) - 1
    rt_mask = ((1 << rt_bits) - 1) << linux_bits
    hex_digits = max(2, (width + 3) // 4)
    return f"0x{linux_mask:0{hex_digits}x}", f"0x{rt_mask:0{hex_digits}x}"


def _build_xml_guidance(
    snapshot: dict[str, Any],
    scenario_xml_path: pathlib.Path,
    vtd_optional: bool,
) -> dict[str, Any]:
    baseline_text = scenario_xml_path.read_text(encoding="utf-8")
    parser = ET.XMLParser(target=ET.TreeBuilder(insert_comments=True))
    tree = ET.parse(scenario_xml_path, parser=parser)
    root = tree.getroot()

    phys_cores = sorted({_safe_int(c, -1) for c in (snapshot.get("physical_cores") or []) if _safe_int(c, -1) >= 0})
    if len(phys_cores) >= 4:
        svc_pcpus = phys_cores[:2]
        rt_pcpus = phys_cores[2:4]
    else:
        svc_pcpus = [0, 1]
        rt_pcpus = [2, 3]

    cbm_len = int(snapshot.get("cat_cbm_len") or 12)
    linux_mask, rt_mask = compute_disjoint_clos_masks(cbm_len)

    # Update CLOS masks in XML
    clos_nodes = root.findall("./hv/FEATURES/RDT/CLOS_MASK")
    if len(clos_nodes) >= 2:
        clos_nodes[0].text = linux_mask
        clos_nodes[1].text = rt_mask

    # Update pCPU pinning in RT-VM and Service VM
    rt_vm = next((v for v in root.findall("./vm") if (v.findtext("load_order") or "").strip() == "PRE_LAUNCHED_VM"), None)
    svc_vm = next((v for v in root.findall("./vm") if (v.findtext("load_order") or "").strip() == "SERVICE_VM"), None)

    if rt_vm is not None:
        rt_pcpu_nodes = rt_vm.findall("./cpu_affinity/pcpu")
        for idx, pnode in enumerate(rt_pcpu_nodes[: len(rt_pcpus)]):
            pid_el = pnode.find("pcpu_id")
            if pid_el is not None:
                pid_el.text = str(rt_pcpus[idx])
        ram_regions = snapshot.get("ram_high_regions") or []
        chosen_hpa = "0x100000000"
        for reg in ram_regions:
            if _safe_int(reg.get("size_mib"), 0) >= 256:
                chosen_hpa = str(reg.get("start_hpa") or "0x100000000")
                break
        hpa_el = rt_vm.find("./memory/hpa_region/start_hpa")
        if hpa_el is not None:
            hpa_el.text = chosen_hpa
    else:
        chosen_hpa = "0x100000000"

    if svc_vm is not None:
        svc_pcpu_nodes = svc_vm.findall("./cpu_affinity/pcpu")
        for idx, pnode in enumerate(svc_pcpu_nodes[: len(svc_pcpus)]):
            pid_el = pnode.find("pcpu_id")
            if pid_el is not None:
                pid_el.text = str(svc_pcpus[idx])

    # Optional VT-d PCI BDF adaptation (keeping primary NVMe strictly on Linux Service VM)
    pci_devices = snapshot.get("pci_devices") or []
    nvmes = [d for d in pci_devices if d.get("role") == "nvme"]
    nics = [d for d in pci_devices if d.get("role") == "ethernet"]
    xhcis = [d for d in pci_devices if d.get("role") == "xhci"]
    gpus = [d for d in pci_devices if d.get("role") == "gpu"]

    primary_nvme = nvmes[0] if nvmes else None
    secondary_nvme = nvmes[1] if len(nvmes) >= 2 else None
    workstation_nic = nics[0] if nics else None
    dedicated_rt_nic = nics[1] if len(nics) >= 2 else None
    workstation_xhci = xhcis[0] if xhcis else None
    dedicated_rt_xhci = xhcis[1] if len(xhcis) >= 2 else None
    primary_gpu = gpus[0] if gpus else None

    if vtd_optional and rt_vm is not None and svc_vm is not None:
        svc_map = {
            "WORKSTATION_GPU": primary_gpu,
            "WORKSTATION_USB_XHCI": workstation_xhci,
            "PRIMARY_WORKSTATION_NVME": primary_nvme,
            "WORKSTATION_GENERIC_NIC": workstation_nic,
        }
        rt_map = {
            "CRITICAL_ETHERNET_TSN": dedicated_rt_nic,
            "OPTIONAL_RESTRICTED_XHCI": dedicated_rt_xhci,
            "OPTIONAL_SECONDARY_NVME_RAW_LBA": secondary_nvme,
        }
        svc_container = svc_vm.find("./pci_devs")
        if svc_container is not None:
            svc_matched = 0
            to_prune_svc: list[ET.Element] = []
            for pd in list(svc_container.findall("./pci_dev")):
                role = (pd.findtext("role") or "").strip()
                cand = svc_map.get(role)
                grp = _norm_iommu_group(cand.get("iommu_group")) if cand else ""
                if cand and cand.get("bdf") and grp != "":
                    svc_matched += 1
                    bdf_el = pd.find("bdf")
                    grp_el = pd.find("vtd_iommu_group")
                    if bdf_el is not None:
                        bdf_el.text = str(cand["bdf"])
                    if grp_el is not None:
                        grp_el.text = grp
                else:
                    to_prune_svc.append(pd)
            if svc_matched > 0:
                for stale in to_prune_svc:
                    svc_container.remove(stale)

        rt_container = rt_vm.find("./pci_devs")
        if rt_container is not None:
            rt_matched = 0
            to_prune_rt: list[ET.Element] = []
            for pd in list(rt_container.findall("./pci_dev")):
                role = (pd.findtext("role") or "").strip()
                cand = rt_map.get(role)
                grp = _norm_iommu_group(cand.get("iommu_group")) if cand else ""
                if cand and cand.get("bdf") and grp != "":
                    rt_matched += 1
                    bdf_el = pd.find("bdf")
                    grp_el = pd.find("vtd_iommu_group")
                    if bdf_el is not None:
                        bdf_el.text = str(cand["bdf"])
                    if grp_el is not None:
                        grp_el.text = grp
                else:
                    to_prune_rt.append(pd)
            if rt_matched > 0:
                for stale in to_prune_rt:
                    rt_container.remove(stale)

    root_idx = baseline_text.find("<acrn-config")
    xml_prolog = baseline_text[:root_idx] if root_idx >= 0 else '<?xml version="1.0" encoding="utf-8"?>\n'
    suggested_xml = xml_prolog + ET.tostring(root, encoding="unicode")
    if not suggested_xml.endswith("\n"):
        suggested_xml += "\n"

    # Validate suggested XML directly with validate_acrn_xml.validate_profile
    with tempfile.TemporaryDirectory(prefix="jana_acrn_audit_") as tmpdir:
        tmp_xml = pathlib.Path(tmpdir) / scenario_xml_path.name
        tmp_xml.write_text(suggested_xml, encoding="utf-8")
        xml_errors = validate_acrn_xml.validate_profile(tmp_xml, require_vtd_pci=vtd_optional)

    diff_lines = list(
        difflib.unified_diff(
            baseline_text.splitlines(),
            suggested_xml.splitlines(),
            fromfile=f"a/{scenario_xml_path.relative_to(REPO_ROOT).as_posix()}",
            tofile=f"b/{scenario_xml_path.stem}_adapted.xml",
            lineterm="",
        )
    )

    adaptations: list[str] = [
        f"Pin ACRN_Service_VM to pCPU {svc_pcpus} (CLOS 0 = {linux_mask}) and JANA_RTOS RT-VM to pCPU {rt_pcpus} (CLOS 1 = {rt_mask}).",
        f"Map RT-VM HPA region starting at {chosen_hpa} (256 MiB contiguous exclusive RAM).",
        "Keep primary SSD/NVMe owned by ACRN_Service_VM (default storage policy).",
    ]
    if vtd_optional:
        adaptations.append(
            "VT-d optional profile selected: verify dedicated RT-VM PCIe BDFs reside in disjoint IOMMU groups from Service VM GPU/SSD/NIC."
        )

    return {
        "profile_used": scenario_xml_path.relative_to(REPO_ROOT).as_posix(),
        "vtd_optional": vtd_optional,
        "default_storage_policy": DEFAULT_STORAGE_POLICY,
        "recommended_clos_masks": [linux_mask, rt_mask],
        "recommended_svc_pcpus": svc_pcpus,
        "recommended_rt_pcpus": rt_pcpus,
        "recommended_hpa": {"start_hpa": chosen_hpa, "size_mib": 256},
        "primary_nvme_linux": primary_nvme,
        "optional_vtd_candidates": {
            "dedicated_rt_nic": dedicated_rt_nic,
            "dedicated_rt_xhci": dedicated_rt_xhci,
            "secondary_nvme": secondary_nvme,
        },
        "suggested_xml_valid": len(xml_errors) == 0,
        "suggested_xml_errors": xml_errors,
        "adaptations": adaptations,
        "unified_diff": "\n".join(diff_lines),
        "suggested_xml": suggested_xml,
    }


def evaluate_board_audit(
    snapshot: dict[str, Any],
    scenario_xml_path: pathlib.Path | None = None,
    vtd_optional: bool = False,
) -> dict[str, Any]:
    """Evaluate a hardware snapshot against JANA RTOS Workstation Day 1 Intel/ACRN requirements."""
    target_xml = scenario_xml_path or (validate_acrn_xml.VTD_XML if vtd_optional else validate_acrn_xml.REF_XML)
    checks: dict[str, dict[str, Any]] = {}
    blocking_issues: list[str] = []
    warnings: list[str] = []

    # 1. VT-x / EPT / x2APIC
    vmx = bool(snapshot.get("vmx_supported"))
    ept = bool(snapshot.get("ept_supported"))
    x2apic = bool(snapshot.get("x2apic_supported"))
    vtx_ok = vmx and ept
    if not vtx_ok:
        blocking_issues.append("Intel VT-x / EPT not detected (enable Intel Virtualization Technology in BIOS/UEFI).")
    if not x2apic:
        warnings.append("x2APIC flag not detected (verify LAPIC passthrough / x2APIC in BIOS for ACRN RTVM).")
    checks["vtx_ept"] = {
        "status": "PASS" if vtx_ok else "FAIL",
        "vmx": vmx,
        "ept": ept,
        "x2apic": x2apic,
        "req": "HLR-SYS-002",
    }

    # 2. VT-d / DMAR / IOMMU
    dmar = bool(snapshot.get("vtd_dmar_present"))
    iommu_groups = snapshot.get("iommu_groups") or {}
    vtd_ok = dmar
    if not vtd_ok:
        blocking_issues.append("Intel VT-d / ACPI DMAR table not detected (enable VT-d / IOMMU in BIOS/UEFI).")
    if dmar and not iommu_groups:
        warnings.append("DMAR present but /sys/kernel/iommu_groups empty (boot Linux with intel_iommu=on iommu=pt).")
    checks["vtd_iommu"] = {
        "status": "PASS" if vtd_ok else "FAIL",
        "dmar_present": dmar,
        "iommu_group_count": len(iommu_groups),
        "req": "HLR-SYS-002, HLR-IO-001",
    }

    # 3. Intel RDT / CAT CLOS
    rdt_supported = bool(snapshot.get("rdt_cat_supported"))
    clos_count = _safe_int(snapshot.get("cat_clos_count"), 0)
    cbm_len = _safe_int(snapshot.get("cat_cbm_len"), 0)
    rdt_ok = rdt_supported and clos_count >= 2
    if not rdt_ok:
        if rdt_supported and clos_count == 0:
            blocking_issues.append(
                "Intel CAT flag detected, but CLOS count could not be read "
                "(mount /sys/fs/resctrl or pass --board-xml from ACRN Board Inspector)."
            )
        else:
            blocking_issues.append("Intel RDT / CAT with >= 2 CLOS not detected (required for CAST-32A L2/L3 cache isolation).")
    checks["intel_rdt_cat"] = {
        "status": "PASS" if rdt_ok else "FAIL",
        "rdt_cat_supported": rdt_supported,
        "clos_count": clos_count,
        "cbm_len": cbm_len,
        "req": "HLR-SYS-005",
    }

    # 4. P-state / C-state / SMT Determinism
    hwp = snapshot.get("hwp_enabled")
    turbo = snapshot.get("turbo_enabled")
    smt = snapshot.get("smt_enabled")
    max_cs_raw = str(snapshot.get("max_cstate_detected") or "unknown")
    max_cs = _normalize_cstate_name(max_cs_raw)
    pkg_cs = _normalize_cstate_name(str(snapshot.get("package_cstate_limit") or "unknown"))
    pwr_fails: list[str] = []
    if hwp is not False:
        pwr_fails.append(f"HWP must be disabled (detected={hwp})")
    if turbo is not False:
        pwr_fails.append(f"Intel Turbo Boost must be disabled (detected={turbo})")
    if smt is not False:
        pwr_fails.append(f"Hyper-Threading/SMT should be disabled for RT-VM cores (detected={smt})")
    if max_cs not in ALLOWED_RTVM_CSTATES:
        pwr_fails.append(f"Core max C-state '{max_cs_raw}' exceeds allowed {sorted(ALLOWED_RTVM_CSTATES)}")
    if pkg_cs != "C0":
        pwr_fails.append(f"Package C-state limit '{pkg_cs}' must be locked to 'C0'")
    for msg in pwr_fails:
        blocking_issues.append(f"Power/Determinism: {msg}.")
    checks["power_determinism"] = {
        "status": "PASS" if not pwr_fails else "FAIL",
        "hwp_enabled": hwp,
        "turbo_enabled": turbo,
        "smt_enabled": smt,
        "max_cstate_detected": max_cs,
        "package_cstate_limit": pkg_cs,
        "scaling_governors": snapshot.get("scaling_governors") or [],
        "issues": pwr_fails,
        "req": "HLR-PWR-002",
    }

    # 5. Physical CPU Topology & Pinning
    phys_cores = sorted({_safe_int(c, -1) for c in (snapshot.get("physical_cores") or []) if _safe_int(c, -1) >= 0})
    topo_ok = len(phys_cores) >= 4
    if not topo_ok:
        blocking_issues.append(f"At least 4 physical cores recommended for Hybrid Scenario (detected={len(phys_cores)}).")
    checks["cpu_topology"] = {
        "status": "PASS" if topo_ok else "FAIL",
        "physical_core_count": len(phys_cores),
        "physical_cores": phys_cores,
        "logical_cpus": _safe_int(snapshot.get("logical_cpus"), 0),
        "req": "HLR-SYS-002, HLR-MC-001",
    }

    # 6. PCI BDFs & Default Storage Policy
    pci_devices = snapshot.get("pci_devices") or []
    nvmes = [d for d in pci_devices if d.get("role") == "nvme"]
    nics = [d for d in pci_devices if d.get("role") == "ethernet"]
    xhcis = [d for d in pci_devices if d.get("role") == "xhci"]
    pci_ok = True
    pci_issues: list[str] = []
    if vtd_optional:
        rt_candidates = [*(nics[1:2]), *(xhcis[1:2]), *(nvmes[1:2])]
        rt_bdfs = {str(d.get("bdf") or "").lower() for d in rt_candidates if d.get("bdf")}
        # Any PCI device not assigned to RT-VM remains owned by Linux Service VM
        non_rt_groups = {
            _norm_iommu_group(d.get("iommu_group"))
            for d in pci_devices
            if str(d.get("bdf") or "").lower() not in rt_bdfs and _norm_iommu_group(d.get("iommu_group")) != ""
        }
        norm_iommu_map = {_norm_iommu_group(k): [str(b).lower() for b in (v or [])] for k, v in iommu_groups.items()}
        seen_rt_groups: set[str] = set()
        if not rt_candidates:
            pci_ok = False
            pci_issues.append("VT-d optional profile requested but no secondary dedicated NIC/xHCI/NVMe found.")
        for cand in rt_candidates:
            bdf = str(cand.get("bdf") or "").lower()
            grp = _norm_iommu_group(cand.get("iommu_group"))
            peers_outside_rt = [b for b in norm_iommu_map.get(grp, []) if b not in rt_bdfs] if grp != "" else []
            if grp == "" or grp in non_rt_groups or peers_outside_rt:
                pci_ok = False
                pci_issues.append(
                    f"VT-d candidate {cand.get('bdf')} ({cand.get('role')}) lacks disjoint IOMMU group "
                    f"(group={grp!r}, non_rt_peers={peers_outside_rt})."
                )
            elif grp in seen_rt_groups:
                pci_ok = False
                pci_issues.append(
                    f"VT-d candidate {bdf} ({cand.get('role')}) shares IOMMU group {grp!r} with another RT-VM device."
                )
            else:
                seen_rt_groups.add(grp)
        for msg in pci_issues:
            blocking_issues.append(msg)
    checks["pci_bdfs"] = {
        "status": "PASS" if pci_ok else "FAIL",
        "total_devices": len(pci_devices),
        "nvme_count": len(nvmes),
        "ethernet_count": len(nics),
        "xhci_count": len(xhcis),
        "default_storage_policy": DEFAULT_STORAGE_POLICY,
        "issues": pci_issues,
        "req": "HLR-IO-001, HLR-IO-002, HLR-SYS-007",
    }

    # 7. ACRN Service VM Runtime Interfaces (informational until ACRN hypervisor is booted)
    hsm = bool(snapshot.get("acrn_hsm_present"))
    uios = snapshot.get("uio_devices") or []
    acrnctl = bool(snapshot.get("acrnctl_available"))
    if not hsm:
        warnings.append("/dev/acrn_hsm not present (expected prior to booting under ACRN Hypervisor).")
    if not uios:
        warnings.append("No /dev/uio* IVSHMEM devices detected (expected prior to loading uio_ivshmem under ACRN).")
    checks["acrn_runtime"] = {
        "status": "PASS" if (hsm and len(uios) > 0) else "WARN",
        "acrn_hsm_present": hsm,
        "uio_devices": uios,
        "acrnctl_available": acrnctl,
        "req": "HLR-IPC-002",
    }

    xml_guidance = _build_xml_guidance(snapshot, target_xml, vtd_optional=vtd_optional)
    if not xml_guidance["suggested_xml_valid"]:
        blocking_issues.append(f"Generated ACRN XML failed validation: {xml_guidance['suggested_xml_errors']}")

    return {
        "ok": True,
        "tool": "jana-acrn-board-audit",
        "version": "1.5.0",
        "source": snapshot.get("source", "unknown"),
        "board_name": snapshot.get("board_name", "unknown"),
        "cpu_model": snapshot.get("cpu_model", "unknown"),
        "ready_for_acrn_day1": len(blocking_issues) == 0,
        "blocking_issues": blocking_issues,
        "warnings": warnings,
        "checks": checks,
        "xml_guidance": xml_guidance,
    }


def sample_compliant_fixture(vtd_optional: bool = False) -> dict[str, Any]:
    """Return a realistic compliant Intel 12th/13th Gen ACRN board fixture for offline testing."""
    pci_devs = [
        {"bdf": "00:02.0", "class": "0x030000", "role": "gpu", "desc": "Intel UHD Graphics", "iommu_group": "1"},
        {"bdf": "00:14.0", "class": "0x0c0330", "role": "xhci", "desc": "Intel PCH USB 3.2 xHCI", "iommu_group": "2"},
        {"bdf": "01:00.0", "class": "0x010802", "role": "nvme", "desc": "Primary Workstation NVMe SSD", "iommu_group": "3"},
        {"bdf": "00:1f.6", "class": "0x020000", "role": "ethernet", "desc": "Intel Workstation Gigabit NIC", "iommu_group": "4"},
    ]
    iommu_groups = {"1": ["00:02.0"], "2": ["00:14.0"], "3": ["01:00.0"], "4": ["00:1f.6"]}
    if vtd_optional:
        pci_devs.extend(
            [
                {"bdf": "02:00.0", "class": "0x020000", "role": "ethernet", "desc": "Intel I225-LM TSN Dedicated NIC", "iommu_group": "10"},
                {"bdf": "03:00.0", "class": "0x0c0330", "role": "xhci", "desc": "Dedicated PCIe xHCI Controller", "iommu_group": "11"},
                {"bdf": "04:00.0", "class": "0x010802", "role": "nvme", "desc": "Secondary Raw-LBA NVMe Log", "iommu_group": "12"},
            ]
        )
        iommu_groups.update({"10": ["02:00.0"], "11": ["03:00.0"], "12": ["04:00.0"]})

    return {
        "source": "fixture:compliant-intel-13th-gen",
        "board_name": "Intel-i7-13700E-ACRN-Ref",
        "cpu_model": "13th Gen Intel(R) Core(TM) i7-13700E",
        "cpu_flags": ["vmx", "ept", "x2apic", "rdt_a", "cat_l3", "smep", "smap", "nx", "constant_tsc", "nonstop_tsc"],
        "physical_cores": [0, 1, 2, 3, 4, 5],
        "logical_cpus": 6,
        "smt_enabled": False,
        "vmx_supported": True,
        "ept_supported": True,
        "x2apic_supported": True,
        "vtd_dmar_present": True,
        "iommu_groups": iommu_groups,
        "kernel_cmdline": "intel_iommu=on iommu=pt intel_pstate=disable intel_idle.max_cstate=1 processor.max_cstate=1",
        "rdt_cat_supported": True,
        "cat_clos_count": 16,
        "cat_cbm_len": 12,
        "hwp_enabled": False,
        "turbo_enabled": False,
        "scaling_governors": ["performance"],
        "max_cstate_detected": "C1E",
        "package_cstate_limit": "C0",
        "ram_high_regions": [{"start_hpa": "0x140000000", "size_mib": 2048}],
        "pci_devices": pci_devs,
        "acrn_hsm_present": True,
        "uio_devices": ["/dev/uio0"],
        "acrnctl_available": True,
    }


def sample_noncompliant_fixture() -> dict[str, Any]:
    """Return a non-compliant BIOS/hardware fixture for negative verification."""
    return {
        "source": "fixture:noncompliant-bios-defaults",
        "board_name": "Generic-Consumer-Board",
        "cpu_model": "Generic x86_64 CPU",
        "cpu_flags": ["vmx", "nx"],
        "physical_cores": [0, 1],
        "logical_cpus": 4,
        "smt_enabled": True,
        "vmx_supported": True,
        "ept_supported": False,
        "x2apic_supported": False,
        "vtd_dmar_present": False,
        "iommu_groups": {},
        "kernel_cmdline": "quiet splash",
        "rdt_cat_supported": False,
        "cat_clos_count": 0,
        "cat_cbm_len": 0,
        "hwp_enabled": True,
        "turbo_enabled": True,
        "scaling_governors": ["powersave"],
        "max_cstate_detected": "C6",
        "package_cstate_limit": "PC6",
        "ram_high_regions": [{"start_hpa": "0x100000000", "size_mib": 512}],
        "pci_devices": [
            {"bdf": "01:00.0", "class": "0x010802", "role": "nvme", "desc": "Single NVMe SSD", "iommu_group": ""},
        ],
        "acrn_hsm_present": False,
        "uio_devices": [],
        "acrnctl_available": False,
    }


def render_markdown_report(report: dict[str, Any]) -> str:
    verdict = "READY FOR ACRN DAY 1" if report["ready_for_acrn_day1"] else "ACTION REQUIRED BEFORE ACRN DAY 1"
    lines = [
        "<!-- SPDX-License-Identifier: Apache-2.0 -->",
        f"# JANA RTOS Workstation — Intel/ACRN Board Readiness Report (`{verdict}`)",
        "",
        f"- **Source:** `{report['source']}`",
        f"- **Board:** `{report['board_name']}`",
        f"- **CPU:** `{report['cpu_model']}`",
        f"- **Storage Policy:** {report['xml_guidance']['default_storage_policy']}",
        "",
        "## Hardware & BIOS Checks",
        "",
        "| Check | Status | Requirement | Summary |",
        "| :--- | :--- | :--- | :--- |",
    ]
    for name, info in report["checks"].items():
        summary = ", ".join(f"{k}={v}" for k, v in info.items() if k not in {"status", "req", "issues", "default_storage_policy"})
        lines.append(f"| `{name}` | **{info['status']}** | `{info.get('req', '')}` | {summary} |")

    if report["blocking_issues"]:
        lines.extend(["", "## Blocking Issues", ""])
        for item in report["blocking_issues"]:
            lines.append(f"- {item}")

    if report["warnings"]:
        lines.extend(["", "## Warnings / Notes", ""])
        for item in report["warnings"]:
            lines.append(f"- {item}")

    xg = report["xml_guidance"]
    lines.extend(
        [
            "",
            "## ACRN Scenario XML Guidance",
            "",
            f"- **Baseline Profile:** `{xg['profile_used']}`",
            f"- **Recommended Service VM pCPUs / CLOS 0:** `{xg['recommended_svc_pcpus']}` / `{xg['recommended_clos_masks'][0]}`",
            f"- **Recommended RT-VM pCPUs / CLOS 1:** `{xg['recommended_rt_pcpus']}` / `{xg['recommended_clos_masks'][1]}`",
            f"- **Recommended HPA Start:** `{xg['recommended_hpa']['start_hpa']}` ({xg['recommended_hpa']['size_mib']} MiB)",
            f"- **Adapted XML Validation:** `{'PASS' if xg['suggested_xml_valid'] else 'FAIL'}`",
            "",
            "### Unified Diff vs. Reference Scenario XML",
            "",
            "```diff",
            xg["unified_diff"] or "(no changes required relative to reference XML)",
            "```",
            "",
        ]
    )
    return "\n".join(lines)


def main() -> int:
    parser = argparse.ArgumentParser(description="JANA RTOS Workstation Day 1 Intel/ACRN board readiness audit & XML diff")
    src_grp = parser.add_mutually_exclusive_group()
    src_grp.add_argument("--local-probe", action="store_true", help="Read-only probe of local Linux host (default)")
    src_grp.add_argument("--fixture", metavar="JSON", help="Load synthetic hardware snapshot JSON fixture")
    src_grp.add_argument("--board-xml", metavar="XML", help="Load ACRN Board Inspector XML file")
    parser.add_argument("--vtd-optional", action="store_true", help="Audit against optional VT-d passthrough profile")
    parser.add_argument("--scenario-xml", default=None, help="Custom baseline ACRN scenario XML path")
    parser.add_argument("--json", action="store_true", help="Print structured JSON report to stdout")
    parser.add_argument("--out-json", default=None, help="Write JSON report to path")
    parser.add_argument("--out-md", default=None, help="Write Markdown report + XML diff to path")
    parser.add_argument("--strict", action="store_true", help="Return exit code 1 if any blocking Day 1 issue is found")
    args = parser.parse_args()

    if args.fixture:
        snap = json.loads(pathlib.Path(args.fixture).read_text(encoding="utf-8"))
        snap.setdefault("source", f"fixture:{args.fixture}")
    elif args.board_xml:
        snap = load_board_xml_snapshot(pathlib.Path(args.board_xml))
    else:
        snap = probe_local_hardware()

    scen_path = pathlib.Path(args.scenario_xml) if args.scenario_xml else None
    report = evaluate_board_audit(snap, scenario_xml_path=scen_path, vtd_optional=args.vtd_optional)

    if args.out_json:
        out_j = pathlib.Path(args.out_json)
        out_j.parent.mkdir(parents=True, exist_ok=True)
        out_j.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")

    if args.out_md:
        out_m = pathlib.Path(args.out_md)
        out_m.parent.mkdir(parents=True, exist_ok=True)
        out_m.write_text(render_markdown_report(report), encoding="utf-8")

    if args.json:
        print(json.dumps(report, indent=2))
    else:
        verdict = "READY" if report["ready_for_acrn_day1"] else "NOT_READY"
        print(
            f"[ACRN-BOARD-AUDIT] {verdict} | board={report['board_name']} | "
            f"source={report['source']} | blocking={len(report['blocking_issues'])} | "
            f"warnings={len(report['warnings'])} | xml_valid={report['xml_guidance']['suggested_xml_valid']}"
        )
        for k, v in report["checks"].items():
            print(f"  - {k:<18}: {v['status']} ({v.get('req', '')})")
        if report["blocking_issues"]:
            print("  Blocking issues:")
            for b in report["blocking_issues"]:
                print(f"    * {b}")

    if args.strict and not report["ready_for_acrn_day1"]:
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
