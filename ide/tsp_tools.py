#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""
JANA Studio — TSP/Multicore CAST-32A Schedule Editor, Memory/PML4/W^X Map, HM & QEMU/GDB Tools.
@req HLR-IDE-003, HLR-MC-001, HLR-MC-002, HLR-TSP-SPACE-002, HLR-TSP-SPACE-003, HLR-PWR-001, HLR-SAFE-005
@llr LLR-IDE-005, LLR-IDE-006
"""

from __future__ import annotations

import pathlib
import re
import shutil
import subprocess
from typing import Any

from ide import BUILD_DIR, REPO_ROOT

MAX_CORES = 4
MAX_PARTITIONS = 8
MAX_WINDOWS = 16
SLOT_PHYS_START = 0x04000000
SLOT_PHYS_WINDOW = 0x00100000


def get_default_mc_schedule() -> dict[str, Any]:
    return {
        "num_cores": 2,
        "num_global_partitions": 3,
        "major_frame_ticks": 6,
        "tick_ns": 1_000_000,
        "cat_active": True,
        "guard_band_ns": 50_000,
        "partition_owner_core": [0, 1, 0],
        "core_configs": [
            {
                "core_id": 0,
                "windows": [
                    {"partition_id": 0, "duration_ticks": 4, "name": "Part0_Control"},
                    {"partition_id": 2, "duration_ticks": 2, "name": "Part2_MaintShell"},
                ],
                "idle_slack_ticks": 0,
            },
            {
                "core_id": 1,
                "windows": [
                    {"partition_id": 1, "duration_ticks": 6, "name": "Part1_IO_Ring3"},
                ],
                "idle_slack_ticks": 1,
            },
        ],
        "cstates": [
            {"id": "C0", "entry_ns": 0, "exit_ns": 0, "preserves_cache": True, "supported": True},
            {"id": "C1", "entry_ns": 1_000, "exit_ns": 2_000, "preserves_cache": True, "supported": True},
            {"id": "C1E", "entry_ns": 10_000, "exit_ns": 20_000, "preserves_cache": True, "supported": True},
            {"id": "C2", "entry_ns": 50_000, "exit_ns": 100_000, "preserves_cache": False, "supported": True},
        ],
    }


def validate_mc_schedule(cfg: dict[str, Any]) -> dict[str, Any]:
    errors: list[str] = []
    warnings: list[str] = []

    num_cores = int(cfg.get("num_cores", 0))
    num_parts = int(cfg.get("num_global_partitions", 0))
    mf_ticks = int(cfg.get("major_frame_ticks", 0))
    tick_ns = int(cfg.get("tick_ns", 1_000_000))
    cat_active = bool(cfg.get("cat_active", True))
    guard_band_ns = int(cfg.get("guard_band_ns", 50_000))
    owners = [int(x) for x in cfg.get("partition_owner_core", [])]
    core_configs = cfg.get("core_configs", [])

    if not (1 <= num_cores <= MAX_CORES):
        errors.append(f"num_cores ({num_cores}) must be in 1..{MAX_CORES}")
    if not (1 <= num_parts <= MAX_PARTITIONS):
        errors.append(f"num_global_partitions ({num_parts}) must be in 1..{MAX_PARTITIONS}")
    if not (1 <= mf_ticks <= 0xFFFFFFFF):
        errors.append(f"major_frame_ticks ({mf_ticks}) must be in 1..UINT32_MAX")
    if tick_ns <= 0:
        errors.append(f"tick_ns ({tick_ns}) must be > 0")
    if guard_band_ns < 0:
        errors.append(f"guard_band_ns ({guard_band_ns}) must be >= 0")
    if len(owners) < num_parts:
        errors.append("partition_owner_core must specify owner for all global partitions")
    else:
        for p in range(num_parts):
            if not (0 <= owners[p] < num_cores):
                errors.append(f"partition_owner_core[{p}]={owners[p]} out of range 0..{num_cores - 1}")

    if len(core_configs) < num_cores:
        errors.append(f"core_configs has {len(core_configs)} entries, expected >= {num_cores}")

    scheduled_parts: set[int] = set()
    timeline: list[dict[str, Any]] = []
    if not errors:
        for c in range(num_cores):
            cc = core_configs[c]
            if int(cc.get("core_id", c)) != c:
                errors.append(f"core_configs[{c}].core_id ({cc.get('core_id')}) != {c}")
            wins = cc.get("windows", [])
            if not (1 <= len(wins) <= MAX_WINDOWS):
                errors.append(f"Core {c}: num_windows ({len(wins)}) must be in 1..{MAX_WINDOWS}")
                continue
            cursor = 0
            for w_idx, w in enumerate(wins):
                pid = int(w.get("partition_id", -1))
                dur = int(w.get("duration_ticks", 0))
                if not (0 <= pid < num_parts):
                    errors.append(f"Core {c} window {w_idx}: invalid partition_id {pid}")
                elif owners[pid] != c:
                    errors.append(
                        f"CAST-32A violation: Core {c} window {w_idx} schedules partition {pid}, "
                        f"which is exclusively owned by Core {owners[pid]}"
                    )
                else:
                    scheduled_parts.add(pid)
                if dur <= 0:
                    errors.append(f"Core {c} window {w_idx}: duration_ticks ({dur}) must be > 0")
                timeline.append(
                    {
                        "core_id": c,
                        "window_idx": w_idx,
                        "partition_id": pid,
                        "name": w.get("name", f"Part{pid}"),
                        "start_tick": cursor,
                        "end_tick": cursor + dur,
                        "duration_ticks": dur,
                    }
                )
                cursor += dur
            if cursor != mf_ticks:
                errors.append(f"Core {c}: window duration sum ({cursor}) != major_frame_ticks ({mf_ticks})")

        for p in range(num_parts):
            if p not in scheduled_parts:
                warnings.append(f"Global partition {p} (owner Core {owners[p]}) has no active window in major frame")

    # Low-power slack feasibility checks (HLR-PWR-001 / HLR-PWR-002)
    cstates = cfg.get("cstates", get_default_mc_schedule()["cstates"])
    pwr_eval: list[dict[str, Any]] = []
    for c in range(min(num_cores, len(core_configs))):
        slack_ticks = int(core_configs[c].get("idle_slack_ticks", 0))
        slack_ns = max(0, slack_ticks) * max(1, tick_ns)
        best_cstate = "C0"
        for cs in cstates:
            cs_id = str(cs.get("id", ""))
            if not cs_id or not cs.get("supported", False):
                continue
            if cat_active and not cs.get("preserves_cache", False):
                continue
            total_lat = int(cs.get("entry_ns", 0)) + int(cs.get("exit_ns", 0)) + max(0, guard_band_ns)
            if cs_id == "C0" or total_lat <= slack_ns:
                best_cstate = cs_id
        if cat_active and any(cs.get("id") == "C2" and not cs.get("preserves_cache", False) for cs in cstates):
            warnings.append(f"Core {c}: C2 blocked while Intel CAT is active (!preserves_cache, HLR-PWR-002)")
        pwr_eval.append({"core_id": c, "slack_ns": slack_ns, "selected_cstate": best_cstate})

    c_snippet = ""
    if not errors:
        c_snippet = _emit_mc_schedule_c(num_cores, num_parts, mf_ticks, owners, core_configs)

    return {
        "valid": len(errors) == 0,
        "cast32a_mutual_exclusion": len(errors) == 0,
        "errors": errors,
        "warnings": warnings,
        "timeline": timeline,
        "power_slack_eval": pwr_eval,
        "c_config_snippet": c_snippet,
    }


def _emit_mc_schedule_c(
    num_cores: int,
    num_parts: int,
    mf_ticks: int,
    owners: list[int],
    core_configs: list[dict[str, Any]],
) -> str:
    owners_str = ", ".join(f"{owners[p]}U" for p in range(num_parts))
    core_blocks: list[str] = []
    for c in range(num_cores):
        wins = core_configs[c]["windows"]
        win_lines = ",\n".join(
            f"                {{ .partition_id = {int(w['partition_id'])}U, .duration_ticks = {int(w['duration_ticks'])}U }}"
            for w in wins
        )
        core_blocks.append(
            f"        {{\n"
            f"            .num_partitions = {num_parts}U,\n"
            f"            .num_windows = {len(wins)}U,\n"
            f"            .major_frame_ticks = {mf_ticks}U,\n"
            f"            .windows = {{\n{win_lines}\n            }}\n"
            f"        }}"
        )
    return (
        "static const jana_mc_schedule_config_t g_studio_mc_cfg = {\n"
        f"    .num_cores = {num_cores}U,\n"
        f"    .num_global_partitions = {num_parts}U,\n"
        f"    .major_frame_ticks = {mf_ticks}U,\n"
        f"    .partition_owner_core = {{ {owners_str} }},\n"
        "    .core_configs = {\n"
        + ",\n".join(core_blocks)
        + "\n    }\n};\n"
    )


def get_memory_pml4_wx_map() -> dict[str, Any]:
    partitions = [
        {
            "partition_id": 0,
            "name": "Part0_Control",
            "ring": "Ring 3",
            "pml4_phys": "0x01030000",
            "regions": [
                {"kind": "code", "base": "0x01000000", "size": 0x10000, "perms": "R+X", "nx": False, "wx_valid": True},
                {"kind": "data", "base": "0x01010000", "size": 0x10000, "perms": "R+W+NX", "nx": True, "wx_valid": True},
                {"kind": "stack", "base": "0x01020000", "size": 0x10000, "perms": "R+W+NX", "nx": True, "wx_valid": True},
            ],
        },
        {
            "partition_id": 1,
            "name": "Part1_IO_Ring3",
            "ring": "Ring 3",
            "pml4_phys": "0x02030000",
            "regions": [
                {"kind": "code", "base": "0x02000000", "size": 0x10000, "perms": "R+X", "nx": False, "wx_valid": True},
                {"kind": "data", "base": "0x02010000", "size": 0x10000, "perms": "R+W+NX", "nx": True, "wx_valid": True},
                {"kind": "stack", "base": "0x02020000", "size": 0x10000, "perms": "R+W+NX", "nx": True, "wx_valid": True},
            ],
        },
        {
            "partition_id": 2,
            "name": "Part2_MaintShell",
            "ring": "Ring 3",
            "pml4_phys": "0x03030000",
            "regions": [
                {"kind": "code", "base": "0x03000000", "size": 0x10000, "perms": "R+X", "nx": False, "wx_valid": True},
                {"kind": "data", "base": "0x03010000", "size": 0x10000, "perms": "R+W+NX", "nx": True, "wx_valid": True},
                {"kind": "stack", "base": "0x03020000", "size": 0x10000, "perms": "R+W+NX", "nx": True, "wx_valid": True},
            ],
        },
    ]

    static_slots = [
        {
            "slot_id": i,
            "phys_base": f"0x{SLOT_PHYS_START + i * SLOT_PHYS_WINDOW:08x}",
            "phys_end": f"0x{SLOT_PHYS_START + (i + 1) * SLOT_PHYS_WINDOW - 1:08x}",
            "phys_size": SLOT_PHYS_WINDOW,
            "pml4_phys": f"0x{SLOT_PHYS_START + (i + 1) * SLOT_PHYS_WINDOW - 4096:08x}",
        }
        for i in range(MAX_PARTITIONS)
    ]

    elf_segments: list[dict[str, Any]] = []
    elf_wx_ok = True
    elf_path = BUILD_DIR / "jana-rtos.elf"
    if elf_path.exists() and shutil.which("readelf"):
        proc = subprocess.run(["readelf", "-W", "-l", str(elf_path)], text=True, capture_output=True, timeout=15)
        for ln in proc.stdout.splitlines():
            m = re.match(r"^\s*(LOAD|NOTE|GNU_STACK)\s+0x([0-9a-fA-F]+)\s+0x([0-9a-fA-F]+)\s+0x([0-9a-fA-F]+)\s+0x([0-9a-fA-F]+)\s+0x([0-9a-fA-F]+)\s+([RWE ]+)", ln)
            if m:
                flags = m.group(7).strip()
                if m.group(1) == "LOAD" and "W" in flags and "E" in flags:
                    elf_wx_ok = False
                elf_segments.append(
                    {
                        "type": m.group(1),
                        "vaddr": f"0x{m.group(3)}",
                        "filesz": f"0x{m.group(5)}",
                        "memsz": f"0x{m.group(6)}",
                        "flags": flags,
                        "wx_valid": not (m.group(1) == "LOAD" and "W" in flags and "E" in flags),
                    }
                )

    return {
        "hardware_protections": ["CR0.WP=1", "IA32_EFER.NXE=1", "CR4.SMEP=1", "CR4.SMAP=1"],
        "lapic_mmio": {"phys_addr": "0xFEE00000", "flags": "P|RW|PWT|PCD|PS|NX"},
        "ring3_selftest_pages": [
            {"vaddr": "0x40000000", "perms": "RO+X+USER", "purpose": "Ring 3 iretq stub"},
            {"vaddr": "0x40001000", "perms": "RW+NX+USER", "purpose": "Ring 3 user stack"},
        ],
        "kernel_elf_built": elf_path.exists(),
        "kernel_elf_wx_valid": elf_wx_ok,
        "kernel_elf_segments": elf_segments,
        "partitions": partitions,
        "static_slots": static_slots,
    }


def get_health_monitor_view() -> dict[str, Any]:
    return {
        "fault_classes": ["#DE", "#UD", "#DF", "#GP", "#PF", "TSP_OVERRUN", "LINUX_HB_LOSS"],
        "actions": ["IGNORE", "RESTART_PART", "STOP_PART", "SAFE_MODE"],
        "heartbeat_states": ["ONLINE", "LOST", "SAFE_DEGRADED"],
        "default_policies": [
            {"partition_id": 0, "#DE": "RESTART_PART", "#UD": "STOP_PART", "#DF": "SAFE_MODE", "#GP": "STOP_PART", "#PF": "STOP_PART", "TSP_OVERRUN": "IGNORE", "LINUX_HB_LOSS": "IGNORE"},
            {"partition_id": 1, "#DE": "RESTART_PART", "#UD": "STOP_PART", "#DF": "SAFE_MODE", "#GP": "STOP_PART", "#PF": "STOP_PART", "TSP_OVERRUN": "IGNORE", "LINUX_HB_LOSS": "SAFE_MODE"},
            {"partition_id": 2, "#DE": "IGNORE", "#UD": "STOP_PART", "#DF": "SAFE_MODE", "#GP": "STOP_PART", "#PF": "STOP_PART", "TSP_OVERRUN": "IGNORE", "LINUX_HB_LOSS": "IGNORE"},
        ],
        "trace_capacity": 16,
        "sample_trace": [
            {"seq": 1, "tick": 12, "partition_id": 1, "fault_class": "#UD", "action": "STOP_PART", "rip": "0x02000120", "containment": "sibling partitions unaffected"},
            {"seq": 2, "tick": 18, "partition_id": 1, "fault_class": "LINUX_HB_LOSS", "action": "IGNORE", "rip": "0x00000000", "containment": "RT-VM fail-operational via VT-d"},
        ],
    }


def get_debug_tools_status() -> dict[str, Any]:
    gdb_script = (
        "# JANA RTOS Workstation GDB Session Script (SPDX-License-Identifier: Apache-2.0)\n"
        "file build/jana-rtos.elf\n"
        "target remote 127.0.0.1:1234\n"
        "set architecture i386:x86-64\n"
        "break jana_kmain\n"
        "info registers\n"
    )
    acrn_launch_hint = (
        "acrnctl addvm /etc/acrn/hybrid_scenario_reference.xml && "
        "vUART console: /dev/ttyS1 | IVSHMEM hv-land: /dev/uio0"
    )
    return {
        "qemu_available": shutil.which("qemu-system-x86_64") is not None,
        "grub_mkrescue_available": shutil.which("grub-mkrescue") is not None,
        "gdb_available": shutil.which("gdb") is not None,
        "acrn_tools_available": shutil.which("acrnctl") is not None,
        "kernel_elf_exists": (BUILD_DIR / "jana-rtos.elf").exists(),
        "qemu_iso_exists": (BUILD_DIR / "jana-rtos-qemu.iso").exists(),
        "gdb_script": gdb_script,
        "acrn_launch_hint": acrn_launch_hint,
        "qemu_gdb_cmd": "qemu-system-x86_64 -cpu Broadwell -cdrom build/jana-rtos-qemu.iso -display none -serial stdio -s -S",
    }


def run_qemu_selftest() -> dict[str, Any]:
    """Run kernel build + QEMU selftest via scripts/build_and_verify.py --only qemu."""
    if not shutil.which("qemu-system-x86_64"):
        return {"status": "NOT_INSTALLED", "passed": False, "output": "qemu-system-x86_64 not installed"}
    proc = subprocess.run(
        ["python3", str(REPO_ROOT / "scripts" / "build_and_verify.py"), "--only", "qemu"],
        cwd=str(REPO_ROOT),
        text=True,
        capture_output=True,
        timeout=120,
    )
    combined = (proc.stdout or "") + "\n" + (proc.stderr or "")
    passed = proc.returncode == 0 and "[JANA] SELFTEST PASS" in combined
    return {
        "status": "PASS" if passed else "FAIL",
        "passed": passed,
        "returncode": proc.returncode,
        "output": combined.strip(),
    }
