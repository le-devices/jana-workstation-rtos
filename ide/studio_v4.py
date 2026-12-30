#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""
JANA Studio v4 — Ring 3 App Wizard, Live RDTSC Jitter SVG Visualizer,
Multi-Slot 0..3 Telemetry Board & Session Report Exporter (Milestone 14).
@req HLR-IDE-001, HLR-IDE-003, HLR-IDE-004, HLR-POSIX-001, HLR-SAFE-005
@llr LLR-IDE-007, LLR-IDE-008, LLR-SLOT-001, LLR-HM-001
"""

from __future__ import annotations

import datetime
import hashlib
import html
import json
import math
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile
import threading
from typing import Any

from ide import CERT_ROOT, REPO_ROOT, qemu_live, sdk_builder

SCRIPTS_DIR = REPO_ROOT / "scripts"
if str(SCRIPTS_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPTS_DIR))

import jana_app_build  # noqa: E402

STUDIO_V4_VERSION = "4.0"
SESSION_REPORT_SCHEMA = "jana-studio-session-report/v1"
MAX_RECENT_RUNS = 16

SAFE_APP_NAME_RE = re.compile(r"^[A-Za-z0-9_-]{1,48}$")
SAFE_HB_TAG_RE = re.compile(r"^[A-Za-z0-9_]{1,4}$")
FORBIDDEN_HEAP_RE = re.compile(r"\b(malloc|calloc|realloc|free|sbrk|alloca)\s*\(")
FORBIDDEN_FPU_RE = re.compile(r"\b(float|double|_Float32|_Float64)\b")

BUILTIN_SDK_EXAMPLES = frozenset({
    "pid_controller",
    "ivshmem_telemetry",
    "mq_worker",
    "wcet_jitter_bench",
})

SLOT_STATE_NAMES = {
    0: "EMPTY",
    1: "INSTALLED",
    2: "RUNNING",
}

HM_STATE_NAMES = {
    0: "HEALTHY",
    1: "RESTARTING",
    2: "STOPPED",
    3: "ISOLATED",
}

HM_HB_NAMES = {
    0: "ONLINE",
    1: "LOST",
    2: "SAFE_DEGRADED",
}

SLOT_COLORS = {
    0: "#38bdf8",
    1: "#4ade80",
    2: "#fbbf24",
    3: "#c084fc",
}

WIZARD_TEMPLATES: dict[str, dict[str, str]] = {
    "periodic_heartbeat": {
        "id": "periodic_heartbeat",
        "title": "Periodic Monotonic Heartbeat",
        "default_tag": "HRTB",
        "description": "Zero-heap periodic loop using CLOCK_MONOTONIC, slot ID & deterministic heartbeat emission",
    },
    "pid_loop": {
        "id": "pid_loop",
        "title": "Fixed-Point Q16.16 PID Controller",
        "default_tag": "PIDW",
        "description": "Integer Q16.16 PID control loop (zero heap, zero FPU/SSE) using libjana-posix",
    },
    "mq_pipeline": {
        "id": "mq_pipeline",
        "title": "Static Message Queue Worker",
        "default_tag": "MQWK",
        "description": "Zero-heap bounded POSIX-style static MQ producer/consumer with checksum verification",
    },
    "wcet_probe": {
        "id": "wcet_probe",
        "title": "RDTSC Cycle-Budget Probe",
        "default_tag": "WCET",
        "description": "Deterministic RDTSC workload profiler tracking min/max/avg cycle deltas",
    },
}

SUPPRESSIONS_FILE = CERT_ROOT / "verification" / "misra" / "cppcheck_suppressions.txt"
MISRA_JSON = CERT_ROOT / "verification" / "misra" / "misra.json"
CLANG_TIDY_CONFIG = REPO_ROOT / ".clang-tidy"

_SESSION_LOCK = threading.Lock()
_RECENT_RUNS: list[dict[str, Any]] = []
_LAST_RUN_TELEMETRY: dict[str, Any] | None = None


def list_wizard_templates() -> dict[str, Any]:
    return {
        "ok": True,
        "studio_version": STUDIO_V4_VERSION,
        "templates": list(WIZARD_TEMPLATES.values()),
    }


def normalize_hb_tag(raw_tag: str | None, fallback: str = "APP0") -> tuple[str, int, str]:
    cand = (raw_tag or "").strip()
    if not cand:
        cleaned = re.sub(r"[^A-Za-z0-9_]", "", fallback.upper())[:4]
        cand = cleaned or "APP0"
    else:
        if not SAFE_HB_TAG_RE.match(cand):
            raise ValueError("hb_tag must be 1..4 ASCII alphanumeric/underscore characters")
        cand = cand.upper()
    padded = cand.ljust(4, "_")[:4]
    raw_bytes = padded.encode("ascii")
    upper32 = int.from_bytes(raw_bytes, byteorder="big", signed=False)
    prefix_u64 = upper32 << 32
    prefix_hex = f"0x{prefix_u64:016X}ULL"
    return cand, prefix_u64, prefix_hex


def _render_template_source(
    app_name: str,
    template: str,
    slot_id: int,
    hb_tag: str,
    prefix_hex: str,
) -> str:
    if template == "periodic_heartbeat":
        return f"""/**
 * @file main.c
 * @brief JANA Studio v4 Ring 3 App ({app_name}) — Periodic Monotonic Heartbeat (Slot {slot_id}).
 * @req HLR-POSIX-001, HLR-SHELL-005, HLR-IDE-004
 * @llr LLR-SLOT-001, LLR-IDE-007
 * SPDX-License-Identifier: Apache-2.0
 */
#include "jana_sdk.h"

#define JANA_WIZ_TAG_PREFIX   {prefix_hex} /* "{hb_tag}" */
#define JANA_WIZ_SLOT_SHIFT   24U
#define JANA_WIZ_SLOT_MASK    0xFFULL
#define JANA_WIZ_SEQ_MASK     0xFFFFFFULL

