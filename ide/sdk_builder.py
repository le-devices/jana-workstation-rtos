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
}

FORBIDDEN_HEAP_RE = re.compile(r"\b(malloc|calloc|realloc|free|sbrk|alloca)\s*\(")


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
