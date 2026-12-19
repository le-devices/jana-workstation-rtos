#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""
JANA Studio — Deterministic ELF64 Signer, Static-Slot Deploy, Ring 3 Shell Bridge & IVSHMEM Peer Flow.
@req HLR-IDE-003, HLR-IDE-004, HLR-SHELL-003, HLR-SHELL-005, HLR-IPC-003
@llr LLR-IDE-006, LLR-IDE-007, LLR-IDE-008
"""

from __future__ import annotations

import json
import pathlib
import re
import shutil
import struct
import subprocess
import tempfile
from typing import Any

from ide import IDE_BUILD_DIR, IDE_ROOT, REPO_ROOT
from ide.codegen import generate_partition_skeleton
from ide.sdd_lsp import FREESTANDING_CFLAGS, HOST_CFLAGS

SHELL_BRIDGE_BIN = IDE_BUILD_DIR / "jana_shell_bridge"
LINUX_PEER_BIN = IDE_BUILD_DIR / "jana_linux_peer"
DEBUG_ENGINE_BIN = IDE_BUILD_DIR / "jana_debug_engine"
DEFAULT_SHELL_STATE = IDE_BUILD_DIR / "shell_session_state.bin"
DEFAULT_IVSHMEM_BACKING = IDE_BUILD_DIR / "ivshmem_uio_sim.bin"

SLOT_PHYS_START = 0x04000000
SLOT_PHYS_WINDOW = 0x00100000
FNV1A_OFFSET = 14695981039346656037
FNV1A_PRIME = 1099511628211
MASK64 = 0xFFFFFFFFFFFFFFFF
MASK56 = 0x00FFFFFFFFFFFFFF


def _needs_rebuild(target: pathlib.Path, deps: list[pathlib.Path]) -> bool:
    if not target.exists():
        return True
    t_mtime = target.stat().st_mtime
    return any(d.exists() and d.stat().st_mtime > t_mtime for d in deps)


def ensure_native_tools_built(force: bool = False) -> dict[str, Any]:
    IDE_BUILD_DIR.mkdir(parents=True, exist_ok=True)
    gcc_bin = shutil.which("gcc")
    if not gcc_bin:
        raise RuntimeError("gcc is required to build JANA Studio native host tools")

    bridge_deps = [
        REPO_ROOT / "shell" / "jana_shell.c",
        REPO_ROOT / "kernel" / "slot_loader.c",
        REPO_ROOT / "kernel" / "space_part.c",
        IDE_ROOT / "native" / "jana_shell_bridge.c",
    ]
    if force or _needs_rebuild(SHELL_BRIDGE_BIN, bridge_deps):
        cmd = [
            gcc_bin,
            *HOST_CFLAGS,
            "-Wstrict-prototypes",
            "-Wmissing-prototypes",
            "-Wcast-qual",
            "-Wundef",
            "-Wdouble-promotion",
            "-Wnull-dereference",
            "-Wformat=2",
            "-fanalyzer",
            f"-I{REPO_ROOT / 'include'}",
            *[str(p) for p in bridge_deps],
            "-o",
            str(SHELL_BRIDGE_BIN),
        ]
        proc = subprocess.run(cmd, cwd=str(REPO_ROOT), text=True, capture_output=True, timeout=60)
        if proc.returncode != 0:
            raise RuntimeError(f"Failed to build jana_shell_bridge:\n{proc.stderr}")

    peer_deps = [
        REPO_ROOT / "kernel" / "ivshmem_ipc.c",
        IDE_ROOT / "native" / "jana_linux_peer.c",
    ]
    if force or _needs_rebuild(LINUX_PEER_BIN, peer_deps):
        cmd = [
            gcc_bin,
            *HOST_CFLAGS,
            "-Wstrict-prototypes",
            "-Wmissing-prototypes",
            "-Wcast-qual",
            "-Wundef",
            "-Wdouble-promotion",
            "-Wnull-dereference",
            "-Wformat=2",
            "-fanalyzer",
            f"-I{REPO_ROOT / 'include'}",
            *[str(p) for p in peer_deps],
            "-o",
            str(LINUX_PEER_BIN),
        ]
        proc = subprocess.run(cmd, cwd=str(REPO_ROOT), text=True, capture_output=True, timeout=60)
        if proc.returncode != 0:
            raise RuntimeError(f"Failed to build jana_linux_peer:\n{proc.stderr}")

    debug_deps = [
        REPO_ROOT / "kernel" / "tsp_sched.c",
        REPO_ROOT / "kernel" / "mc_sched.c",
        REPO_ROOT / "kernel" / "space_part.c",
        REPO_ROOT / "kernel" / "spsc_ring.c",
        REPO_ROOT / "kernel" / "slot_loader.c",
        REPO_ROOT / "kernel" / "hm.c",
        REPO_ROOT / "kernel" / "power_mgr.c",
        REPO_ROOT / "kernel" / "ivshmem_ipc.c",
        REPO_ROOT / "posix" / "posix_time.c",
        REPO_ROOT / "posix" / "posix_pthread.c",
        REPO_ROOT / "posix" / "posix_ipc.c",
        IDE_ROOT / "native" / "jana_debug_engine.c",
    ]
    if force or _needs_rebuild(DEBUG_ENGINE_BIN, debug_deps):
        cmd = [
            gcc_bin,
            *HOST_CFLAGS,
            "-g",
            "-Wstrict-prototypes",
            "-Wmissing-prototypes",
            "-Wcast-qual",
            "-Wundef",
            "-Wdouble-promotion",
            "-Wnull-dereference",
            "-Wformat=2",
            "-fanalyzer",
            "-no-pie",
            f"-I{REPO_ROOT / 'include'}",
            *[str(p) for p in debug_deps],
            "-o",
            str(DEBUG_ENGINE_BIN),
        ]
        proc = subprocess.run(cmd, cwd=str(REPO_ROOT), text=True, capture_output=True, timeout=60)
        if proc.returncode != 0:
            raise RuntimeError(f"Failed to build jana_debug_engine:\n{proc.stderr}")

    return {
        "shell_bridge": str(SHELL_BRIDGE_BIN),
        "linux_peer": str(LINUX_PEER_BIN),
        "debug_engine": str(DEBUG_ENGINE_BIN),
        "built": True,
    }


def _fnv1a_mix_u64(h: int, val: int) -> int:
    acc = h & MASK64
    for b in range(8):
        byte_val = (val >> (b * 8)) & 0xFF
        lo = acc & MASK56
        hi = (acc >> 56) & 0xFF
        acc = (((lo << 8) | hi) ^ byte_val ^ FNV1A_PRIME) & MASK64
    return acc


def compute_elf64_integrity_tag(elf_bytes: bytes) -> dict[str, Any]:
    """Bit-for-bit compatible with kernel/slot_loader.c jana_slot_compute_integrity."""
    if len(elf_bytes) < 64:
        raise ValueError("ELF64 image shorter than 64 bytes")
    magic, ei_class, ei_data = struct.unpack_from("<IBB", elf_bytes, 0)
    if magic != 0x464C457F or ei_class != 2 or ei_data != 1:
        raise ValueError("Not a valid little-endian ELF64 binary")

    elf_type, machine = struct.unpack_from("<HH", elf_bytes, 16)
    entry_vaddr, phoff = struct.unpack_from("<QQ", elf_bytes, 24)
    ehsize, phentsize, phnum = struct.unpack_from("<HHH", elf_bytes, 52)
    if ehsize != 64 or phentsize != 56 or phoff != 64 or not (1 <= phnum <= 4):
        raise ValueError(f"ELF64 header incompatible with slot_loader.c (phoff={phoff}, phnum={phnum})")
    if len(elf_bytes) < 64 + (phnum * 56):
        raise ValueError("ELF64 truncated before program headers")

    phdrs: list[dict[str, int]] = []
    for i in range(phnum):
        off = 64 + i * 56
        p_type, p_flags, _off, vaddr, _paddr, filesz, memsz, _align = struct.unpack_from("<IIQQQQQQ", elf_bytes, off)
        phdrs.append(
            {
                "p_type": p_type,
                "flags": p_flags,
                "vaddr": vaddr,
                "filesz": filesz,
                "memsz": memsz,
            }
        )

    h = FNV1A_OFFSET
    h = _fnv1a_mix_u64(h, magic)
    h = _fnv1a_mix_u64(h, elf_type)
    h = _fnv1a_mix_u64(h, machine)
    h = _fnv1a_mix_u64(h, phnum)
    h = _fnv1a_mix_u64(h, entry_vaddr)
    for ph in phdrs:
        h = _fnv1a_mix_u64(h, ph["p_type"])
        h = _fnv1a_mix_u64(h, ph["flags"])
        h = _fnv1a_mix_u64(h, ph["vaddr"])
        h = _fnv1a_mix_u64(h, ph["filesz"])
        h = _fnv1a_mix_u64(h, ph["memsz"])
    if h == 0:
        h = 1

    return {
        "magic": f"0x{magic:08x}",
        "elf_type": elf_type,
        "machine": machine,
        "phnum": phnum,
        "entry_vaddr": f"0x{entry_vaddr:016x}",
        "integrity_tag_u64": h,
        "integrity_tag_hex": f"0x{h:016x}",
        "phdrs": phdrs,
    }


def build_and_sign_slot_elf64(slot_id: int, out_dir: pathlib.Path | None = None, app_name: str = "studio_app") -> dict[str, Any]:
    """Compile a real freestanding zero-heap partition into an ELF64 W^X binary for slot_id and sign it."""
    if not (0 <= slot_id < 8):
        raise ValueError("slot_id must be in 0..7")
    ensure_native_tools_built()

    if out_dir is None:
        out_dir = IDE_BUILD_DIR / "apps"
    out_dir.mkdir(parents=True, exist_ok=True)

    slot_base = SLOT_PHYS_START + (slot_id * SLOT_PHYS_WINDOW)
    text_vaddr = slot_base + 0x1000
    data_vaddr = slot_base + 0x4000

    skel = generate_partition_skeleton(app_name, slot_id=slot_id, stack_bytes=4096, buffer_words=16, use_posix=False)
    entry_c = f"""/**
 * @file {app_name}_entry.c
 * @brief Freestanding Ring 3 slot entry point compiled by JANA Studio.
 * @req HLR-IDE-004, HLR-SHELL-005
 * @llr LLR-IDE-007
 * SPDX-License-Identifier: Apache-2.0
 */