int jana_app_main(void)
{{
    static uint32_t g_seq = 1U;
    static jana_rt_timespec_t g_ts;
    uint64_t slot_id = jana_sys_get_slot_id();

    for (;;) {{
        int32_t rc = jana_rt_clock_gettime(&g_ts);
        uint64_t mix = (uint64_t)g_seq;
        uint64_t word = 0ULL;

        if (rc == JANA_RT_OK) {{
            mix ^= ((uint64_t)g_ts.tv_nsec & JANA_WIZ_SEQ_MASK);
        }}
        word = JANA_WIZ_TAG_PREFIX
               | ((slot_id & JANA_WIZ_SLOT_MASK) << JANA_WIZ_SLOT_SHIFT)
               | (mix & JANA_WIZ_SEQ_MASK);
        g_seq += 1U;
        (void)jana_sys_heartbeat(word);
        jana_sys_yield();
    }}
}}
"""
    if template == "pid_loop":
        return f"""/**
 * @file main.c
 * @brief JANA Studio v4 Ring 3 App ({app_name}) — Fixed-Point Q16.16 PID Controller (Slot {slot_id}).
 * @req HLR-POSIX-001, HLR-SHELL-005, HLR-IDE-004
 * @llr LLR-SLOT-001, LLR-IDE-007
 * SPDX-License-Identifier: Apache-2.0
 */
#include "jana_sdk.h"

#define JANA_WIZ_TAG_PREFIX   {prefix_hex} /* "{hb_tag}" */
#define JANA_WIZ_SETPOINT     1000
#define JANA_WIZ_KP_Q16       65536
#define JANA_WIZ_KI_Q16       4096
#define JANA_WIZ_KD_Q16       2048
#define JANA_WIZ_OUT_MIN      (-2000)
#define JANA_WIZ_OUT_MAX      2000
#define JANA_WIZ_PLANT_DIV    4
#define JANA_WIZ_PAYLOAD_MASK 0xFFFFFFFFULL

int jana_app_main(void)
{{
    static jana_rt_pid_t g_pid;
    static int32_t g_plant_state = 1;
    int32_t setpoint = JANA_WIZ_SETPOINT;

    jana_rt_pid_init(&g_pid, JANA_WIZ_KP_Q16, JANA_WIZ_KI_Q16, JANA_WIZ_KD_Q16,
                     JANA_WIZ_OUT_MIN, JANA_WIZ_OUT_MAX);
    for (;;) {{
        int32_t ctrl_out = jana_rt_pid_step(&g_pid, setpoint, g_plant_state);
        uint64_t word = JANA_WIZ_TAG_PREFIX
                        | ((uint64_t)(uint32_t)ctrl_out & JANA_WIZ_PAYLOAD_MASK);

        g_plant_state += (ctrl_out / JANA_WIZ_PLANT_DIV);
        (void)jana_sys_heartbeat(word);
        jana_sys_yield();
    }}
}}
"""
    if template == "mq_pipeline":
        return f"""/**
 * @file main.c
 * @brief JANA Studio v4 Ring 3 App ({app_name}) — Static Zero-Heap MQ Pipeline (Slot {slot_id}).
 * @req HLR-POSIX-001, HLR-SHELL-005, HLR-IDE-004
 * @llr LLR-SLOT-001, LLR-IDE-007
 * SPDX-License-Identifier: Apache-2.0
 */
#include "jana_sdk.h"

#define JANA_WIZ_TAG_PREFIX   {prefix_hex} /* "{hb_tag}" */
#define JANA_WIZ_MSG_LEN      4U
#define JANA_WIZ_MSG_PRIO     3U
#define JANA_WIZ_IDX_B3       3U
#define JANA_WIZ_BYTE_MASK    0xFFU
#define JANA_WIZ_SHIFT_B1     8U
#define JANA_WIZ_SHIFT_B2     16U
#define JANA_WIZ_SHIFT_B3     24U
#define JANA_WIZ_CRC_SEED     0x5AU
#define JANA_WIZ_PAYLOAD_MASK 0xFFFFFFFFULL

int jana_app_main(void)
{{
    static jana_rt_mq_t g_mq;
    static uint32_t g_seq = 1U;
    static uint8_t g_tx_buf[JANA_WIZ_MSG_LEN];
    static uint8_t g_rx_buf[JANA_WIZ_MSG_LEN];

    (void)jana_rt_mq_init(&g_mq);
    for (;;) {{
        uint32_t acc = g_seq;
        int32_t rc_send = JANA_RT_EINVAL;

        g_tx_buf[0] = (uint8_t)(g_seq & JANA_WIZ_BYTE_MASK);
        g_tx_buf[1] = (uint8_t)((g_seq >> JANA_WIZ_SHIFT_B1) & JANA_WIZ_BYTE_MASK);
        g_tx_buf[2] = (uint8_t)((g_seq >> JANA_WIZ_SHIFT_B2) & JANA_WIZ_BYTE_MASK);
        g_tx_buf[JANA_WIZ_IDX_B3] = (uint8_t)(g_tx_buf[0] ^ g_tx_buf[1] ^ g_tx_buf[2] ^ JANA_WIZ_CRC_SEED);

        rc_send = jana_rt_mq_send(&g_mq, g_tx_buf, JANA_WIZ_MSG_LEN, JANA_WIZ_MSG_PRIO);
        if (rc_send == JANA_RT_OK) {{
            uint32_t rx_len = 0U;
            uint32_t rx_prio = 0U;
            int32_t rc_recv = jana_rt_mq_receive(&g_mq, g_rx_buf, JANA_WIZ_MSG_LEN, &rx_len, &rx_prio);
            if ((rc_recv == JANA_RT_OK) && (rx_len == JANA_WIZ_MSG_LEN)) {{
                acc = ((uint32_t)g_rx_buf[0])
                      | ((uint32_t)g_rx_buf[1] << JANA_WIZ_SHIFT_B1)
                      | ((uint32_t)g_rx_buf[2] << JANA_WIZ_SHIFT_B2)
                      | ((uint32_t)g_rx_buf[JANA_WIZ_IDX_B3] << JANA_WIZ_SHIFT_B3);
            }}
        }}
        g_seq += 1U;
        (void)jana_sys_heartbeat(JANA_WIZ_TAG_PREFIX | ((uint64_t)acc & JANA_WIZ_PAYLOAD_MASK));
        jana_sys_yield();
    }}
}}
"""
    if template == "wcet_probe":
        return f"""/**
 * @file main.c
 * @brief JANA Studio v4 Ring 3 App ({app_name}) — Deterministic RDTSC Cycle Probe (Slot {slot_id}).
 * @req HLR-POSIX-001, HLR-MC-001, HLR-SHELL-005, HLR-IDE-004
 * @llr LLR-SLOT-001, LLR-IDE-007
 * SPDX-License-Identifier: Apache-2.0
 */
