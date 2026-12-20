#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""
JANA Studio — Ring 3 SDK Builder & 1-Click Pipeline (Build -> Check -> Sign -> Live QEMU -> RDTSC Timeline, M9).
@req HLR-POSIX-001, HLR-SHELL-005, HLR-IDE-003, HLR-IDE-004
@llr LLR-SLOT-001, LLR-IDE-007
"""

from __future__ import annotations

import pathlib
import re
import shutil
import subprocess
import sys
import tempfile
import time
from typing import Any

from ide import REPO_ROOT, qemu_live

SCRIPTS_DIR = REPO_ROOT / "scripts"
if str(SCRIPTS_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPTS_DIR))

import jana_app_build  # noqa: E402

EXAMPLE_DESCRIPTIONS = {
    "pid_controller": "Fixed-point Q16.16 PID control loop (zero heap, zero FPU/SSE)",
    "ivshmem_telemetry": "Real-time telemetry producer using CLOCK_MONOTONIC, slot ID & RDTSC",
    "mq_worker": "Static zero-heap message-queue producer/consumer with checksum verification",
    "wcet_jitter_bench": "Deterministic RDTSC WCET (min/max/avg) & preemption jitter benchmark (zero heap/FPU)",
}

FORBIDDEN_HEAP_RE = re.compile(r"\b(malloc|calloc|realloc|free|sbrk|alloca)\s*\(")
SAFE_APP_NAME_RE = re.compile(r"^[A-Za-z0-9_-]{1,48}$")
FAULT_PROBES = {
    "sibling_invasion": "sdk/fault_probes/sibling_invasion.c",
    "wx_write_violation": "sdk/fault_probes/wx_write_violation.c",
}


def list_sdk_examples() -> dict[str, Any]:
    items = []
    for name in jana_app_build.list_examples():
        src = jana_app_build.SDK_EXAMPLES / name / "main.c"
        items.append(
            {
                "name": name,
                "path": str(src.relative_to(REPO_ROOT)).replace("\\", "/"),
                "description": EXAMPLE_DESCRIPTIONS.get(name, "Freestanding Ring 3 sample app"),
            }
        )
    return {
        "ok": True,
        "sdk_root": "sdk/",
        "lib_path": str(jana_app_build.LIBJANA_POSIX.relative_to(REPO_ROOT)).replace("\\", "/"),
        "examples": items,
    }


def _static_check_app(src_path: pathlib.Path) -> dict[str, Any]:
    text = src_path.read_text(encoding="utf-8", errors="ignore")
    heap_hits = FORBIDDEN_HEAP_RE.findall(text)
    cppcheck_ok = None
    cppcheck_output = ""
    if shutil.which("cppcheck"):
        proc = subprocess.run(
            [
                "cppcheck",
                "--std=c11",
                "--enable=warning,style,performance,portability",
                "--error-exitcode=1",
                f"-I{jana_app_build.SDK_INC}",
                str(src_path),
            ],
            cwd=str(REPO_ROOT),
            text=True,
            capture_output=True,
            timeout=30,
        )
        cppcheck_ok = proc.returncode == 0
        cppcheck_output = (proc.stderr or proc.stdout).strip()[:800]
    ok = (len(heap_hits) == 0) and (cppcheck_ok is not False)
    return {
        "ok": ok,
        "heap_violations": heap_hits,
        "cppcheck_ok": cppcheck_ok,
        "cppcheck_output": cppcheck_output,
    }


def build_sdk_app(app_name: str, slot_id: int = 0, run_static_check: bool = True) -> dict[str, Any]:
    src = jana_app_build.SDK_EXAMPLES / app_name / "main.c"
    if not src.exists():
        raise FileNotFoundError(f"Unknown SDK example: {app_name}")
    check = _static_check_app(src) if run_static_check else {"ok": True, "skipped": True}
    sig_meta = jana_app_build.build_and_sign_app(app_name=app_name, slot_id=slot_id)
    return {
        "ok": bool(check["ok"] and sig_meta["slot_fit_ok"]),
        "app_name": app_name,
        "slot_id": slot_id,
        "static_check": check,
        "signed_image": sig_meta,
    }


def run_one_click_pipeline(
    app_name: str = "pid_controller",
    slot_id: int = 0,
    run_seconds: float = 0.3,
    keep_qemu_running: bool = False,
) -> dict[str, Any]:
    build_res = build_sdk_app(app_name=app_name, slot_id=slot_id, run_static_check=True)
    if not build_res["ok"]:
        return {"ok": False, "passed": False, "stage": "build_check", "build": build_res}

    started_here = False
    status_before = qemu_live.get_qemu_live_status()
    if not status_before.get("running"):
        qemu_live.start_qemu_live(smp=2, force_rebuild=False)
        started_here = True

    try:
        deploy_res = qemu_live.deploy_elf_to_live_qemu(
            slot_id=slot_id,
            app_name=app_name,
            run_seconds=run_seconds,
            prebuilt_sig_meta=build_res["signed_image"],
        )
        gdb_res = qemu_live.probe_gdb_stub(timeout_s=5.0)
        passed = bool(build_res["ok"] and deploy_res["passed"] and gdb_res["ok"])
        return {
            "ok": True,
            "passed": passed,
            "app_name": app_name,
            "slot_id": slot_id,
            "build": build_res,
            "deploy": deploy_res,
            "live_metrics": deploy_res["live_metrics"],
            "timeline": deploy_res["timeline"],
            "gdb": gdb_res,
        }
    finally:
        if started_here and not keep_qemu_running:
            qemu_live.stop_qemu_live()


def build_custom_sdk_source(
    app_name: str,
    source_code: str,
    slot_id: int = 0,
    run_static_check: bool = True,
) -> dict[str, Any]:
    clean_name = (app_name or "custom_app").strip()
    if not SAFE_APP_NAME_RE.match(clean_name):
        raise ValueError(f"Invalid app_name: {app_name!r}")
    if not (0 <= int(slot_id) < 4):
        raise ValueError("slot_id must be in 0..3")
    if not source_code or "jana_app_main" not in source_code:
        raise ValueError("Custom source must define int jana_app_main(void)")

    with tempfile.TemporaryDirectory(prefix="jana_custom_sdk_") as tmpdir:
        src_path = pathlib.Path(tmpdir) / f"{clean_name}.c"
        src_path.write_text(source_code, encoding="utf-8")
        check = _static_check_app(src_path) if run_static_check else {"ok": True, "skipped": True}
        if not check["ok"]:
            return {
                "ok": False,
                "app_name": clean_name,
                "slot_id": int(slot_id),
                "static_check": check,
                "signed_image": None,
            }
        sig_meta = jana_app_build.build_and_sign_app(
            app_name=clean_name,
            slot_id=int(slot_id),
            src_path=src_path,
        )
        return {
            "ok": bool(check["ok"] and sig_meta["slot_fit_ok"]),
            "app_name": clean_name,
            "slot_id": int(slot_id),
            "static_check": check,
            "signed_image": sig_meta,
        }


def run_custom_app_in_qemu(
    app_name: str,
    source_code: str,
    slot_id: int = 0,
    run_seconds: float = 0.25,
    keep_qemu_running: bool = False,
) -> dict[str, Any]:
    build_res = build_custom_sdk_source(
        app_name=app_name,
        source_code=source_code,
        slot_id=slot_id,
        run_static_check=True,
    )
    if not build_res["ok"] or build_res["signed_image"] is None:
        return {"ok": False, "passed": False, "stage": "build_check", "build": build_res}

    started_here = False
    status_before = qemu_live.get_qemu_live_status()
    if not status_before.get("running"):
        qemu_live.start_qemu_live(smp=2, force_rebuild=False)
        started_here = True

    try:
        deploy_res = qemu_live.deploy_elf_to_live_qemu(
            slot_id=int(slot_id),
            app_name=build_res["app_name"],
            run_seconds=run_seconds,
            prebuilt_sig_meta=build_res["signed_image"],
        )
        return {
            "ok": True,
            "passed": bool(build_res["ok"] and deploy_res["passed"]),
            "app_name": build_res["app_name"],
            "slot_id": int(slot_id),
            "build": build_res,
            "deploy": deploy_res,
            "live_metrics": deploy_res["live_metrics"],
            "timeline": deploy_res["timeline"],
        }
    finally:
        if started_here and not keep_qemu_running:
            qemu_live.stop_qemu_live()


def _find_slot_entry(slots: list[dict[str, Any]], slot_id: int) -> dict[str, Any]:
    for entry in slots:
        if entry.get("id") == slot_id:
            return entry
    return {}


def run_multi_slot_isolation_proof(
    probe: str = "sibling_invasion",
    keep_qemu_running: bool = False,
) -> dict[str, Any]:
    if probe not in FAULT_PROBES:
        raise ValueError(f"Unknown fault probe: {probe!r}. Expected one of {sorted(FAULT_PROBES)}")
    probe_src = REPO_ROOT / FAULT_PROBES[probe]
    if not probe_src.exists():
        raise FileNotFoundError(f"Fault probe source missing: {probe_src}")

    healthy_sig = jana_app_build.build_and_sign_app(app_name="pid_controller", slot_id=0)
    probe_sig = jana_app_build.build_and_sign_app(app_name=probe, slot_id=1, src_path=probe_src)

    started_here = False
    status_before = qemu_live.get_qemu_live_status()
    if not status_before.get("running"):
        qemu_live.start_qemu_live(smp=2, force_rebuild=False)
        started_here = True

    try:
        mode_maint = qemu_live.send_vuart_command("mode maint")
        qemu_live.upload_elf_to_mailbox(0, healthy_sig["elf_path"], healthy_sig["integrity_tag_u64"])
        inst0 = qemu_live.send_vuart_command("app install 0")
        qemu_live.upload_elf_to_mailbox(1, probe_sig["elf_path"], probe_sig["integrity_tag_u64"])
        inst1 = qemu_live.send_vuart_command("app install 1")

        start0 = qemu_live.send_vuart_command("app start 0")
        start1 = qemu_live.send_vuart_command("app start 1")
        time.sleep(0.25)
        snap1 = qemu_live.send_vuart_command("status")
        time.sleep(0.25)
        snap2 = qemu_live.send_vuart_command("status")
        hm_res = qemu_live.send_vuart_command("hm")
        trace_res = qemu_live.send_vuart_command("trace")

        stop0 = qemu_live.send_vuart_command("app stop 0")
        stop1 = qemu_live.send_vuart_command("app stop 1")
        uninst0 = qemu_live.send_vuart_command("app uninstall 0")
        uninst1 = qemu_live.send_vuart_command("app uninstall 1")
        mode_op = qemu_live.send_vuart_command("mode op")

        s0_snap1 = _find_slot_entry(snap1.get("slots", []), 0)
        s0_snap2 = _find_slot_entry(snap2.get("slots", []), 0)
        s1_snap2 = _find_slot_entry(snap2.get("slots", []), 1)

        slot0_healthy = (
            s0_snap1.get("steps", 0) >= 1
            and s0_snap2.get("steps", 0) > s0_snap1.get("steps", 0)
            and s0_snap2.get("faulted", 1) == 0
            and s0_snap2.get("faults", 1) == 0
            and "p0:s0/f0" in hm_res["output"]
        )
        slot1_contained = (
            s1_snap2.get("faulted") == 1
            and s1_snap2.get("faults") == 1
            and "p1:s2/f1" in hm_res["output"]
            and "f=4" in trace_res["output"]
            and "last_p=1" in trace_res["output"]
        )
        cleanup_ok = (
            "slot_hw_scrubbed=OK" in uninst0["output"]
            and "slot_hw_scrubbed=OK" in uninst1["output"]
            and "OPERATIONAL" in mode_op["output"]
        )
        loaded_ok = (
            "slot_pml4_loaded=OK" in inst0["output"]
            and "slot_pml4_loaded=OK" in inst1["output"]
        )
        passed = bool(loaded_ok and slot0_healthy and slot1_contained and cleanup_ok)

        return {
            "ok": True,
            "passed": passed,
            "probe": probe,
            "healthy_app": "pid_controller",
            "healthy_image": healthy_sig,
            "probe_image": probe_sig,
            "checks": {
                "loaded_ok": loaded_ok,
                "slot0_healthy": slot0_healthy,
                "slot1_contained": slot1_contained,
                "cleanup_ok": cleanup_ok,
            },
            "slot0_snap1": s0_snap1,
            "slot0_snap2": s0_snap2,
            "slot1_snap2": s1_snap2,
            "hm_output": hm_res["output"],
            "trace_output": trace_res["output"],
            "steps": {
                "mode_maint": mode_maint["output"],
                "install0": inst0["output"],
                "install1": inst1["output"],
                "start0": start0["output"],
                "start1": start1["output"],
                "snap1": snap1["output"],
                "snap2": snap2["output"],
                "hm": hm_res["output"],
                "trace": trace_res["output"],
                "stop0": stop0["output"],
                "stop1": stop1["output"],
                "uninstall0": uninst0["output"],
                "uninstall1": uninst1["output"],
                "mode_op": mode_op["output"],
            },
        }
    finally:
        if started_here and not keep_qemu_running:
            qemu_live.stop_qemu_live()
