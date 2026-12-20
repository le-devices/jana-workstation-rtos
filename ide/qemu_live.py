#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""
JANA Studio — Live End-to-End QEMU Runtime Manager (SMP APs, vUART TCP, IVSHMEM BAR2, Ring 3 ELF64, GDB Stub).
@req HLR-SYS-001, HLR-SYS-002, HLR-IPC-002, HLR-IPC-003, HLR-SHELL-003, HLR-SHELL-005, HLR-IDE-003, HLR-IDE-004
@llr LLR-BOOT-002, LLR-SMP-001, LLR-IVSHMEM-003, LLR-IDE-007, LLR-IDE-008
"""

from __future__ import annotations

import json
import os
import pathlib
import re
import shutil
import socket
import struct
import subprocess
import tempfile
import threading
import time
from typing import Any

from ide import REPO_ROOT, deploy_flow
from ide.sdd_lsp import FREESTANDING_CFLAGS

BUILD_DIR = REPO_ROOT / "build"
OBJ_DIR = BUILD_DIR / "obj"
LIVE_ELF = BUILD_DIR / "jana-rtos-live.elf"
LIVE_ISO = BUILD_DIR / "jana-rtos-live.iso"
LIVE_ISO_DIR = BUILD_DIR / "iso_live"
LIVE_SHM_DEFAULT = pathlib.Path("/dev/shm/jana_ivshmem_live")

JANA_LIVE_ELF_MAILBOX_OFFSET = 0x2000
JANA_LIVE_ELF_MAILBOX_MAGIC = 0x4A454C46
JANA_LIVE_ELF_MAX_BYTES = 16384
IVSHMEM_SHM_SIZE = 1048576

KERNEL_C_SOURCES = [
    "kernel/tsp_sched.c",
    "kernel/mc_sched.c",
    "kernel/space_part.c",
    "kernel/spsc_ring.c",
    "kernel/ivshmem_ipc.c",
    "kernel/slot_loader.c",
    "kernel/hm.c",
    "kernel/power_mgr.c",
    "kernel/kmain.c",
    "posix/posix_time.c",
    "posix/posix_io.c",
    "posix/posix_pthread.c",
    "posix/posix_ipc.c",
    "posix/posix_api.c",
    "shell/jana_shell.c",
    "drivers/vuart.c",
    "drivers/ivshmem.c",
    "drivers/ring3_eth.c",
    "drivers/ring3_vtd_io.c",
    "drivers/ring3_nvme.c",
    "arch/x86_64/smp.c",
    "arch/x86_64/idt.c",
]

_LOCK = threading.RLock()
_STATE: dict[str, Any] = {
    "proc": None,
    "sock": None,
    "vuart_port": None,
    "gdb_port": None,
    "shm_path": None,
    "smp": 2,
    "boot_log": "",
    "started_at": None,
}


def _pick_free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
        s.bind(("127.0.0.1", 0))
        return int(s.getsockname()[1])


def _default_shm_path() -> pathlib.Path:
    shm_dir = pathlib.Path("/dev/shm")
    if shm_dir.exists() and os.access(shm_dir, os.W_OK):
        return LIVE_SHM_DEFAULT
    return BUILD_DIR / "jana_ivshmem_live.bin"


def build_live_iso(force: bool = False) -> dict[str, Any]:
    if not shutil.which("gcc") or not shutil.which("as") or not shutil.which("ld"):
        raise RuntimeError("gcc/as/ld are required to build jana-rtos-live.elf")
    if not shutil.which("grub-mkrescue"):
        raise RuntimeError("grub-mkrescue is required to build jana-rtos-live.iso")

    OBJ_DIR.mkdir(parents=True, exist_ok=True)
    BUILD_DIR.mkdir(parents=True, exist_ok=True)

    # Check if kernel ELF objects need building
    if force or not (OBJ_DIR / "boot.o").exists() or not (OBJ_DIR / "smp.o").exists():
        proc = subprocess.run(["make", "kernel"], cwd=str(REPO_ROOT), text=True, capture_output=True, timeout=90)
        if proc.returncode != 0:
            raise RuntimeError(f"make kernel failed:\n{proc.stderr}\n{proc.stdout}")

    live_kmain_obj = OBJ_DIR / "kmain_live.o"
    deps = [
        REPO_ROOT / "kernel" / "kmain.c",
        REPO_ROOT / "arch" / "x86_64" / "boot.S",
        REPO_ROOT / "arch" / "x86_64" / "isr.S",
        REPO_ROOT / "arch" / "x86_64" / "smp.c",
        REPO_ROOT / "arch" / "x86_64" / "idt.c",
        REPO_ROOT / "drivers" / "vuart.c",
    ]
    need_rebuild = force or not LIVE_ISO.exists() or not LIVE_ELF.exists()
    if not need_rebuild:
        iso_mtime = LIVE_ISO.stat().st_mtime
        need_rebuild = any(d.exists() and d.stat().st_mtime > iso_mtime for d in deps)

    if need_rebuild:
        cmd_kmain = [
            "gcc",
            *FREESTANDING_CFLAGS,
            "-DJANA_QEMU_LIVE_RUNTIME",
            "-Iinclude",
            "-Iinclude/posix",
            "-Iarch/x86_64",
            "-c",
            "kernel/kmain.c",
            "-o",
            str(live_kmain_obj),
        ]
        p = subprocess.run(cmd_kmain, cwd=str(REPO_ROOT), text=True, capture_output=True, timeout=60)
        if p.returncode != 0:
            raise RuntimeError(f"Failed to compile kmain_live.o:\n{p.stderr}")

        objs = [str(OBJ_DIR / "boot.o"), str(OBJ_DIR / "isr.o")]
        for rel in KERNEL_C_SOURCES:
            if rel == "kernel/kmain.c":
                objs.append(str(live_kmain_obj))
            else:
                objs.append(str(OBJ_DIR / (pathlib.Path(rel).stem + ".o")))

        p_ld = subprocess.run(
            ["ld", "-m", "elf_x86_64", "-T", "arch/x86_64/linker.ld", "-nostdlib", "-o", str(LIVE_ELF), *objs],
            cwd=str(REPO_ROOT),
            text=True,
            capture_output=True,
            timeout=60,
        )
        if p_ld.returncode != 0:
            raise RuntimeError(f"Failed to link jana-rtos-live.elf:\n{p_ld.stderr}")

        shutil.rmtree(LIVE_ISO_DIR, ignore_errors=True)
        grub_dir = LIVE_ISO_DIR / "boot" / "grub"
        grub_dir.mkdir(parents=True, exist_ok=True)
        shutil.copy2(LIVE_ELF, LIVE_ISO_DIR / "boot" / "jana-rtos.elf")
        (grub_dir / "grub.cfg").write_text(
            'set timeout=0\nset default=0\nmenuentry "JANA RTOS Workstation Live" {\n'
            "  multiboot2 /boot/jana-rtos.elf\n  boot\n}\n",
            encoding="utf-8",
        )
        p_iso = subprocess.run(
            ["grub-mkrescue", "-o", str(LIVE_ISO), str(LIVE_ISO_DIR)],
            cwd=str(REPO_ROOT),
            text=True,
            capture_output=True,
            timeout=90,
        )
        if p_iso.returncode != 0:
            raise RuntimeError(f"grub-mkrescue failed:\n{p_iso.stderr}\n{p_iso.stdout}")

    return {"elf": str(LIVE_ELF), "iso": str(LIVE_ISO), "rebuilt": need_rebuild}


def _read_until(sock: socket.socket, marker: str, timeout_s: float) -> str:
    deadline = time.monotonic() + timeout_s
    chunks: list[bytes] = []
    sock.settimeout(0.25)
    while time.monotonic() < deadline:
        try:
            data = sock.recv(4096)
            if not data:
                break
            chunks.append(data)
            text = b"".join(chunks).decode("utf-8", errors="replace")
            if marker in text:
                return text
        except socket.timeout:
            continue
    return b"".join(chunks).decode("utf-8", errors="replace")


def _drain_pending(sock: socket.socket) -> None:
    sock.settimeout(0.05)
    while True:
        try:
            data = sock.recv(4096)
            if not data:
                break
        except socket.timeout:
            break


def _is_running_unlocked() -> bool:
    proc = _STATE["proc"]
    return proc is not None and proc.poll() is None


def stop_qemu_live() -> dict[str, Any]:
    with _LOCK:
        sock = _STATE.get("sock")
        if sock is not None:
            try:
                sock.close()
            except OSError:
                pass
            _STATE["sock"] = None

        proc = _STATE.get("proc")
        was_running = False
        if proc is not None:
            was_running = proc.poll() is None
            if was_running:
                proc.terminate()
                try:
                    proc.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait(timeout=3)
            for pipe in (proc.stdout, proc.stderr):
                if pipe is not None:
                    try:
                        pipe.close()
                    except OSError:
                        pass
            _STATE["proc"] = None

        _STATE["vuart_port"] = None
        _STATE["gdb_port"] = None
        _STATE["shm_path"] = None
        _STATE["started_at"] = None
        return {"ok": True, "running": False, "was_running": was_running}


def start_qemu_live(
    smp: int = 2,
    force_rebuild: bool = False,
    vuart_port: int | None = None,
    gdb_port: int | None = None,
    shm_path: str | None = None,
    boot_timeout_s: float = 20.0,
) -> dict[str, Any]:
    if not shutil.which("qemu-system-x86_64"):
        raise RuntimeError("qemu-system-x86_64 is required")

    with _LOCK:
        if _is_running_unlocked():
            return get_qemu_live_status()

        build_info = build_live_iso(force=force_rebuild)
        deploy_flow.ensure_native_tools_built()

        v_port = vuart_port if vuart_port else _pick_free_port()
        g_port = gdb_port if gdb_port else _pick_free_port()
        if g_port == v_port:
            g_port = _pick_free_port()

        shm_p = pathlib.Path(shm_path) if shm_path else _default_shm_path()
        shm_p.parent.mkdir(parents=True, exist_ok=True)
        with shm_p.open("wb") as fp:
            fp.truncate(IVSHMEM_SHM_SIZE)

        cmd = [
            "qemu-system-x86_64",
            "-cpu",
            "Broadwell",
            "-smp",
            str(max(1, min(4, int(smp)))),
            "-m",
            "256M",
            "-cdrom",
            str(LIVE_ISO),
            "-display",
            "none",
            "-no-reboot",
            "-serial",
            f"tcp:127.0.0.1:{v_port},server=on,wait=off",
            "-object",
            f"memory-backend-file,id=jana_shm,share=on,mem-path={shm_p},size={IVSHMEM_SHM_SIZE}",
            "-device",
            "ivshmem-plain,memdev=jana_shm",
            "-gdb",
            f"tcp:127.0.0.1:{g_port}",
        ]
        proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE)

        sock: socket.socket | None = None
        deadline = time.monotonic() + boot_timeout_s
        while time.monotonic() < deadline:
            if proc.poll() is not None:
                err = (proc.stderr.read() if proc.stderr else b"").decode("utf-8", errors="replace")
                raise RuntimeError(f"QEMU live exited early (rc={proc.returncode}): {err}")
            try:
                cand = socket.create_connection(("127.0.0.1", v_port), timeout=1.0)
                sock = cand
                break
            except OSError:
                time.sleep(0.1)

        if sock is None:
            proc.terminate()
            raise RuntimeError(f"Timed out waiting for QEMU vUART TCP on port {v_port}")

        boot_log = _read_until(sock, "jana> ", timeout_s=boot_timeout_s)
        if "[JANA] SELFTEST PASS" not in boot_log or "[JANA-LIVE] READY" not in boot_log:
            sock.close()
            proc.terminate()
            proc.wait(timeout=3)
            raise RuntimeError(f"QEMU live boot failed:\n{boot_log}")

        _STATE["proc"] = proc
        _STATE["sock"] = sock
        _STATE["vuart_port"] = v_port
        _STATE["gdb_port"] = g_port
        _STATE["shm_path"] = str(shm_p)
        _STATE["smp"] = max(1, min(4, int(smp)))
        _STATE["boot_log"] = boot_log
        _STATE["started_at"] = time.time()
        _STATE["build_info"] = build_info

        return get_qemu_live_status()


def parse_live_metrics(text: str) -> dict[str, Any]:
    m = re.search(
        r"live:\s+smp_online=(\d+)\s+ap1_ticks=(\d+)\s+ivshmem=(\S+)\s+"
        r"slot0_steps=(\d+)\s+slot0_preempts=(\d+)\s+slot0_yields=(\d+)\s+"
        r"slot0_faults=(\d+)\s+slot0_hb=(0x[0-9a-fA-F]+)",
        text,
    )
    if not m:
        return {}
    return {
        "smp_online": int(m.group(1)),
        "ap1_ticks": int(m.group(2)),
        "ivshmem": m.group(3),
        "slot0_steps": int(m.group(4)),
        "slot0_preempts": int(m.group(5)),
        "slot0_yields": int(m.group(6)),
        "slot0_faults": int(m.group(7)),
        "slot0_hb": m.group(8),
    }


def parse_slot_live_lines(text: str) -> list[dict[str, Any]]:
    slots: list[dict[str, Any]] = []
    for m in re.finditer(
        r"slot_live:\s+id=(\d+)\s+state=(\d+)\s+steps=(\d+)\s+yields=(\d+)\s+"
        r"preempts=(\d+)\s+faults=(\d+)\s+faulted=(\d+)\s+exited=(\d+)\s+hb=(0x[0-9a-fA-F]+)",
        text,
    ):
        slots.append(
            {
                "id": int(m.group(1)),
                "state": int(m.group(2)),
                "steps": int(m.group(3)),
                "yields": int(m.group(4)),
                "preempts": int(m.group(5)),
                "faults": int(m.group(6)),
                "faulted": int(m.group(7)),
                "exited": int(m.group(8)),
                "hb": m.group(9),
            }
        )
    return slots


def get_qemu_live_status() -> dict[str, Any]:
    with _LOCK:
        running = _is_running_unlocked()
        proc = _STATE.get("proc")
        boot_log = str(_STATE.get("boot_log") or "")
        return {
            "ok": True,
            "running": running,
            "pid": proc.pid if (running and proc is not None) else None,
            "smp": _STATE.get("smp"),
            "vuart_port": _STATE.get("vuart_port"),
            "gdb_port": _STATE.get("gdb_port"),
            "gdb_remote": f"127.0.0.1:{_STATE['gdb_port']}" if _STATE.get("gdb_port") else None,
            "shm_path": _STATE.get("shm_path"),
            "iso_path": str(LIVE_ISO),
            "selftest_pass": "[JANA] SELFTEST PASS" in boot_log,
            "smp_ap_live": "smp_ap_live=OK" in boot_log,
            "spsc_rt_ok": "spsc_rt=OK" in boot_log,
            "ivshmem_bar2_ok": "ivshmem_bar2=OK" in boot_log,
            "boot_log": boot_log,
        }


def send_vuart_command(cmd: str, timeout_s: float = 5.0) -> dict[str, Any]:
    clean = (cmd or "").strip()
    if not clean:
        clean = "help"
    with _LOCK:
        if not _is_running_unlocked() or _STATE["sock"] is None:
            raise RuntimeError("QEMU live is not running")
        sock: socket.socket = _STATE["sock"]
        _drain_pending(sock)
        sock.sendall((clean + "\r").encode("utf-8"))
        raw = _read_until(sock, "jana> ", timeout_s=timeout_s)
        out = raw.replace("\r\n", "\n")
        if out.endswith("jana> "):
            out = out[:-6]
        return {
            "ok": True,
            "cmd": clean,
            "output": out.strip(),
            "metrics": parse_live_metrics(out),
            "slots": parse_slot_live_lines(out),
        }


def exchange_ivshmem_live(message_text: str = "JANA_QEMU_PING", seq: int = 202, msg_type: int = 9) -> dict[str, Any]:
    """Real Linux jana_linux_peer <-> live QEMU RTOS BAR2 IVSHMEM exchange (NO host echo stub)."""
    with _LOCK:
        if not _is_running_unlocked() or not _STATE.get("shm_path"):
            raise RuntimeError("QEMU live is not running")
        shm_path = str(_STATE["shm_path"])

    deploy_flow.ensure_native_tools_built()
    peer = str(deploy_flow.LINUX_PEER_BIN)

    def run_peer(args: list[str]) -> dict[str, Any]:
        proc = subprocess.run([peer, *args], cwd=str(REPO_ROOT), text=True, capture_output=True, timeout=10)
        if proc.returncode != 0:
            raise RuntimeError(f"jana_linux_peer failed: {proc.stderr}\n{proc.stdout}")
        return json.loads(proc.stdout)

    st_before = run_peer(["--dev", shm_path, "--mode", "status"])
    hs = run_peer(["--dev", shm_path, "--mode", "handshake"])
    sent = run_peer(
        [
            "--dev",
            shm_path,
            "--mode",
            "send-linux",
            "--seq",
            str(seq),
            "--type",
            str(msg_type),
            "--text",
            message_text,
        ]
    )

    # Wait for the live JANA RTOS inside QEMU to drain linux_to_rtos and reply ACK:...
    deadline = time.monotonic() + 5.0
    recv: dict[str, Any] = {"status": -1}
    while time.monotonic() < deadline:
        recv = run_peer(["--dev", shm_path, "--mode", "recv-linux"])
        if recv.get("status") == 0:
            break
        time.sleep(0.05)

    st_after = run_peer(["--dev", shm_path, "--mode", "status"])
    expected_reply = f"ACK:{message_text}"[:32]
    passed = (
        recv.get("status") == 0
        and recv.get("seq") == seq
        and recv.get("msg_type") == msg_type
        and recv.get("text") == expected_reply
        and st_after.get("valid") is True
        and st_after.get("rtos_hb", 0) > st_before.get("rtos_hb", 0)
    )
    return {
        "ok": True,
        "passed": passed,
        "sent_text": message_text,
        "received_text": recv.get("text", ""),
        "expected_reply": expected_reply,
        "rtos_hb_before": st_before.get("rtos_hb", 0),
        "rtos_hb_after": st_after.get("rtos_hb", 0),
        "handshake": hs,
        "send": sent,
        "recv": recv,
        "status_after": st_after,
    }


def _write_elf_mailbox(shm_path: str, slot_id: int, elf_bytes: bytes, integrity_tag_u64: int) -> None:
    if len(elf_bytes) > JANA_LIVE_ELF_MAX_BYTES:
        raise ValueError(f"ELF64 exceeds live mailbox capacity ({len(elf_bytes)} > {JANA_LIVE_ELF_MAX_BYTES})")
    header = struct.pack(
        "<QIIII",
        int(integrity_tag_u64),
        JANA_LIVE_ELF_MAILBOX_MAGIC,
        int(slot_id),
        len(elf_bytes),
        1,
    )
    with open(shm_path, "r+b") as fp:
        fp.seek(JANA_LIVE_ELF_MAILBOX_OFFSET)
        fp.write(header)
        fp.write(elf_bytes)
        fp.flush()


def parse_live_timeline(text: str) -> list[dict[str, Any]]:
    entries: list[dict[str, Any]] = []
    for m in re.finditer(
        r"rt_timeline:\s+slot=(\d+)\s+steps=(\d+)\s+yields=(\d+)\s+"
        r"preempts=(\d+)\s+tsc_delta=(\d+)\s+hb=(0x[0-9a-fA-F]+)",
        text,
    ):
        entries.append(
            {
                "slot_id": int(m.group(1)),
                "steps": int(m.group(2)),
                "yields": int(m.group(3)),
                "preempts": int(m.group(4)),
                "tsc_delta": int(m.group(5)),
                "hb_word": m.group(6),
            }
        )
    return entries


def get_live_timeline(timeout_s: float = 5.0) -> dict[str, Any]:
    res = send_vuart_command("trace", timeout_s=timeout_s)
    return {
        "ok": True,
        "entries": parse_live_timeline(res["output"]),
        "raw": res["output"],
    }


def capture_live_vuart_bundle(timeout_s: float = 5.0) -> dict[str, Any]:
    """Atomically sample status, hm, and trace from live QEMU under _LOCK."""
    with _LOCK:
        live_status = get_qemu_live_status()
        if not live_status.get("running") or _STATE.get("sock") is None:
            return {
                "ok": True,
                "running": False,
                "live_status": live_status,
                "status_res": None,
                "hm_res": None,
                "timeline_res": None,
            }
        status_res = send_vuart_command("status", timeout_s=timeout_s)
        hm_res = send_vuart_command("hm", timeout_s=timeout_s)
        timeline_res = get_live_timeline(timeout_s=timeout_s)
        return {
            "ok": True,
            "running": True,
            "live_status": live_status,
            "status_res": status_res,
            "hm_res": hm_res,
            "timeline_res": timeline_res,
        }


def deploy_elf_to_live_qemu(
    slot_id: int = 0,
    app_name: str = "live_app",
    run_seconds: float = 0.25,
    prebuilt_sig_meta: dict[str, Any] | None = None,
) -> dict[str, Any]:
    """Upload real compiled ELF64 via IVSHMEM mailbox, enforce OPERATIONAL gate, run in Ring 3 PML4, scrub."""
    with _LOCK:
        if not _is_running_unlocked() or not _STATE.get("shm_path"):
            raise RuntimeError("QEMU live is not running")
        shm_path = str(_STATE["shm_path"])

    def _run_with_sig(sig_meta: dict[str, Any]) -> dict[str, Any]:
        elf_bytes = pathlib.Path(sig_meta["elf_path"]).read_bytes()
        tag_u64 = int(sig_meta["integrity_tag_u64"])
        _write_elf_mailbox(shm_path, slot_id=slot_id, elf_bytes=elf_bytes, integrity_tag_u64=tag_u64)

        op_deny = send_vuart_command(f"app install {slot_id}")
        mode_maint = send_vuart_command("mode maint")
        inst = send_vuart_command(f"app install {slot_id}")
        start = send_vuart_command(f"app start {slot_id}")
        time.sleep(max(0.1, float(run_seconds)))
        status_live = send_vuart_command("status")
        hm_live = send_vuart_command("hm")
        tl_res = get_live_timeline()
        stop = send_vuart_command(f"app stop {slot_id}")
        uninst = send_vuart_command(f"app uninstall {slot_id}")
        mode_op = send_vuart_command("mode op")

        m = status_live.get("metrics") or {}
        slots_live = status_live.get("slots") or []
        target_slot = next((s for s in slots_live if s.get("id") == int(slot_id)), None)
        if target_slot is not None:
            target_steps = int(target_slot.get("steps", 0))
            target_faults = int(target_slot.get("faults", 0))
            target_faulted = int(target_slot.get("faulted", 0))
        elif int(slot_id) == 0:
            target_steps = int(m.get("slot0_steps", 0))
            target_faults = int(m.get("slot0_faults", 0))
            target_faulted = 0
        else:
            target_steps = 0
            target_faults = 0
            target_faulted = 0

        passed = (
            "denied in OPERATIONAL" in op_deny["output"]
            and "MAINTENANCE" in mode_maint["output"]
            and "slot_pml4_loaded=OK" in inst["output"]
            and target_steps >= 1
            and target_faults == 0
            and target_faulted == 0
            and "slot_hw_scrubbed=OK" in uninst["output"]
            and "OPERATIONAL" in mode_op["output"]
        )
        return {
            "ok": True,
            "passed": passed,
            "slot_id": slot_id,
            "signed_image": sig_meta,
            "live_metrics": m,
            "slot_metrics": target_slot or {},
            "slots": slots_live,
            "hm_output": hm_live["output"],
            "timeline": tl_res["entries"],
            "steps": {
                "op_deny": op_deny["output"],
                "mode_maint": mode_maint["output"],
                "install": inst["output"],
                "start": start["output"],
                "status_live": status_live["output"],
                "hm_live": hm_live["output"],
                "trace_timeline": tl_res["raw"],
                "stop": stop["output"],
                "uninstall": uninst["output"],
                "mode_op": mode_op["output"],
            },
        }

    if prebuilt_sig_meta is not None:
        return _run_with_sig(prebuilt_sig_meta)

    with tempfile.TemporaryDirectory(prefix="jana_live_elf_") as tmpdir:
        tmp = pathlib.Path(tmpdir)
        sig_meta = deploy_flow.build_and_sign_slot_elf64(slot_id=slot_id, out_dir=tmp, app_name=app_name)
        return _run_with_sig(sig_meta)


def _rsp_packet(payload: str) -> bytes:
    cksum = sum(payload.encode("ascii")) & 0xFF
    return f"${payload}#{cksum:02x}".encode("ascii")


def _rsp_recv_packet(sock: socket.socket, timeout_s: float = 5.0) -> str:
    deadline = time.monotonic() + timeout_s
    buf = ""
    while time.monotonic() < deadline:
        chunk = sock.recv(4096)
        if not chunk:
            break
        buf += chunk.decode("ascii", errors="replace")
        start = buf.find("$")
        if start >= 0:
            end = buf.find("#", start)
            if end >= 0 and len(buf) >= end + 3:
                return buf[start : end + 3]
    return buf


def upload_elf_to_mailbox(slot_id: int, elf_path: str | pathlib.Path, integrity_tag_u64: int) -> dict[str, Any]:
    with _LOCK:
        if not _is_running_unlocked() or not _STATE.get("shm_path"):
            raise RuntimeError("QEMU live is not running")
        shm_path = str(_STATE["shm_path"])
    elf_bytes = pathlib.Path(elf_path).read_bytes()
    _write_elf_mailbox(shm_path, slot_id=slot_id, elf_bytes=elf_bytes, integrity_tag_u64=integrity_tag_u64)
    return {"ok": True, "slot_id": int(slot_id), "elf_size": len(elf_bytes), "integrity_tag_u64": int(integrity_tag_u64)}


def upload_raw_bytes_to_mailbox(slot_id: int, raw_bytes: bytes, integrity_tag_u64: int) -> dict[str, Any]:
    with _LOCK:
        if not _is_running_unlocked() or not _STATE.get("shm_path"):
            raise RuntimeError("QEMU live is not running")
        shm_path = str(_STATE["shm_path"])
    _write_elf_mailbox(shm_path, slot_id=slot_id, elf_bytes=raw_bytes, integrity_tag_u64=integrity_tag_u64)
    return {"ok": True, "slot_id": int(slot_id), "elf_size": len(raw_bytes), "integrity_tag_u64": int(integrity_tag_u64)}


def _parse_x86_64_gdb_regs(pkt: str) -> dict[str, str]:
    body = pkt
    if body.startswith("$"):
        body = body[1:]
    hash_idx = body.find("#")
    if hash_idx >= 0:
        body = body[:hash_idx]
    body = body.strip()
    regs: dict[str, str] = {}
    names_64 = [
        "rax", "rbx", "rcx", "rdx", "rsi", "rdi", "rbp", "rsp",
        "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15", "rip",
    ]
    off = 0
    for name in names_64:
        chunk = body[off : off + 16]
        if len(chunk) < 16 or not re.fullmatch(r"[0-9a-fA-F]{16}", chunk):
            break
        val = struct.unpack("<Q", bytes.fromhex(chunk))[0]
        regs[name] = f"0x{val:016x}"
        off += 16
    for name in ("eflags", "cs", "ss"):
        chunk = body[off : off + 8]
        if len(chunk) < 8 or not re.fullmatch(r"[0-9a-fA-F]{8}", chunk):
            break
        val = struct.unpack("<I", bytes.fromhex(chunk))[0]
        regs[name] = f"0x{val:08x}"
        off += 8
    return regs


def read_gdb_live_registers(timeout_s: float = 5.0) -> dict[str, Any]:
    with _LOCK:
        if not _is_running_unlocked() or not _STATE.get("gdb_port"):
            raise RuntimeError("QEMU live is not running")
        gdb_port = int(_STATE["gdb_port"])

    with socket.create_connection(("127.0.0.1", gdb_port), timeout=timeout_s) as s:
        s.settimeout(timeout_s)
        s.sendall(b"+" + _rsp_packet("qSupported:multiprocess+;swbreak+;hwbreak+"))
        qsup = _rsp_recv_packet(s, timeout_s=timeout_s)
        s.sendall(b"+" + _rsp_packet("g"))
        raw_regs = _rsp_recv_packet(s, timeout_s=timeout_s)
        # Immediately resume guest execution so subsequent live vUART/IVSHMEM calls keep running
        s.sendall(b"+" + _rsp_packet("c"))

    regs_map = _parse_x86_64_gdb_regs(raw_regs)
    ok = qsup.startswith("$") and raw_regs.startswith("$") and "rip" in regs_map
    return {
        "ok": ok,
        "gdb_remote": f"127.0.0.1:{gdb_port}",
        "qSupported_reply": qsup[:160],
        "rip": regs_map.get("rip", "0x0"),
        "rsp": regs_map.get("rsp", "0x0"),
        "eflags": regs_map.get("eflags", "0x0"),
        "cs": regs_map.get("cs", "0x0"),
        "ss": regs_map.get("ss", "0x0"),
        "registers_map": regs_map,
        "registers": [{"name": k, "value": v} for k, v in regs_map.items()],
    }


def probe_gdb_stub(timeout_s: float = 5.0) -> dict[str, Any]:
    with _LOCK:
        if not _is_running_unlocked() or not _STATE.get("gdb_port"):
            raise RuntimeError("QEMU live is not running")
        gdb_port = int(_STATE["gdb_port"])

    with socket.create_connection(("127.0.0.1", gdb_port), timeout=timeout_s) as s:
        s.settimeout(timeout_s)
        s.sendall(b"+" + _rsp_packet("qSupported:multiprocess+;swbreak+;hwbreak+"))
        qsup = _rsp_recv_packet(s, timeout_s=timeout_s)
        s.sendall(b"+" + _rsp_packet("g"))
        regs = _rsp_recv_packet(s, timeout_s=timeout_s)
        # Resume guest execution so subsequent live vUART/IVSHMEM calls keep running
        s.sendall(b"+" + _rsp_packet("c"))
        ok = qsup.startswith("$") and regs.startswith("$") and len(regs) > 32
        return {
            "ok": ok,
            "gdb_remote": f"127.0.0.1:{gdb_port}",
            "qSupported_reply": qsup[:160],
            "registers_hex_preview": regs[:96],
        }