#include "{app_name}_part.h"

static jana_{app_name}_state_t g_entry_state;
static volatile uint32_t g_slot_marker = 0x4A414E41U;

void _start(void);

void _start(void)
{{
    uint64_t iter = 0ULL;

    if (jana_{app_name}_init(&g_entry_state) == JANA_OK) {{
        (void)jana_{app_name}_step(&g_entry_state, (uint64_t)g_slot_marker);
    }}
    for (;;) {{
        uint64_t sys_num = 3ULL;
        uint64_t hb_val = (uint64_t)g_slot_marker + iter;
        __asm__ volatile("int $0x80" : "+a"(sys_num) : "D"(hb_val) : "memory");
        sys_num = 4ULL;
        __asm__ volatile("int $0x80" : "+a"(sys_num) : : "memory");
        iter += 1ULL;
    }}
}}
"""
    linker_ld = f"""/* SPDX-License-Identifier: Apache-2.0 */
ENTRY(_start)
PHDRS
{{
    text PT_LOAD FLAGS(5);
    data PT_LOAD FLAGS(6);
}}
SECTIONS
{{
    . = 0x{text_vaddr:08x};
    .text : {{
        *(.text*)
        *(.rodata*)
    }} :text
    . = 0x{data_vaddr:08x};
    .data : {{
        *(.data*)
        *(.bss*)
        *(COMMON)
    }} :data
    /DISCARD/ : {{
        *(.comment*)
        *(.note*)
        *(.eh_frame*)
    }}
}}
"""

    elf_out = out_dir / f"{app_name}_slot{slot_id}.elf"
    with tempfile.TemporaryDirectory(prefix="jana_app_build_") as tmpdir:
        tmp = pathlib.Path(tmpdir)
        for fname, code in skel["files"].items():
            (tmp / fname).write_text(code, encoding="utf-8")
        (tmp / f"{app_name}_entry.c").write_text(entry_c, encoding="utf-8")
        ld_path = tmp / "slot.ld"
        ld_path.write_text(linker_ld, encoding="utf-8")

        objs: list[str] = []
        for c_path in [tmp / f"{app_name}_part.c", tmp / f"{app_name}_entry.c"]:
            obj = tmp / (c_path.stem + ".o")
            proc = subprocess.run(
                [
                    "gcc",
                    *FREESTANDING_CFLAGS,
                    f"-I{tmp}",
                    f"-I{REPO_ROOT / 'include'}",
                    "-c",
                    str(c_path),
                    "-o",
                    str(obj),
                ],
                text=True,
                capture_output=True,
                timeout=30,
            )
            if proc.returncode != 0:
                raise RuntimeError(f"Compilation failed for {c_path.name}:\n{proc.stderr}")
            objs.append(str(obj))

        ld_proc = subprocess.run(
            ["ld", "-m", "elf_x86_64", "-T", str(ld_path), "-nostdlib", "-n", "-o", str(elf_out), *objs],
            text=True,
            capture_output=True,
            timeout=30,
        )
        if ld_proc.returncode != 0:
            raise RuntimeError(f"Linking failed for {elf_out.name}:\n{ld_proc.stderr}")

    elf_bytes = elf_out.read_bytes()
    py_sig = compute_elf64_integrity_tag(elf_bytes)

    if shutil.which("nm"):
        nm_proc = subprocess.run(["nm", "-u", str(elf_out)], text=True, capture_output=True, timeout=15)
        if nm_proc.returncode != 0 or nm_proc.stdout.strip():
            raise RuntimeError(f"Slot ELF64 has undefined symbols:\n{nm_proc.stdout}{nm_proc.stderr}")
    if shutil.which("objdump"):
        od_proc = subprocess.run(["objdump", "-d", str(elf_out)], text=True, capture_output=True, timeout=15)
        simd_matches = re.findall(r"%[xyz]mm\d+|%mm[0-7]\b", od_proc.stdout)
        if od_proc.returncode != 0 or simd_matches:
            raise RuntimeError(f"Slot ELF64 contains forbidden FPU/SIMD instructions: {simd_matches[:5]}")

    c_proc = subprocess.run(
        [str(SHELL_BRIDGE_BIN), "--sign-elf", str(elf_out), "--slot", str(slot_id)],
        cwd=str(REPO_ROOT),
        text=True,
        capture_output=True,
        timeout=15,
    )
    if c_proc.returncode != 0:
        raise RuntimeError(f"jana_shell_bridge --sign-elf failed:\n{c_proc.stderr}")
    c_sig = json.loads(c_proc.stdout)

    if py_sig["integrity_tag_hex"] != c_sig["integrity_tag_hex"]:
        raise RuntimeError(f"Integrity tag mismatch Python={py_sig['integrity_tag_hex']} vs C={c_sig['integrity_tag_hex']}")
    if not c_sig["slot_fit_ok"]:
        raise RuntimeError(f"ELF64 image did not fit slot {slot_id} W^X bounds")

    sig_path = elf_out.with_suffix(".sig.json")
    sig_meta = {
        "slot_id": slot_id,
        "elf_path": str(elf_out),
        "integrity_tag_hex": c_sig["integrity_tag_hex"],
        "integrity_tag_u64": c_sig["integrity_tag_u64"],
        "entry_vaddr": c_sig["entry_vaddr"],
        "phnum": c_sig["phnum"],
        "slot_fit_ok": c_sig["slot_fit_ok"],
        "wx_verified": True,
    }
    sig_path.write_text(json.dumps(sig_meta, indent=2), encoding="utf-8")
    return sig_meta


def exec_shell_command(
    cmd: str,
    state_file: pathlib.Path | None = None,
    elf_path: pathlib.Path | None = None,
    tag_hex: str | None = None,
    reset: bool = False,
) -> dict[str, Any]:
    ensure_native_tools_built()
    st_path = state_file or DEFAULT_SHELL_STATE
    st_path.parent.mkdir(parents=True, exist_ok=True)

    args = [str(SHELL_BRIDGE_BIN), "--state", str(st_path)]
    if reset:
        args.append("--reset")
    else:
        args.extend(["--cmd", cmd])
        if elf_path is not None:
            args.extend(["--elf", str(elf_path)])
        if tag_hex is not None:
            args.extend(["--tag", tag_hex])

    proc = subprocess.run(args, cwd=str(REPO_ROOT), text=True, capture_output=True, timeout=15)
    if not proc.stdout.strip():
        raise RuntimeError(f"jana_shell_bridge produced no output (rc={proc.returncode}): {proc.stderr}")
    data = json.loads(proc.stdout)
    data["returncode"] = proc.returncode
    return data


def run_end_to_end_slot_deploy_flow(slot_id: int = 0) -> dict[str, Any]:
    """Full HLR-IDE-004 flow: build & sign ELF64 -> OPERATIONAL deny -> MAINTENANCE install/start/stop/uninstall + zero-remnant check."""
    ensure_native_tools_built()
    with tempfile.TemporaryDirectory(prefix="jana_deploy_") as tmpdir:
        tmp = pathlib.Path(tmpdir)
        state_file = tmp / "shell_state.bin"
        sig_meta = build_and_sign_slot_elf64(slot_id=slot_id, out_dir=tmp, app_name="deploy_demo")
        elf_path = pathlib.Path(sig_meta["elf_path"])
        tag_hex = sig_meta["integrity_tag_hex"]

        exec_shell_command("", state_file=state_file, reset=True)
        step_op_deny = exec_shell_command(f"app install {slot_id}", state_file=state_file, elf_path=elf_path, tag_hex=tag_hex)
        step_maint = exec_shell_command("mode maint", state_file=state_file)
        step_install = exec_shell_command(f"app install {slot_id}", state_file=state_file, elf_path=elf_path, tag_hex=tag_hex)
        step_start = exec_shell_command(f"app start {slot_id}", state_file=state_file)
        step_stop = exec_shell_command(f"app stop {slot_id}", state_file=state_file)
        step_uninstall = exec_shell_command(f"app uninstall {slot_id}", state_file=state_file)
        step_op_restore = exec_shell_command("mode op", state_file=state_file)

        slot_after = step_uninstall["slots"][slot_id]
        inst_slot = step_install["slots"][slot_id]
        passed = (
            "denied in OPERATIONAL" in step_op_deny["output"]
            and step_maint["op_mode"] == "MAINTENANCE"
            and inst_slot["state"] == "INSTALLED"
            and int(inst_slot["entry_vaddr"], 16) == int(sig_meta["entry_vaddr"], 16)
            and inst_slot["integrity_tag"] == sig_meta["integrity_tag_hex"]
            and step_start["slots"][slot_id]["state"] == "RUNNING"
            and step_stop["slots"][slot_id]["state"] == "INSTALLED"
            and step_stop["slots"][slot_id]["quiesced"] is True
            and slot_after["state"] == "EMPTY"
            and slot_after["ipc_cap_mask"] == 0
            and slot_after["scrub_count"] == 1
            and slot_after["backing_all_zero"] is True
            and step_op_restore["op_mode"] == "OPERATIONAL"
        )
        return {
            "passed": passed,
            "slot_id": slot_id,
            "signed_image": sig_meta,
            "steps": {
                "operational_denied": step_op_deny["output"].strip(),
                "mode_maint": step_maint["op_mode"],
                "install": step_install["slots"][slot_id]["state"],
                "start": step_start["slots"][slot_id]["state"],
                "stop": step_stop["slots"][slot_id]["state"],
                "uninstall_state": slot_after["state"],
                "uninstall_scrub_count": slot_after["scrub_count"],
                "uninstall_zero_remnant": slot_after["backing_all_zero"],
                "mode_op_restored": step_op_restore["op_mode"],
            },
        }


def run_linux_rtos_ivshmem_exchange(message_text: str = "JANA_STUDIO_PING") -> dict[str, Any]:
    """End-to-end deterministic Linux /dev/uioX <-> RTOS IVSHMEM wire exchange."""
    ensure_native_tools_built()
    with tempfile.TemporaryDirectory(prefix="jana_ipc_") as tmpdir:
        shm_file = pathlib.Path(tmpdir) / "uio_ivshmem.bin"
        steps: list[dict[str, Any]] = []
        for args in [
            ["--dev", str(shm_file), "--mode", "init", "--create"],
            ["--dev", str(shm_file), "--mode", "handshake"],
            ["--dev", str(shm_file), "--mode", "send-linux", "--seq", "101", "--type", "7", "--text", message_text],
            ["--dev", str(shm_file), "--mode", "rtos-echo"],
            ["--dev", str(shm_file), "--mode", "recv-linux"],
            ["--dev", str(shm_file), "--mode", "status"],
        ]:
            proc = subprocess.run([str(LINUX_PEER_BIN), *args], cwd=str(REPO_ROOT), text=True, capture_output=True, timeout=15)
            if proc.returncode != 0:
                raise RuntimeError(f"jana_linux_peer {args} failed: {proc.stderr}\n{proc.stdout}")
            steps.append(json.loads(proc.stdout))

        recv_step = steps[4]
        status_step = steps[5]
        expected_reply = f"ACK:{message_text}"[:32]
        passed = (
            recv_step["status"] == 0
            and recv_step["seq"] == 101
            and recv_step["msg_type"] == 7
            and recv_step["text"] == expected_reply
            and status_step["valid"] is True
            and status_step["rtos_ready"] == 1
            and status_step["linux_ready"] == 1
            and status_step["rtos_hb"] >= 1
            and status_step["linux_hb"] >= 1
        )
        return {
            "passed": passed,
            "sent_text": message_text,
            "received_text": recv_step["text"],
            "expected_reply": expected_reply,
            "wire_status": status_step,
            "steps": steps,
        }