#include "jana_sdk.h"

#define JANA_WIZ_TAG_PREFIX   {prefix_hex} /* "{hb_tag}" */
#define JANA_WIZ_WORK_ITERS   16U
#define JANA_WIZ_FNV_OFFSET   2166136261U
#define JANA_WIZ_FNV_PRIME    16777619U
#define JANA_WIZ_DELTA_MASK   0xFFFFFFFFULL

static uint32_t jana_wiz_workload(uint32_t seed)
{{
    uint32_t acc = JANA_WIZ_FNV_OFFSET ^ seed;
    uint32_t i = 0U;

    for (i = 0U; i < JANA_WIZ_WORK_ITERS; i++) {{
        acc ^= i;
        acc *= JANA_WIZ_FNV_PRIME;
    }}
    return acc;
}}

int jana_app_main(void)
{{
    static uint32_t g_iter = 1U;
    static uint32_t g_last_hash = 1U;
    static uint64_t g_min_cycles = UINT64_MAX;
    static uint64_t g_max_cycles = 0ULL;

    for (;;) {{
        uint64_t t0 = jana_sys_rdtsc();
        uint64_t t1 = 0ULL;
        uint64_t delta = 0ULL;

        g_last_hash = jana_wiz_workload(g_iter ^ g_last_hash);
        t1 = jana_sys_rdtsc();
        delta = (t1 >= t0) ? (t1 - t0) : 0ULL;

        if (delta < g_min_cycles) {{
            g_min_cycles = delta;
        }}
        if (delta > g_max_cycles) {{
            g_max_cycles = delta;
        }}
        g_iter += 1U;
        (void)jana_sys_heartbeat(JANA_WIZ_TAG_PREFIX | (delta & JANA_WIZ_DELTA_MASK));
        jana_sys_yield();
    }}
}}
"""
    raise ValueError(f"Unknown template: {template!r}. Expected one of {sorted(WIZARD_TEMPLATES)}")


def lint_ring3_source(source_code: str, app_name: str = "wizard_app") -> dict[str, Any]:
    """Run strict zero-heap, zero-FPU, cppcheck MISRA C:2012 & clang-tidy checks in an isolated temp dir."""
    if not isinstance(source_code, str) or not source_code.strip():
        raise ValueError("source_code must be a non-empty C11 string")
    clean_name = (app_name or "wizard_app").strip()
    if not SAFE_APP_NAME_RE.match(clean_name):
        raise ValueError(f"Invalid app_name: {app_name!r}")

    heap_hits = FORBIDDEN_HEAP_RE.findall(source_code)
    fpu_hits = FORBIDDEN_FPU_RE.findall(source_code)

    cppcheck_ok: bool | None = None
    cppcheck_misra_enabled = False
    cppcheck_output = ""
    clang_tidy_ok: bool | None = None
    clang_tidy_output = ""

    with tempfile.TemporaryDirectory(prefix="jana_wiz_lint_") as tmpdir:
        tmp = pathlib.Path(tmpdir)
        cc_build_dir = tmp / "cc_build"
        cc_build_dir.mkdir(parents=True, exist_ok=True)
        src_file = tmp / f"{clean_name}.c"
        src_file.write_text(source_code, encoding="utf-8")

        if CLANG_TIDY_CONFIG.exists():
            shutil.copy2(CLANG_TIDY_CONFIG, tmp / ".clang-tidy")

        if shutil.which("cppcheck"):
            cmd = [
                "cppcheck",
                "--enable=all",
                "--check-level=exhaustive",
                "--std=c11",
                "--platform=unix64",
                "--inline-suppr",
                "-D__CPPCHECK__",
                f"--cppcheck-build-dir={cc_build_dir}",
                "--error-exitcode=1",
                f"-I{jana_app_build.SDK_INC}",
            ]
            if SUPPRESSIONS_FILE.exists() and MISRA_JSON.exists():
                cmd.append(f"--suppressions-list={SUPPRESSIONS_FILE}")
                cmd.append(f"--addon={MISRA_JSON}")
                cppcheck_misra_enabled = True
            else:
                cmd.extend(["--suppress=missingIncludeSystem", "--suppress=unusedFunction", "--suppress=unmatchedSuppression"])
            cmd.append(str(src_file))
            p_cc = subprocess.run(cmd, cwd=str(REPO_ROOT), text=True, capture_output=True, timeout=60)
            cppcheck_ok = p_cc.returncode == 0
            cppcheck_output = (p_cc.stderr or p_cc.stdout).strip()[:1600]

        if shutil.which("clang-tidy"):
            p_ct = subprocess.run(
                ["clang-tidy", str(src_file), "--", "-std=c11", f"-I{jana_app_build.SDK_INC}"],
                cwd=str(REPO_ROOT),
                text=True,
                capture_output=True,
                timeout=60,
            )
            clang_tidy_ok = p_ct.returncode == 0
            clang_tidy_output = (p_ct.stdout or p_ct.stderr).strip()[:1600]

    ok = (
        len(heap_hits) == 0
        and len(fpu_hits) == 0
        and (cppcheck_ok is not False)
        and (clang_tidy_ok is not False)
    )
    return {
        "ok": ok,
        "app_name": clean_name,
        "heap_violations": heap_hits,
        "fpu_violations": fpu_hits,
        "cppcheck_ok": cppcheck_ok,
        "cppcheck_misra_enabled": cppcheck_misra_enabled,
        "cppcheck_output": cppcheck_output,
        "clang_tidy_ok": clang_tidy_ok,
        "clang_tidy_output": clang_tidy_output,
    }


def _parse_slot_id(slot_id: Any) -> int:
    if isinstance(slot_id, bool):
        raise ValueError("slot_id must be an integer in 0..3 (boolean rejected)")
    try:
        slot_i = int(slot_id)
    except (TypeError, ValueError) as exc:
        raise ValueError(f"slot_id must be an integer in 0..3 (got {slot_id!r})") from exc
    if not (0 <= slot_i < 4):
        raise ValueError("slot_id must be in 0..3")
    return slot_i


def generate_ring3_app_template(
    app_name: str = "my_rt_app",
    template: str = "periodic_heartbeat",
    slot_id: int = 0,
    hb_tag: str | None = None,
    save_to_disk: bool = False,
    overwrite: bool = False,
    run_lint: bool = False,
) -> dict[str, Any]:
    clean_name = (app_name or "").strip()
    if not SAFE_APP_NAME_RE.match(clean_name):
        raise ValueError(f"Invalid app_name: {app_name!r} (expected [A-Za-z0-9_-]{{1,48}})")
    if template not in WIZARD_TEMPLATES:
        raise ValueError(f"Unknown template: {template!r}. Expected one of {sorted(WIZARD_TEMPLATES)}")
    slot_i = _parse_slot_id(slot_id)

    default_tag = WIZARD_TEMPLATES[template]["default_tag"]
    tag_str, prefix_u64, prefix_hex = normalize_hb_tag(hb_tag, fallback=default_tag)
    source = _render_template_source(
        app_name=clean_name,
        template=template,
        slot_id=slot_i,
        hb_tag=tag_str,
        prefix_hex=prefix_hex,
    )
    virtual_path = f"sdk/examples/{clean_name}/main.c"
    saved_path: str | None = None

    if save_to_disk:
        if clean_name in BUILTIN_SDK_EXAMPLES:
            raise ValueError(f"Refusing to overwrite built-in SDK example: {clean_name}")
        target = (jana_app_build.SDK_EXAMPLES / clean_name / "main.c").resolve()
        sdk_root_res = jana_app_build.SDK_EXAMPLES.resolve()
        if sdk_root_res not in target.parents:
            raise ValueError("Resolved path escaped sdk/examples/")
        if target.exists() and not overwrite:
            raise ValueError(f"File already exists: {virtual_path} (set overwrite=True to replace)")
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(source, encoding="utf-8")
        saved_path = virtual_path

    lint_res = lint_ring3_source(source, app_name=clean_name) if run_lint else None
    return {
        "ok": True if lint_res is None else bool(lint_res["ok"]),
        "app_name": clean_name,
        "template": template,
        "template_title": WIZARD_TEMPLATES[template]["title"],
        "slot_id": slot_i,
        "hb_tag": tag_str,
        "hb_prefix_hex": f"0x{prefix_u64:016x}",
        "virtual_path": virtual_path,
        "saved_to_disk": saved_path is not None,
        "saved_path": saved_path,
        "source_code": source,
        "lint": lint_res,
    }


def _nearest_rank_percentile(ordered: list[int], pct: float) -> int:
    n = len(ordered)
    if n == 0:
        return 0
    idx = min(n - 1, max(0, math.ceil((pct / 100.0) * n) - 1))
    return ordered[idx]


def _stats_from_deltas(deltas: list[int]) -> dict[str, Any]:
    if not deltas:
        return {
            "count": 0,
            "has_samples": False,
            "min_cycles": 0,
            "avg_cycles": 0.0,
            "p50_cycles": 0,
            "p99_cycles": 0,
            "max_cycles": 0,
            "jitter_cycles": 0,
        }
    ordered = sorted(int(d) for d in deltas)
    mn = ordered[0]
    mx = ordered[-1]
    avg = round(sum(ordered) / len(ordered), 2)
    return {
        "count": len(ordered),
        "has_samples": True,
        "min_cycles": mn,
        "avg_cycles": avg,
        "p50_cycles": _nearest_rank_percentile(ordered, 50.0),
        "p99_cycles": _nearest_rank_percentile(ordered, 99.0),
        "max_cycles": mx,
        "jitter_cycles": mx - mn,
    }


def _normalize_rdtsc_entries(entries: list[dict[str, Any]] | None) -> list[dict[str, Any]]:
    normalized: list[dict[str, Any]] = []
    for entry in entries or []:
        if not isinstance(entry, dict):
            continue
        raw_d = entry.get("tsc_delta")
        if raw_d is None or isinstance(raw_d, bool):
            continue
        try:
            delta_val = max(0, int(raw_d))
        except (TypeError, ValueError):
            continue
        raw_slot = entry.get("slot_id", 0)
        if raw_slot is None or isinstance(raw_slot, bool):
            slot_val = 0
        else:
            try:
                slot_val = int(raw_slot)
            except (TypeError, ValueError):
                slot_val = 0
        normalized.append(
            {
                "slot_id": slot_val,
                "tsc_delta": delta_val,
                "steps": entry.get("steps", 0),
                "yields": entry.get("yields", 0),
                "preempts": entry.get("preempts", 0),
                "hb_word": entry.get("hb_word", "0x0"),
            }
        )
    return normalized


def compute_rdtsc_stats(entries: list[dict[str, Any]]) -> dict[str, Any]:
    """Compute min/avg/p50/p99/max/jitter statistics globally and per slot."""
    all_deltas: list[int] = []
    by_slot_deltas: dict[int, list[int]] = {}
    for entry in _normalize_rdtsc_entries(entries):
        val = int(entry["tsc_delta"])
        slot = int(entry["slot_id"])
        all_deltas.append(val)
        by_slot_deltas.setdefault(slot, []).append(val)

    summary = _stats_from_deltas(all_deltas)
    summary["by_slot"] = {str(s): _stats_from_deltas(vals) for s, vals in sorted(by_slot_deltas.items())}
    return summary


def _fmt_cycles(val: float | int) -> str:
    v = float(val)
    av = abs(v)
    if av >= 1e9:
        return f"{v / 1e9:.2f}G"
    if av >= 1e6:
        return f"{v / 1e6:.2f}M"
    if av >= 1e4:
        return f"{v / 1e3:.1f}k"
    if v.is_integer():
        return str(int(v))
    return f"{v:.1f}"


def render_rdtsc_jitter_svg(
    entries: list[dict[str, Any]],
    stats: dict[str, Any] | None = None,
    width: int = 720,
    height: int = 210,
) -> str:
    """Render deterministic self-contained SVG chart of per-quantum RDTSC deltas colored by slot."""
    clean_entries = _normalize_rdtsc_entries(entries)
    st = stats if stats is not None else compute_rdtsc_stats(clean_entries)
    w = max(320, int(width))
    h = max(140, int(height))

    if not clean_entries or not st.get("has_samples"):
        return (
            f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {w} {h}" role="img" '
            f'aria-label="Live RDTSC Jitter Visualizer (empty)">'
            f'<rect x="0" y="0" width="{w}" height="{h}" rx="6" fill="#030711" stroke="#24324a"/>'
            f'<text x="{w // 2}" y="{h // 2 - 4}" fill="#94a3b8" font-family="monospace" font-size="12" '
            f'text-anchor="middle">No RDTSC timeline samples captured yet</text>'
            f'<text x="{w // 2}" y="{h // 2 + 16}" fill="#64748b" font-family="monospace" font-size="10" '
            f'text-anchor="middle">Start QEMU Live or run a Ring 3 app (1-Click / Wizard) to visualize per-quantum cycles</text>'
            f"</svg>"
        )

    pad_l = 64
    pad_r = 76
    pad_t = 30
    pad_b = 34
    chart_w = max(120, w - pad_l - pad_r)
    chart_h = max(60, h - pad_t - pad_b)
    max_val = max(1, int(st["max_cycles"]))
    y_ceil = max(1, int(math.ceil(max_val * 1.12)))

    def y_for(val: float) -> float:
        clamped = max(0.0, min(float(y_ceil), float(val)))
        return pad_t + chart_h - (clamped / float(y_ceil)) * chart_h

    parts: list[str] = [
        f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {w} {h}" role="img" '
        f'aria-label="Live RDTSC Jitter SVG Visualizer">',
        f'<rect x="0" y="0" width="{w}" height="{h}" rx="6" fill="#030711" stroke="#24324a"/>',
    ]

    # Top slot color legend + summary header
    lx = 12
    for sid in range(4):
        col = SLOT_COLORS[sid]
        parts.append(f'<rect x="{lx}" y="9" width="9" height="9" rx="2" fill="{col}"/>')
        parts.append(
            f'<text x="{lx + 13}" y="17" fill="#cbd5e1" font-family="monospace" font-size="10">S{sid}</text>'
        )
        lx += 36
    hdr_summary = (
        f"n={st['count']} | min={_fmt_cycles(st['min_cycles'])} | avg={_fmt_cycles(st['avg_cycles'])} | "
        f"p50={_fmt_cycles(st['p50_cycles'])} | p99={_fmt_cycles(st['p99_cycles'])} | "
        f"max={_fmt_cycles(st['max_cycles'])} | jitter={_fmt_cycles(st['jitter_cycles'])} cyc"
    )
    parts.append(
        f'<text x="{w - 10}" y="17" fill="#bae6fd" font-family="monospace" font-size="10" text-anchor="end">'
        f"{html.escape(hdr_summary)}</text>"
    )

    # Horizontal gridlines & Y ticks
    for frac in (0.0, 0.5, 1.0):
        gv = int(round(y_ceil * frac))
        gy = y_for(gv)
        parts.append(
            f'<line x1="{pad_l}" y1="{gy:.1f}" x2="{pad_l + chart_w}" y2="{gy:.1f}" '
            f'stroke="#1e293b" stroke-width="1"/>'
        )
        parts.append(
            f'<text x="{pad_l - 6}" y="{gy + 3:.1f}" fill="#94a3b8" font-family="monospace" '
            f'font-size="9" text-anchor="end">{html.escape(_fmt_cycles(gv))}</text>'
        )

    # Axes
    parts.append(
        f'<line x1="{pad_l}" y1="{pad_t}" x2="{pad_l}" y2="{pad_t + chart_h}" stroke="#475569" stroke-width="1"/>'
    )
    parts.append(
        f'<line x1="{pad_l}" y1="{pad_t + chart_h}" x2="{pad_l + chart_w}" y2="{pad_t + chart_h}" '
        f'stroke="#475569" stroke-width="1"/>'
    )

    # Quantum bars colored by slot
    n = len(clean_entries)
    axis_y = float(pad_t + chart_h)
    step_x = chart_w / float(n)
    if step_x >= 1.0:
        bar_w = min(step_x, max(1.0, min(36.0, step_x * 0.72)))
    else:
        bar_w = max(0.5, step_x * 0.85)
    for i, entry in enumerate(clean_entries):
        slot_id = int(entry["slot_id"])
        delta = int(entry["tsc_delta"])
        col = SLOT_COLORS.get(slot_id, "#38bdf8")
        bx = pad_l + i * step_x + (step_x - bar_w) / 2.0
        raw_by = y_for(delta)
        bh = min(float(chart_h), max(2.0, axis_y - raw_by))
        by = axis_y - bh
        tip = (
            f"Q#{i + 1} | Slot {slot_id} | tsc_delta={delta} cycles | "
            f"steps={entry.get('steps', 0)} yields={entry.get('yields', 0)} "
            f"preempts={entry.get('preempts', 0)} hb={entry.get('hb_word', '0x0')}"
        )
        parts.append(
            f'<rect class="rdtsc-bar" data-slot="{slot_id}" x="{bx:.2f}" y="{by:.2f}" '
            f'width="{bar_w:.2f}" height="{bh:.2f}" rx="2" fill="{col}" fill-opacity="0.88">'
            f"<title>{html.escape(tip)}</title></rect>"
        )
        if n <= 20 or (i % max(1, n // 16) == 0):
            parts.append(
                f'<text x="{bx + bar_w / 2.0:.1f}" y="{pad_t + chart_h + 13}" fill="#94a3b8" '
                f'font-family="monospace" font-size="9" text-anchor="middle">Q{i + 1}</text>'
            )

    # Dashed p50 and p99 reference lines
    p50_y = y_for(st["p50_cycles"])
    p99_y = y_for(st["p99_cycles"])
    parts.append(
        f'<line x1="{pad_l}" y1="{p50_y:.1f}" x2="{pad_l + chart_w}" y2="{p50_y:.1f}" '
        f'stroke="#2dd4bf" stroke-width="1.2" stroke-dasharray="4,3"/>'
    )
    parts.append(
        f'<text x="{pad_l + chart_w + 5}" y="{p50_y + 3:.1f}" fill="#2dd4bf" font-family="monospace" '
        f'font-size="9">p50 {_fmt_cycles(st["p50_cycles"])}</text>'
    )

    p99_lbl_y = p99_y - 3 if abs(p99_y - p50_y) < 11 else p99_y + 3
    parts.append(
        f'<line x1="{pad_l}" y1="{p99_y:.1f}" x2="{pad_l + chart_w}" y2="{p99_y:.1f}" '
        f'stroke="#fb7185" stroke-width="1.2" stroke-dasharray="4,2"/>'
    )
    parts.append(
        f'<text x="{pad_l + chart_w + 5}" y="{p99_lbl_y:.1f}" fill="#fb7185" font-family="monospace" '
        f'font-size="9">p99 {_fmt_cycles(st["p99_cycles"])}</text>'
    )

    parts.append(
        f'<text x="{pad_l + chart_w / 2.0:.1f}" y="{h - 5}" fill="#64748b" font-family="monospace" '
        f'font-size="9" text-anchor="middle">Ring 3 Quantum Samples (RDTSC cycles per quantum)</text>'
    )
    parts.append("</svg>")
    return "".join(parts)


def parse_hm_output(text: str) -> dict[str, Any]:
    """Parse Ring 3 shell `hm` output: `hm: safe=0 hb=0 p0:s0/f0 p1:s0/f0 ...`."""
    safe_mode = False
    hb_state = 0
    m_hdr = re.search(r"hm:\s+safe=(\d+)\s+hb=(\d+)", text or "")
    if m_hdr:
        safe_mode = int(m_hdr.group(1)) != 0
        hb_state = int(m_hdr.group(2))

    parts_map: dict[int, dict[str, Any]] = {}
    for m in re.finditer(r"p(\d+):s(\d+)/f(\d+)", text or ""):
        pid = int(m.group(1))
        st = int(m.group(2))
        faults = int(m.group(3))
        parts_map[pid] = {
            "partition_id": pid,
            "state": st,
            "state_name": HM_STATE_NAMES.get(st, f"STATE_{st}"),
            "faults": faults,
        }

    return {
        "safe_mode": safe_mode,
        "hb_state": hb_state,
        "hb_state_name": HM_HB_NAMES.get(hb_state, f"HB_{hb_state}"),
        "partitions": parts_map,
        "raw": (text or "").strip(),
    }


def decode_hb_ascii(hb_hex: str) -> str:
    """Decode printable ASCII tag from upper 32 bits of 64-bit heartbeat word."""
    raw = (hb_hex or "").strip().lower()
    if not raw.startswith("0x"):
        return ""
    try:
        val = int(raw, 16)
    except ValueError:
        return ""
    if val == 0:
        return ""
    top_bytes = ((val >> 32) & 0xFFFFFFFF).to_bytes(4, byteorder="big")
    chars: list[str] = []
    for b in top_bytes:
        if b == 0:
            continue
        if 32 <= b <= 126:
            ch = chr(b)
            if ch.isalnum() or ch in "_-":
                chars.append(ch)
        else:
            break
    tag = "".join(chars).rstrip("_")
    return tag if len(tag) >= 2 else ""


def build_telemetry_snapshot(
    running: bool,
    status_res: dict[str, Any] | None = None,
    hm_res: dict[str, Any] | None = None,
    timeline_res: dict[str, Any] | None = None,
    live_status: dict[str, Any] | None = None,
) -> dict[str, Any]:
    """Build normalized Multi-Slot 0..3 Telemetry Board + RDTSC Jitter SVG snapshot."""
    hm_raw = (hm_res or {}).get("output", "") if isinstance(hm_res, dict) else ""
    hm_parsed = parse_hm_output(hm_raw)

    raw_slots = (status_res or {}).get("slots", []) if isinstance(status_res, dict) else []
    by_id: dict[int, dict[str, Any]] = {int(s["id"]): s for s in raw_slots if "id" in s}

    slots_board: list[dict[str, Any]] = []
    for sid in range(4):
        s_raw = by_id.get(sid, {})
        state_num = int(s_raw.get("state", 0))
        faulted_flag = bool(int(s_raw.get("faulted", 0)))
        exited_flag = bool(int(s_raw.get("exited", 0)))
        steps = int(s_raw.get("steps", 0))
        yields = int(s_raw.get("yields", 0))
        preempts = int(s_raw.get("preempts", 0))
        faults = int(s_raw.get("faults", 0))
        hb_word = str(s_raw.get("hb", "0x0000000000000000"))

        hm_part = hm_parsed["partitions"].get(
            sid,
            {"partition_id": sid, "state": 0, "state_name": "HEALTHY" if running else "OFFLINE", "faults": 0},
        )
        slots_board.append(
            {
                "slot_id": sid,
                "color": SLOT_COLORS[sid],
                "state": state_num,
                "state_name": SLOT_STATE_NAMES.get(state_num, f"STATE_{state_num}"),
                "steps": steps,
                "yields": yields,
                "preempts": preempts,
                "faults": faults,
                "faulted": faulted_flag,
                "exited": exited_flag,
                "hb": hb_word,
                "hb_tag": decode_hb_ascii(hb_word),
                "hm_state": int(hm_part["state"]),
                "hm_state_name": str(hm_part["state_name"]),
                "hm_faults": int(hm_part["faults"]),
                "active": bool(state_num != 0 or steps > 0 or faulted_flag),
            }
        )

    entries = (timeline_res or {}).get("entries", []) if isinstance(timeline_res, dict) else []
    rdtsc_stats = compute_rdtsc_stats(entries)
    rdtsc_svg = render_rdtsc_jitter_svg(entries, stats=rdtsc_stats)

    st_summary = live_status or {}
    qemu_running = bool(st_summary["running"]) if "running" in st_summary else bool(running)
    qemu_info = {
        "running": qemu_running,
        "pid": st_summary.get("pid"),
        "smp": st_summary.get("smp"),
        "vuart_port": st_summary.get("vuart_port"),
        "gdb_remote": st_summary.get("gdb_remote"),
        "shm_path": st_summary.get("shm_path"),
        "selftest_pass": bool(st_summary.get("selftest_pass", False)),
        "smp_ap_live": bool(st_summary.get("smp_ap_live", False)),
        "ivshmem_bar2_ok": bool(st_summary.get("ivshmem_bar2_ok", False)),
    }

    return {
        "ok": True,
        "running": bool(running),
        "captured_at_utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
        "qemu": qemu_info,
        "live_metrics": (status_res or {}).get("metrics", {}) if isinstance(status_res, dict) else {},
        "slots": slots_board,
        "hm": {
            "safe_mode": hm_parsed["safe_mode"],
            "hb_state": hm_parsed["hb_state"],
            "hb_state_name": hm_parsed["hb_state_name"] if running else "OFFLINE",
            "partitions": [hm_parsed["partitions"][k] for k in sorted(hm_parsed["partitions"])],
            "raw": hm_parsed["raw"],
        },
        "timeline": entries,
        "rdtsc_stats": rdtsc_stats,
        "rdtsc_svg": rdtsc_svg,
    }


def get_live_telemetry_board(timeout_s: float = 5.0) -> dict[str, Any]:
    """Query live QEMU atomically and return Multi-Slot 0..3 Telemetry Board + RDTSC Jitter SVG."""
    bundle = qemu_live.capture_live_vuart_bundle(timeout_s=timeout_s)
    return build_telemetry_snapshot(
        running=bool(bundle.get("running", False)),
        status_res=bundle.get("status_res"),
        hm_res=bundle.get("hm_res"),
        timeline_res=bundle.get("timeline_res"),
        live_status=bundle.get("live_status"),
    )


def record_session_run(
    kind: str,
    app_name: str,
    slot_id: int,
    passed: bool,
    telemetry_snapshot: dict[str, Any] | None = None,
    extra: dict[str, Any] | None = None,
) -> None:
    global _LAST_RUN_TELEMETRY
    entry: dict[str, Any] = {
        "timestamp_utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
        "kind": kind,
        "app_name": app_name,
        "slot_id": int(slot_id),
        "passed": bool(passed),
    }
    if extra:
        entry.update(extra)
    with _SESSION_LOCK:
        _RECENT_RUNS.append(entry)
        if len(_RECENT_RUNS) > MAX_RECENT_RUNS:
            del _RECENT_RUNS[:-MAX_RECENT_RUNS]
        if telemetry_snapshot is not None:
            _LAST_RUN_TELEMETRY = telemetry_snapshot


def run_wizard_app_in_qemu(
    app_name: str = "my_rt_app",
    template: str = "periodic_heartbeat",
    slot_id: int = 0,
    hb_tag: str | None = None,
    source_code: str | None = None,
    run_seconds: float = 0.3,
    keep_qemu_running: bool = True,
    run_lint: bool = True,
) -> dict[str, Any]:
    """Generate (or take edited) Ring 3 app without touching sdk/examples/ on disk, lint, sign & run in live QEMU."""
    gen_meta: dict[str, Any] | None = None
    if source_code is None or not str(source_code).strip():
        gen_meta = generate_ring3_app_template(
            app_name=app_name,
            template=template,
            slot_id=slot_id,
            hb_tag=hb_tag,
            save_to_disk=False,
            run_lint=False,
        )
        effective_src = gen_meta["source_code"]
        effective_name = gen_meta["app_name"]
        effective_slot = gen_meta["slot_id"]
    else:
        effective_name = (app_name or "wizard_app").strip()
        if not SAFE_APP_NAME_RE.match(effective_name):
            raise ValueError(f"Invalid app_name: {app_name!r}")
        effective_slot = _parse_slot_id(slot_id)
        effective_src = str(source_code)

    lint_res = lint_ring3_source(effective_src, app_name=effective_name) if run_lint else {"ok": True, "skipped": True}
    if not lint_res["ok"]:
        return {
            "ok": False,
            "passed": False,
            "stage": "lint",
            "app_name": effective_name,
            "slot_id": effective_slot,
            "saved_to_disk": False,
            "lint": lint_res,
            "generated": gen_meta,
        }

    clamped_seconds = min(5.0, max(0.1, float(run_seconds)))
    run_res = sdk_builder.run_custom_app_in_qemu(
        app_name=effective_name,
        source_code=effective_src,
        slot_id=effective_slot,
        run_seconds=clamped_seconds,
        keep_qemu_running=keep_qemu_running,
    )
    if not run_res.get("ok"):
        record_session_run(
            kind="wizard_1click",
            app_name=effective_name,
            slot_id=effective_slot,
            passed=False,
            telemetry_snapshot=None,
            extra={
                "template": template,
                "stage": run_res.get("stage", "build_check"),
                "rdtsc_samples": 0,
                "rdtsc_jitter_cycles": 0,
            },
        )
        return {
            "ok": False,
            "passed": False,
            "stage": run_res.get("stage", "build_check"),
            "app_name": effective_name,
            "template": template,
            "slot_id": effective_slot,
            "saved_to_disk": False,
            "generated": gen_meta,
            "lint": lint_res,
            "build": run_res.get("build"),
            "deploy": None,
            "telemetry": None,
        }

    deploy = run_res.get("deploy") or {}
    tl_entries = run_res.get("timeline") or []
    snap = build_telemetry_snapshot(
        running=True,
        status_res={
            "metrics": deploy.get("live_metrics") or {},
            "slots": deploy.get("slots") or [],
            "output": (deploy.get("steps") or {}).get("status_live", ""),
        },
        hm_res={"output": deploy.get("hm_output", "")},
        timeline_res={"entries": tl_entries},
        live_status=qemu_live.get_qemu_live_status(),
    )
    passed = bool(run_res.get("passed", False) and lint_res["ok"])
    record_session_run(
        kind="wizard_1click",
        app_name=effective_name,
        slot_id=effective_slot,
        passed=passed,
        telemetry_snapshot=snap,
        extra={
            "template": template,
            "rdtsc_samples": snap["rdtsc_stats"]["count"],
            "rdtsc_jitter_cycles": snap["rdtsc_stats"]["jitter_cycles"],
        },
    )
    return {
        "ok": bool(run_res.get("ok", False)),
        "passed": passed,
        "app_name": effective_name,
        "template": template,
        "slot_id": effective_slot,
        "saved_to_disk": False,
        "generated": gen_meta,
        "lint": lint_res,
        "build": run_res.get("build"),
        "deploy": deploy,
        "live_metrics": run_res.get("live_metrics"),
        "slot_metrics": deploy.get("slot_metrics", {}),
        "timeline": tl_entries,
        "rdtsc_stats": snap["rdtsc_stats"],
        "rdtsc_svg": snap["rdtsc_svg"],
        "telemetry": snap,
    }


def _compute_report_sha256(payload: dict[str, Any]) -> str:
    body = {k: v for k, v in payload.items() if k != "report_sha256"}
    canonical = json.dumps(body, sort_keys=True, separators=(",", ":")).encode("utf-8")
    return hashlib.sha256(canonical).hexdigest()


def build_session_report(
    session_note: str = "",
    include_svg: bool = False,
) -> dict[str, Any]:
    """Export deterministic JSON Session Report covering QEMU live, Multi-Slot 0..3, HM, RDTSC & wizard runs."""
    live_snap = get_live_telemetry_board()
    with _SESSION_LOCK:
        recent = list(_RECENT_RUNS)
        last_run_snap = _LAST_RUN_TELEMETRY

    # If live QEMU currently has no samples (e.g. stopped or post-scrub) but a recent run captured telemetry,
    # include both live_telemetry and last_run_telemetry cleanly.
    effective_rdtsc_stats = live_snap["rdtsc_stats"]
    effective_timeline = live_snap["timeline"]
    if not effective_rdtsc_stats.get("has_samples") and last_run_snap is not None:
        effective_rdtsc_stats = last_run_snap["rdtsc_stats"]
        effective_timeline = last_run_snap["timeline"]

    report: dict[str, Any] = {
        "ok": True,
        "schema": SESSION_REPORT_SCHEMA,
        "studio_version": STUDIO_V4_VERSION,
        "product": "JANA RTOS Workstation",
        "generated_at_utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
        "session_note": str(session_note or "")[:256],
        "qemu_live": live_snap["qemu"],
        "telemetry": {
            "running": live_snap["running"],
            "captured_at_utc": live_snap["captured_at_utc"],
            "live_metrics": live_snap["live_metrics"],
            "slots": live_snap["slots"],
            "hm": live_snap["hm"],
        },
        "rdtsc": {
            "stats": effective_rdtsc_stats,
            "entries": effective_timeline,
        },
        "last_run_telemetry": (
            {
                "captured_at_utc": last_run_snap["captured_at_utc"],
                "slots": last_run_snap["slots"],
                "hm": last_run_snap["hm"],
                "rdtsc_stats": last_run_snap["rdtsc_stats"],
            }
            if last_run_snap is not None
            else None
        ),
        "recent_runs": recent,
        "wizard_templates": [t["id"] for t in WIZARD_TEMPLATES.values()],
    }
    if include_svg:
        report["rdtsc"]["svg"] = (
            live_snap["rdtsc_svg"]
            if live_snap["rdtsc_stats"].get("has_samples")
            else (last_run_snap["rdtsc_svg"] if last_run_snap is not None else live_snap["rdtsc_svg"])
        )
    report["report_sha256"] = _compute_report_sha256(report)
    return report


def verify_session_report(report: dict[str, Any]) -> bool:
    if not isinstance(report, dict):
        return False
    expected = report.get("report_sha256")
    if not isinstance(expected, str) or len(expected) != 64:
        return False
    return _compute_report_sha256(report) == expected
