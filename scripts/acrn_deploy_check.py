#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""
JANA RTOS Workstation — Pre-Flight ELF64 & ACRN Hardware Deployment Validator (Milestone 7).
@req HLR-SYS-001, HLR-SYS-002, HLR-SYS-005, HLR-PWR-002, HLR-IPC-002
@llr LLR-BOOT-002, LLR-BOOT-003, LLR-ARCH-003
"""

from __future__ import annotations

import argparse
import hashlib
import json
import pathlib
import re
import shutil
import struct
import subprocess
import sys
from typing import Any

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
SCRIPTS_DIR = REPO_ROOT / "scripts"
if str(SCRIPTS_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPTS_DIR))

import validate_acrn_xml  # noqa: E402

DEFAULT_ELF = REPO_ROOT / "build" / "jana-rtos.elf"
MULTIBOOT1_MAGIC = 0x1BADB002
MULTIBOOT2_MAGIC = 0xE85250D6
ELF_MAGIC = 0x464C457F
ELF_CLASS64 = 2
ELF_ET_EXEC = 2
ELF_EM_X86_64 = 62
BOOT_SEARCH_LIMIT = 8192


def _sha256_file(path: pathlib.Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as fp:
        for chunk in iter(lambda: fp.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def check_elf64(elf_path: pathlib.Path) -> dict[str, Any]:
    errors: list[str] = []
    if not elf_path.exists():
        return {"ok": False, "path": str(elf_path), "errors": [f"ELF binary not found: {elf_path}"]}

    raw = elf_path.read_bytes()
    if len(raw) < 64:
        return {"ok": False, "path": str(elf_path), "errors": ["ELF binary shorter than 64 bytes"]}

    magic, ei_class, ei_data = struct.unpack_from("<IBB", raw, 0)
    elf_type, machine = struct.unpack_from("<HH", raw, 16)
    entry_vaddr = struct.unpack_from("<Q", raw, 24)[0]

    if magic != ELF_MAGIC or ei_class != ELF_CLASS64 or ei_data != 1:
        errors.append("Binary is not a valid little-endian ELF64 image")
    if elf_type != ELF_ET_EXEC:
        errors.append(f"Expected ET_EXEC ({ELF_ET_EXEC}), got {elf_type}")
    if machine != ELF_EM_X86_64:
        errors.append(f"Expected EM_X86_64 ({ELF_EM_X86_64}), got {machine}")

    head = raw[: min(len(raw), BOOT_SEARCH_LIMIT)]
    has_mb1 = struct.pack("<I", MULTIBOOT1_MAGIC) in head
    has_mb2 = struct.pack("<I", MULTIBOOT2_MAGIC) in head
    if not has_mb1:
        errors.append("Multiboot1 magic (0x1BADB002) not found in first 8 KiB")
    if not has_mb2:
        errors.append("Multiboot2 magic (0xE85250D6) not found in first 8 KiB")

    wx_valid = True
    has_pvh_note = False
    undef_count = 0
    simd_count = 0
    sections: dict[str, int] = {}

    if shutil.which("readelf"):
        rl = subprocess.run(["readelf", "-W", "-l", str(elf_path)], text=True, capture_output=True, timeout=30)
        for line in rl.stdout.splitlines():
            if "LOAD" in line and "RWE" in line:
                wx_valid = False
                errors.append(f"W^X violation in ELF segment: {line.strip()}")
        rn = subprocess.run(["readelf", "-n", str(elf_path)], text=True, capture_output=True, timeout=30)
        has_pvh_note = ("Xen" in rn.stdout) and ("0x00000012" in rn.stdout)
        if not has_pvh_note:
            errors.append("Xen PVH ELF note (0x00000012) missing")

        rs = subprocess.run(["readelf", "-W", "-S", str(elf_path)], text=True, capture_output=True, timeout=30)
        for line in rs.stdout.splitlines():
            m = re.match(r"^\s*\[\s*\d+\]\s+(\.[a-zA-Z0-9_.-]+)\s+\S+\s+[0-9a-fA-F]+\s+[0-9a-fA-F]+\s+([0-9a-fA-F]+)", line)
            if m and m.group(1) in {".multiboot", ".text", ".rodata", ".data", ".boot_tables", ".bss"}:
                sections[m.group(1)] = int(m.group(2), 16)
    else:
        errors.append("readelf not available")

    if shutil.which("nm"):
        nm = subprocess.run(["nm", "-u", str(elf_path)], text=True, capture_output=True, timeout=30)
        undef_lines = [ln.strip() for ln in nm.stdout.splitlines() if ln.strip()]
        undef_count = len(undef_lines)
        if undef_count > 0:
            errors.append(f"Undefined symbols found: {undef_lines[:5]}")
    else:
        errors.append("nm not available")

    if shutil.which("objdump"):
        od = subprocess.run(["objdump", "-d", str(elf_path)], text=True, capture_output=True, timeout=60)
        simd_matches = re.findall(r"%[xyz]mm\d+|%mm[0-7]\b", od.stdout)
        simd_count = len(simd_matches)
        if simd_count > 0:
            errors.append(f"Forbidden SIMD/FPU instructions detected: {simd_matches[:5]}")
    else:
        errors.append("objdump not available")

    return {
        "ok": len(errors) == 0,
        "path": str(elf_path.relative_to(REPO_ROOT)).replace("\\", "/") if elf_path.resolve().is_relative_to(REPO_ROOT.resolve()) else str(elf_path),
        "size_bytes": len(raw),
        "sha256": _sha256_file(elf_path),
        "entry_vaddr": f"0x{entry_vaddr:016x}",
        "multiboot1": has_mb1,
        "multiboot2": has_mb2,
        "pvh_note": has_pvh_note,
        "wx_valid": wx_valid,
        "undefined_symbols": undef_count,
        "simd_instructions": simd_count,
        "sections_bytes": sections,
        "errors": errors,
    }


def check_acrn_profiles() -> dict[str, Any]:
    ref_errors = validate_acrn_xml.validate_profile(validate_acrn_xml.REF_XML, require_vtd_pci=False)
    vtd_errors = validate_acrn_xml.validate_profile(validate_acrn_xml.VTD_XML, require_vtd_pci=True)
    all_errors = ref_errors + vtd_errors
    return {
        "ok": len(all_errors) == 0,
        "default_profile": "configs/acrn/hybrid_scenario_reference.xml",
        "optional_vtd_profile": "configs/acrn/hybrid_scenario_vtd_optional.xml",
        "reference_valid": len(ref_errors) == 0,
        "vtd_optional_valid": len(vtd_errors) == 0,
        "default_storage_policy": "Linux Service VM owns main SSD; RT-VM uses IVSHMEM hv-land",
        "errors": all_errors,
    }


def probe_host_hardware() -> dict[str, Any]:
    cpu_flags: set[str] = set()
    cpuinfo = pathlib.Path("/proc/cpuinfo")
    if cpuinfo.exists():
        for line in cpuinfo.read_text(encoding="utf-8", errors="ignore").splitlines():
            if line.startswith("flags"):
                parts = line.split(":", 1)
                if len(parts) == 2:
                    cpu_flags.update(parts[1].strip().split())
                    break

    uio_devs = sorted(str(p) for p in pathlib.Path("/dev").glob("uio*")) if pathlib.Path("/dev").exists() else []
    acrn_hsm = pathlib.Path("/dev/acrn_hsm").exists()
    return {
        "vmx_supported": "vmx" in cpu_flags,
        "intel_rdt_cat_flag": ("rdt_a" in cpu_flags) or ("cat_l3" in cpu_flags),
        "acrn_hsm_present": acrn_hsm,
        "uio_devices": uio_devs,
        "qemu_available": shutil.which("qemu-system-x86_64") is not None,
        "grub_mkrescue_available": shutil.which("grub-mkrescue") is not None,
        "acrnctl_available": shutil.which("acrnctl") is not None,
        "clangd_available": shutil.which("clangd") is not None,
        "gdb_available": shutil.which("gdb") is not None,
    }


def main() -> int:
    parser = argparse.ArgumentParser(description="JANA RTOS Workstation ELF64 & ACRN deployment pre-flight check")
    parser.add_argument("--elf", default=str(DEFAULT_ELF), help="Path to freestanding ELF64 kernel binary")
    parser.add_argument("--json", action="store_true", help="Emit JSON output")
    parser.add_argument("--hardware-probe", action="store_true", help="Include read-only host hardware/ACRN probe")
    args = parser.parse_args()

    elf_res = check_elf64(pathlib.Path(args.elf))
    acrn_res = check_acrn_profiles()
    report: dict[str, Any] = {
        "ok": elf_res["ok"] and acrn_res["ok"],
        "elf": elf_res,
        "acrn": acrn_res,
    }
    if args.hardware_probe:
        report["hardware_probe"] = probe_host_hardware()

    if args.json:
        print(json.dumps(report, indent=2))
    else:
        print(f"[ACRN-CHECK] ELF64: {'PASS' if elf_res['ok'] else 'FAIL'} ({elf_res.get('path')})")
        if elf_res.get("sha256"):
            print(f"[ACRN-CHECK] SHA-256: {elf_res['sha256']} | entry={elf_res['entry_vaddr']} | size={elf_res['size_bytes']}B")
            print(
                f"[ACRN-CHECK] MB1={elf_res['multiboot1']} MB2={elf_res['multiboot2']} PVH={elf_res['pvh_note']} "
                f"WX={elf_res['wx_valid']} undef={elf_res['undefined_symbols']} simd={elf_res['simd_instructions']}"
            )
            print(f"[ACRN-CHECK] Sections: {elf_res['sections_bytes']}")
        print(
            f"[ACRN-CHECK] ACRN XML: {'PASS' if acrn_res['ok'] else 'FAIL'} "
            f"(ref={acrn_res['reference_valid']}, vtd_opt={acrn_res['vtd_optional_valid']})"
        )
        if args.hardware_probe:
            print(f"[ACRN-CHECK] Hardware probe: {report['hardware_probe']}")
        for err in elf_res["errors"] + acrn_res["errors"]:
            print(f"[ACRN-CHECK ERROR] {err}", file=sys.stderr)

    return 0 if report["ok"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
