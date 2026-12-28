#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""
JANA RTOS Workstation — CAST-32A / AMC 20-193 Linux Service VM Stress & WCET/Jitter HIL Harness (Milestones 12 / 16).
@req HLR-SYS-005, HLR-MC-001, HLR-MC-004, HLR-MC-005, HLR-IPC-002, HLR-IPC-003, HLR-SAFE-005
@llr LLR-IVSHMEM-003, LLR-SMP-001, LLR-SLOT-001, LLR-IDE-008

Runs a 2-phase CAST-32A interference experiment (Phase A: Quiescent Baseline vs.
Phase B: CPU + Memory/LLC + IVSHMEM stress on the Linux Service VM) against:
  - --target qemu-live : Real live SMP QEMU session running Ring 3 wcet_jitter_bench
  - --target acrn-hw   : Physical Intel/ACRN Service VM (/dev/uio0 + optional vUART)

Default IVSHMEM measurement uses zero-fork/exec pure-C batch mode (`jana_linux_peer --mode bench`)
with CLOCK_MONOTONIC_RAW (fallback CLOCK_MONOTONIC), reporting exact p50/p95/p99/max/min/mean/jitter
in nanoseconds and microseconds, Ring 3 RDTSC WCET/jitter, and CAST-32A invariants.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import math
import os
import pathlib
import signal
import socket
import subprocess
import sys
import time
from typing import Any

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from ide import deploy_flow, qemu_live, sdk_builder  # noqa: E402

WCET_PREFIX = 0x5743
WCET_KIND_MAP = {
    1: "exec_min_cycles",
    2: "exec_max_cycles",
    3: "exec_avg_cycles",
    4: "preempt_jitter_cycles",
}


def compute_latency_stats(samples: list[float]) -> dict[str, Any]:
    """Compute deterministic nearest-rank percentile statistics without third-party libs."""
    if not samples:
        return {
            "count": 0,
            "min": 0.0,
            "p50": 0.0,
            "p95": 0.0,
            "p99": 0.0,
            "max": 0.0,
            "mean": 0.0,
            "jitter": 0.0,
        }
    ordered = sorted(float(x) for x in samples)
    n = len(ordered)

    def _pct(p: float) -> float:
        idx = min(n - 1, max(0, math.ceil((p / 100.0) * n) - 1))
        return round(ordered[idx], 3)

    mn = ordered[0]
    mx = ordered[-1]
    mean = sum(ordered) / n
    return {
        "count": n,
        "min": round(mn, 3),
        "p50": _pct(50.0),
        "p95": _pct(95.0),
        "p99": _pct(99.0),
        "max": round(mx, 3),
        "mean": round(mean, 3),
        "jitter": round(mx - mn, 3),
    }


def decode_wcet_heartbeat_word(hb_word: str) -> dict[str, Any] | None:
    """Decode a 64-bit wcet_jitter_bench heartbeat word (0x5743<kind:4b><cycles:44b>)."""
    if not hb_word or not isinstance(hb_word, str):
        return None
    try:
        val = int(hb_word.strip(), 16)
    except ValueError:
        return None
    prefix = (val >> 48) & 0xFFFF
    if prefix != WCET_PREFIX:
        return None
    kind = (val >> 44) & 0xF
    cycles = val & 0x00000FFFFFFFFFFF
    field = WCET_KIND_MAP.get(kind)
    if field is None:
        return None
    return {"kind": kind, "field": field, "cycles": cycles, "raw": hb_word}


def decode_wcet_timeline(entries: list[dict[str, Any]]) -> dict[str, Any]:
    """Extract Ring 3 wcet_jitter_bench RDTSC metrics and kernel quantum tsc_delta stats."""
    metrics: dict[str, int | None] = {
        "exec_min_cycles": None,
        "exec_max_cycles": None,
        "exec_avg_cycles": None,
        "preempt_jitter_cycles": None,
    }
    tsc_deltas: list[float] = []
    decoded_count = 0

    for entry in entries or []:
        td = entry.get("tsc_delta")
        if isinstance(td, (int, float)) and td > 0:
            tsc_deltas.append(float(td))
        dec = decode_wcet_heartbeat_word(str(entry.get("hb_word") or ""))
        if dec is not None:
            metrics[dec["field"]] = int(dec["cycles"])
            decoded_count += 1

    e_min = metrics["exec_min_cycles"]
    e_max = metrics["exec_max_cycles"]
    e_avg = metrics["exec_avg_cycles"]
    p_jit = metrics["preempt_jitter_cycles"]
    valid = (
        e_min is not None
        and e_max is not None
        and e_avg is not None
        and p_jit is not None
        and 0 < e_min <= e_avg <= e_max
        and p_jit >= 0
    )
    return {
        "valid": valid,
        "decoded_frames": decoded_count,
        "exec_min_cycles": e_min,
        "exec_max_cycles": e_max,
        "exec_avg_cycles": e_avg,
        "preempt_jitter_cycles": p_jit,
        "exec_jitter_cycles": (e_max - e_min) if (e_min is not None and e_max is not None) else None,
        "kernel_quantum_tsc_stats": compute_latency_stats(tsc_deltas),
    }


def _parse_cpu_list(cpu_spec: str | None) -> set[int]:
    if not cpu_spec:
        return set()
    out: set[int] = set()
    for part in cpu_spec.split(","):
        p = part.strip()
        if not p:
            continue
        if "-" in p:
            lo_s, hi_s = p.split("-", 1)
            out.update(range(int(lo_s), int(hi_s) + 1))
        else:
            out.add(int(p))
    return out


def _run_stress_worker_loop(mode: str, mem_mb: int, cpus_spec: str | None) -> int:
    """Internal worker process for isolated CPU or memory/LLC stress (FD-safe via subprocess)."""
    stop_flag = False

    def _handle_stop(_sig: int, _frame: Any) -> None:
        nonlocal stop_flag
        stop_flag = True

    signal.signal(signal.SIGTERM, _handle_stop)
    signal.signal(signal.SIGINT, _handle_stop)

    cpu_set = _parse_cpu_list(cpus_spec)
    if cpu_set and hasattr(os, "sched_setaffinity"):
        try:
            avail = os.sched_getaffinity(0)
            target = cpu_set & avail
            if target:
                os.sched_setaffinity(0, target)
        except OSError:
            pass

    if mode == "mem":
        size_bytes = max(1, int(mem_mb)) * 1024 * 1024
        buf = bytearray(size_bytes)
        mv = memoryview(buf)
        step = 64  # x86_64 cache-line stride
        seed = 1
        while not stop_flag:
            # Strided 64B cache-line writes across full buffer to stress LLC & DRAM
            val = seed & 0xFF
            for off in range(0, size_bytes, step * 64):
                if stop_flag:
                    break
                buf[off] = val
                buf[off + 64] = (val + 1) & 0xFF
                buf[off + 128] = (val + 2) & 0xFF
                buf[off + 192] = (val + 3) & 0xFF
            _ = hashlib.sha256(mv[: min(size_bytes, 262144)]).digest()
            seed = (seed + 7) & 0xFF
    else:
        payload = b"JANA_CAST32A_SERVICE_VM_CPU_STRESS" * 256
        acc = 0x9E3779B97F4A7C15
        while not stop_flag:
            digest = hashlib.sha256(payload).digest()
            acc = (acc ^ int.from_bytes(digest[:8], "little")) & 0xFFFFFFFFFFFFFFFF
            payload = digest * 64
    return 0


class StressLoadController:
    """Manages FD-safe CPU and memory/LLC stress subprocesses on the Linux Service VM."""

    def __init__(self, cpu_workers: int, mem_mb: int, stress_cpus: str | None = None) -> None:
        self.cpu_workers = max(0, int(cpu_workers))
        self.mem_mb = max(0, int(mem_mb))
        self.stress_cpus = stress_cpus
        self._procs: list[subprocess.Popen[bytes]] = []

    def start(self) -> None:
        script_path = str(pathlib.Path(__file__).resolve())
        for _ in range(self.cpu_workers):
            cmd = [sys.executable, script_path, "--_stress-worker", "cpu", "--mem-mb", "1"]
            if self.stress_cpus:
                cmd.extend(["--stress-cpus", self.stress_cpus])
            self._procs.append(
                subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, close_fds=True)
            )
        if self.mem_mb > 0:
            cmd = [sys.executable, script_path, "--_stress-worker", "mem", "--mem-mb", str(self.mem_mb)]
            if self.stress_cpus:
                cmd.extend(["--stress-cpus", self.stress_cpus])
            self._procs.append(
                subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, close_fds=True)
            )

    def stop(self) -> None:
        for proc in self._procs:
            if proc.poll() is None:
                proc.terminate()
        for proc in self._procs:
            try:
                proc.wait(timeout=3)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait(timeout=2)
        self._procs.clear()


JANA_BENCH_MAX_SAMPLES = 16384
JANA_BENCH_MAX_POLL_US = 1_000_000
JANA_UIO_MAP_MAX = 16


def _run_peer(peer_bin: str, args: list[str], allow_empty: bool = False) -> dict[str, Any]:
    proc = subprocess.run([peer_bin, *args], cwd=str(REPO_ROOT), text=True, capture_output=True, timeout=15)
    if proc.returncode != 0:
        if allow_empty and proc.stdout.strip().startswith("{"):
            try:
                parsed = json.loads(proc.stdout)
                if isinstance(parsed, dict) and "status" in parsed:
                    return parsed
            except json.JSONDecodeError:
                pass
        raise RuntimeError(f"jana_linux_peer failed (rc={proc.returncode}): {proc.stderr}\n{proc.stdout}")
    return json.loads(proc.stdout)


def _run_peer_bench(
    peer_bin: str,
    dev_path: str,
    samples: int,
    phase_tag: str,
    seq_start: int,
    msg_type: int = 12,
    recv_timeout_s: float = 5.0,
    poll_us: int = 0,
    uio_map: int = 0,
) -> dict[str, Any]:
    """Run a single zero-fork/exec pure-C batch benchmark invocation via jana_linux_peer --mode bench."""
    timeout_ms = max(1, min(600000, int(round(recv_timeout_s * 1000.0))))
    proc_timeout = max(30.0, min(1800.0, (samples * recv_timeout_s) + 15.0))
    cmd = [
        peer_bin,
        "--dev",
        dev_path,
        "--mode",
        "bench",
        "--samples",
        str(samples),
        "--seq",
        str(seq_start),
        "--type",
        str(msg_type),
        "--text",
        phase_tag,
        "--timeout-ms",
        str(timeout_ms),
        "--poll-us",
        str(poll_us),
    ]
    if uio_map > 0:
        cmd.extend(["--uio-map", str(uio_map)])
    proc = subprocess.run(cmd, cwd=str(REPO_ROOT), text=True, capture_output=True, timeout=proc_timeout)
    if proc.returncode == 2:
        raise RuntimeError(f"jana_linux_peer --mode bench invalid arguments (rc=2): {proc.stderr}")
    stdout = proc.stdout.strip()
    if not stdout.startswith("{"):
        raise RuntimeError(f"jana_linux_peer --mode bench failed (rc={proc.returncode}): {proc.stderr}\n{proc.stdout}")
    parsed = json.loads(stdout)
    if not isinstance(parsed, dict) or parsed.get("mode") != "bench":
        raise RuntimeError(f"Unexpected jana_linux_peer --mode bench output: {stdout}")
    return parsed


def _run_ivshmem_phase(
    peer_bin: str,
    dev_path: str,
    samples: int,
    phase_tag: str,
    seq_start: int,
    msg_type: int = 12,
    recv_timeout_s: float = 5.0,
    poll_us: int = 0,
    ivshmem_mode: str = "c-bench",
    uio_map: int = 0,
) -> dict[str, Any]:
    """Execute N IVSHMEM Linux->RTOS->Linux ACK round-trips and record latency stats in ns and us."""
    if int(samples) < 1:
        raise ValueError(f"samples must be >= 1 (got {samples})")
    if int(poll_us) < 0 or int(poll_us) > JANA_BENCH_MAX_POLL_US:
        raise ValueError(f"poll_us must be 0..{JANA_BENCH_MAX_POLL_US} (got {poll_us})")
    if int(uio_map) < 0 or int(uio_map) > JANA_UIO_MAP_MAX:
        raise ValueError(f"uio_map must be 0..{JANA_UIO_MAP_MAX} (got {uio_map})")
    if float(recv_timeout_s) <= 0.0:
        raise ValueError(f"recv_timeout_s must be > 0 (got {recv_timeout_s})")
    if ivshmem_mode not in ("c-bench", "legacy-fork"):
        raise ValueError(f"Unsupported ivshmem_mode: {ivshmem_mode!r}")
    samples = int(samples)
    poll_us = int(poll_us)
    uio_map = int(uio_map)

    if ivshmem_mode == "c-bench":
        if samples > JANA_BENCH_MAX_SAMPLES:
            raise ValueError(f"samples must be <= {JANA_BENCH_MAX_SAMPLES} in c-bench mode (got {samples})")
        res = _run_peer_bench(
            peer_bin=peer_bin,
            dev_path=dev_path,
            samples=samples,
            phase_tag=phase_tag,
            seq_start=seq_start,
            msg_type=msg_type,
            recv_timeout_s=recv_timeout_s,
            poll_us=poll_us,
            uio_map=uio_map,
        )
        first_err = str(res.get("first_error") or "")
        return {
            "phase": phase_tag,
            "measurement_mode": "c-bench",
            "zero_fork_exec": bool(res.get("zero_fork_exec", True)),
            "clock": str(res.get("clock") or "CLOCK_MONOTONIC_RAW"),
            "poll_us": int(res.get("poll_us", poll_us)),
            "uio_map": uio_map,
            "samples_requested": int(res.get("samples_requested", samples)),
            "samples_succeeded": int(res.get("samples_succeeded", 0)),
            "drained_stale": int(res.get("drained_stale", 0)),
            "errors": int(res.get("errors", 0)),
            "timeouts": int(res.get("timeouts", 0)),
            "aborted_early": bool(res.get("aborted_early", False)),
            "error_details": [first_err] if first_err else [],
            "rtos_hb_before": int(res.get("rtos_hb_before", 0)),
            "rtos_hb_after": int(res.get("rtos_hb_after", 0)),
            "rtos_hb_advanced": bool(res.get("rtos_hb_advanced", False)),
            "latency_ns": res.get("latency_ns", compute_latency_stats([])),
            "latency_us": res.get("latency_us", compute_latency_stats([])),
        }

    latencies_ns: list[float] = []
    latencies_us: list[float] = []
    errors = 0
    timeouts = 0
    error_details: list[str] = []
    map_args = ["--uio-map", str(uio_map)] if uio_map > 0 else []

    st_before = _run_peer(peer_bin, ["--dev", dev_path, *map_args, "--mode", "status"])
    _run_peer(peer_bin, ["--dev", dev_path, *map_args, "--mode", "handshake"])

    # Drain any stale unread RTOS->Linux frames left from previous sessions so seqs stay aligned
    drained_stale = 0
    for _ in range(64):
        stale = _run_peer(peer_bin, ["--dev", dev_path, *map_args, "--mode", "recv-linux"], allow_empty=True)
        if stale.get("status") != 0:
            break
        drained_stale += 1

    for idx in range(samples):
        seq = seq_start + idx
        payload = f"{phase_tag}_{idx:03d}"
        expected = f"ACK:{payload}"[:32]
        t0 = time.perf_counter_ns()
        _run_peer(
            peer_bin,
            [
                "--dev",
                dev_path,
                *map_args,
                "--mode",
                "send-linux",
                "--seq",
                str(seq),
                "--type",
                str(msg_type),
                "--text",
                payload,
            ],
        )
        deadline = time.monotonic() + recv_timeout_s
        recv: dict[str, Any] = {"status": -1}
        while time.monotonic() < deadline:
            cand = _run_peer(peer_bin, ["--dev", dev_path, *map_args, "--mode", "recv-linux"], allow_empty=True)
            if cand.get("status") == 0:
                if cand.get("seq") == seq:
                    recv = cand
                    break
                drained_stale += 1
                recv = cand
                continue
            time.sleep(0.01)
        t1 = time.perf_counter_ns()
        lat_ns = float(max(0, t1 - t0))
        lat_us = lat_ns / 1000.0

        ok_msg = (
            recv.get("status") == 0
            and recv.get("seq") == seq
            and recv.get("msg_type") == msg_type
            and recv.get("text") == expected
        )
        if ok_msg:
            latencies_ns.append(lat_ns)
            latencies_us.append(lat_us)
        else:
            errors += 1
            if recv.get("status") == -1:
                timeouts += 1
            error_details.append(f"seq={seq} expected={expected!r} got={recv!r}")

    st_after = _run_peer(peer_bin, ["--dev", dev_path, *map_args, "--mode", "status"])
    return {
        "phase": phase_tag,
        "measurement_mode": "legacy-fork",
        "zero_fork_exec": False,
        "clock": "time.perf_counter_ns",
        "poll_us": 10000,
        "uio_map": uio_map,
        "samples_requested": samples,
        "samples_succeeded": len(latencies_us),
        "drained_stale": drained_stale,
        "errors": errors,
        "timeouts": timeouts,
        "aborted_early": False,
        "error_details": error_details[:5],
        "rtos_hb_before": int(st_before.get("rtos_hb", 0)),
        "rtos_hb_after": int(st_after.get("rtos_hb", 0)),
        "rtos_hb_advanced": int(st_after.get("rtos_hb", 0)) > int(st_before.get("rtos_hb", 0)),
        "latency_ns": compute_latency_stats(latencies_ns),
        "latency_us": compute_latency_stats(latencies_us),
    }


def _query_vuart_tcp(host: str, port: int, cmd: str, timeout_s: float = 5.0) -> str:
    with socket.create_connection((host, port), timeout=timeout_s) as s:
        # Drain any pre-existing banner/prompt bytes so we wait for our command's reply
        s.settimeout(0.05)
        while True:
            try:
                if not s.recv(4096):
                    break
            except socket.timeout:
                break
        s.settimeout(0.25)
        s.sendall((cmd + "\r").encode("utf-8"))
        chunks: list[bytes] = []
        deadline = time.monotonic() + timeout_s
        while time.monotonic() < deadline:
            try:
                data = s.recv(4096)
                if not data:
                    break
                chunks.append(data)
                txt = b"".join(chunks).decode("utf-8", errors="replace")
                if "jana> " in txt:
                    return txt
            except socket.timeout:
                continue
        return b"".join(chunks).decode("utf-8", errors="replace")


def run_qemu_live_stress(
    samples: int = 8,
    cpu_workers: int = 1,
    mem_mb: int = 4,
    settle_s: float = 0.25,
    stress_cpus: str | None = None,
    max_ivshmem_p99_us: float | None = None,
    max_interference_ratio: float | None = None,
    keep_qemu_running: bool = False,
    poll_us: int = 0,
    ivshmem_mode: str = "c-bench",
    recv_timeout_s: float = 5.0,
) -> dict[str, Any]:
    """Run full CAST-32A Baseline vs. Stressed harness against live SMP QEMU + Ring 3 wcet_jitter_bench."""
    if int(samples) < 1:
        raise ValueError(f"samples must be >= 1 (got {samples})")
    if int(cpu_workers) < 0 or int(mem_mb) < 0:
        raise ValueError("cpu_workers and mem_mb must be >= 0")
    if int(poll_us) < 0 or int(poll_us) > JANA_BENCH_MAX_POLL_US:
        raise ValueError(f"poll_us must be 0..{JANA_BENCH_MAX_POLL_US} (got {poll_us})")
    if ivshmem_mode not in ("c-bench", "legacy-fork"):
        raise ValueError(f"Unsupported ivshmem_mode: {ivshmem_mode!r}")
    if ivshmem_mode == "c-bench" and int(samples) > JANA_BENCH_MAX_SAMPLES:
        raise ValueError(f"samples must be <= {JANA_BENCH_MAX_SAMPLES} in c-bench mode (got {samples})")
    samples = int(samples)
    poll_us = int(poll_us)
    base_seq_start = 1000
    stress_seq_start = base_seq_start + max(1000, samples + 1000)
    deploy_flow.ensure_native_tools_built()
    peer_bin = str(deploy_flow.LINUX_PEER_BIN)

    build_res = sdk_builder.build_sdk_app("wcet_jitter_bench", slot_id=0, run_static_check=True)
    if not build_res["ok"]:
        raise RuntimeError(f"wcet_jitter_bench build/static check failed: {json.dumps(build_res)}")

    started_here = False
    if not qemu_live.get_qemu_live_status().get("running"):
        qemu_live.start_qemu_live(smp=2, force_rebuild=False)
        started_here = True

    stress = StressLoadController(cpu_workers=cpu_workers, mem_mb=mem_mb, stress_cpus=stress_cpus)
    scrub_ok = False
    try:
        st_q = qemu_live.get_qemu_live_status()
        shm_path = str(st_q["shm_path"])
        sig = build_res["signed_image"]

        # Load and start Ring 3 wcet_jitter_bench in Slot 0 (ensure clean slot if reusing QEMU)
        qemu_live.send_vuart_command("mode maint")
        if not started_here:
            qemu_live.send_vuart_command("app stop 0")
            qemu_live.send_vuart_command("app uninstall 0")
        qemu_live.upload_elf_to_mailbox(0, sig["elf_path"], sig["integrity_tag_u64"])
        inst = qemu_live.send_vuart_command("app install 0")
        qemu_live.send_vuart_command("app start 0")
        time.sleep(max(0.2, settle_s))

        # Phase A: Quiescent Baseline
        snap_base_start = qemu_live.send_vuart_command("status")
        base_iv = _run_ivshmem_phase(
            peer_bin,
            shm_path,
            samples=samples,
            phase_tag="BASE",
            seq_start=base_seq_start,
            recv_timeout_s=recv_timeout_s,
            poll_us=poll_us,
            ivshmem_mode=ivshmem_mode,
        )
        time.sleep(max(0.15, settle_s))
        snap_base_end = qemu_live.send_vuart_command("status")
        tl_base = qemu_live.get_live_timeline()
        wcet_base = decode_wcet_timeline(tl_base["entries"])

        # Phase B: Stressed Linux Service VM (CPU + Memory/LLC + IVSHMEM burst)
        stress.start()
        try:
            time.sleep(0.15)
            snap_stress_start = qemu_live.send_vuart_command("status")
            stress_iv = _run_ivshmem_phase(
                peer_bin,
                shm_path,
                samples=samples,
                phase_tag="STRS",
                seq_start=stress_seq_start,
                recv_timeout_s=recv_timeout_s,
                poll_us=poll_us,
                ivshmem_mode=ivshmem_mode,
            )
            time.sleep(max(0.15, settle_s))
            snap_stress_end = qemu_live.send_vuart_command("status")
            hm_stress = qemu_live.send_vuart_command("hm")
            tl_stress = qemu_live.get_live_timeline()
            wcet_stress = decode_wcet_timeline(tl_stress["entries"])
        finally:
            stress.stop()

        # Clean teardown of Slot 0
        qemu_live.send_vuart_command("app stop 0")
        uninst = qemu_live.send_vuart_command("app uninstall 0")
        mode_op = qemu_live.send_vuart_command("mode op")
        scrub_ok = ("slot_hw_scrubbed=OK" in uninst["output"]) and ("OPERATIONAL" in mode_op["output"])

        m_base_end = snap_base_end.get("metrics") or {}
        m_stress_start = snap_stress_start.get("metrics") or {}
        m_stress_end = snap_stress_end.get("metrics") or {}

        slot0_steps_delta = int(m_stress_end.get("slot0_steps", 0)) - int(m_stress_start.get("slot0_steps", 0))
        ap1_ticks_delta = int(m_stress_end.get("ap1_ticks", 0)) - int(
            (snap_base_start.get("metrics") or {}).get("ap1_ticks", 0)
        )
        rtos_faults = int(m_stress_end.get("slot0_faults", 0))
        hm_healthy = "p0:s0/f0" in hm_stress["output"]

        base_p99 = float(base_iv["latency_us"]["p99"])
        stress_p99 = float(stress_iv["latency_us"]["p99"])
        base_max = float(base_iv["latency_us"]["max"])
        stress_max = float(stress_iv["latency_us"]["max"])
        p99_ratio = round(stress_p99 / base_p99, 3) if base_p99 > 0 else 1.0
        max_ratio = round(stress_max / base_max, 3) if base_max > 0 else 1.0

        sla_ok = True
        sla_notes: list[str] = []
        if max_ivshmem_p99_us is not None and stress_p99 > max_ivshmem_p99_us:
            sla_ok = False
            sla_notes.append(f"Stressed IVSHMEM p99 ({stress_p99} us) > SLA ({max_ivshmem_p99_us} us)")
        if max_interference_ratio is not None and p99_ratio > max_interference_ratio:
            sla_ok = False
            sla_notes.append(f"Interference p99 ratio ({p99_ratio}x) > SLA ({max_interference_ratio}x)")

        invariants = {
            "slot_loaded_ok": "slot_pml4_loaded=OK" in inst["output"],
            "rtos_zero_faults": rtos_faults == 0,
            "hm_healthy": hm_healthy,
            "ivshmem_zero_errors": (
                base_iv["errors"] == 0
                and stress_iv["errors"] == 0
                and base_iv["samples_succeeded"] == samples
                and stress_iv["samples_succeeded"] == samples
            ),
            "rtos_hb_advanced": base_iv["rtos_hb_advanced"] and stress_iv["rtos_hb_advanced"],
            "slot0_no_starvation": slot0_steps_delta > 0,
            "smp_ap1_alive": ap1_ticks_delta > 0,
            "wcet_bench_baseline_valid": wcet_base["valid"],
            "wcet_bench_stressed_valid": wcet_stress["valid"],
            "scrub_ok": scrub_ok,
            "sla_ok": sla_ok,
        }
        overall_pass = all(invariants.values())

        return {
            "ok": True,
            "overall_pass": overall_pass,
            "tool": "jana-hil-cast32a-stress",
            "version": "1.8.0",
            "target": "qemu-live",
            "environment": "qemu-tcg-emulated",
            "disclaimer": (
                "QEMU TCG emulation shares host OS scheduling; functional CAST-32A isolation, "
                "zero-fault containment, and WCET telemetry pipeline are verified here. "
                "Re-run with --target acrn-hw on physical Intel CAT hardware for certification WCET sign-off."
            ),
            "config": {
                "samples_per_phase": samples,
                "cpu_workers": cpu_workers,
                "mem_mb": mem_mb,
                "stress_cpus": stress_cpus,
                "ivshmem_mode": ivshmem_mode,
                "zero_fork_exec": ivshmem_mode == "c-bench",
                "poll_us": poll_us,
                "max_ivshmem_p99_us": max_ivshmem_p99_us,
                "max_interference_ratio": max_interference_ratio,
            },
            "wcet_app": {
                "name": "wcet_jitter_bench",
                "elf_size": sig["elf_size"],
                "simd_instructions": sig["simd_instructions"],
                "undefined_symbols": sig["undefined_symbols"],
            },
            "baseline": {
                "ivshmem": base_iv,
                "wcet_rdtsc": wcet_base,
                "rtos_metrics": m_base_end,
            },
            "stressed": {
                "ivshmem": stress_iv,
                "wcet_rdtsc": wcet_stress,
                "rtos_metrics": m_stress_end,
                "slot0_steps_delta": slot0_steps_delta,
                "ap1_ticks_delta": ap1_ticks_delta,
                "rtos_faults": rtos_faults,
                "hm_output": hm_stress["output"],
            },
            "interference_summary": {
                "ivshmem_p50_baseline_us": base_iv["latency_us"]["p50"],
                "ivshmem_p50_stressed_us": stress_iv["latency_us"]["p50"],
                "ivshmem_p99_baseline_us": base_p99,
                "ivshmem_p99_stressed_us": stress_p99,
                "ivshmem_max_baseline_us": base_max,
                "ivshmem_max_stressed_us": stress_max,
                "ivshmem_p50_baseline_ns": base_iv["latency_ns"]["p50"],
                "ivshmem_p50_stressed_ns": stress_iv["latency_ns"]["p50"],
                "ivshmem_p99_baseline_ns": base_iv["latency_ns"]["p99"],
                "ivshmem_p99_stressed_ns": stress_iv["latency_ns"]["p99"],
                "ivshmem_max_baseline_ns": base_iv["latency_ns"]["max"],
                "ivshmem_max_stressed_ns": stress_iv["latency_ns"]["max"],
                "p99_ratio": p99_ratio,
                "max_ratio": max_ratio,
                "sla_notes": sla_notes,
            },
            "invariants": invariants,
        }
    finally:
        stress.stop()
        if started_here and not keep_qemu_running:
            qemu_live.stop_qemu_live()


def run_acrn_hw_stress(
    uio_dev: str,
    samples: int = 50,
    cpu_workers: int = 2,
    mem_mb: int = 32,
    stress_cpus: str | None = "0,1",
    vuart_tcp: str | None = None,
    max_ivshmem_p99_us: float | None = None,
    max_interference_ratio: float | None = None,
    poll_us: int = 0,
    ivshmem_mode: str = "c-bench",
    recv_timeout_s: float = 5.0,
    uio_map: int = 0,
) -> dict[str, Any]:
    """Run CAST-32A stress harness on a physical Intel/ACRN Linux Service VM (/dev/uio0)."""
    if int(samples) < 1:
        raise ValueError(f"samples must be >= 1 (got {samples})")
    if int(cpu_workers) < 0 or int(mem_mb) < 0:
        raise ValueError("cpu_workers and mem_mb must be >= 0")
    if int(poll_us) < 0 or int(poll_us) > JANA_BENCH_MAX_POLL_US:
        raise ValueError(f"poll_us must be 0..{JANA_BENCH_MAX_POLL_US} (got {poll_us})")
    if int(uio_map) < 0 or int(uio_map) > JANA_UIO_MAP_MAX:
        raise ValueError(f"uio_map must be 0..{JANA_UIO_MAP_MAX} (got {uio_map})")
    if ivshmem_mode not in ("c-bench", "legacy-fork"):
        raise ValueError(f"Unsupported ivshmem_mode: {ivshmem_mode!r}")
    if ivshmem_mode == "c-bench" and int(samples) > JANA_BENCH_MAX_SAMPLES:
        raise ValueError(f"samples must be <= {JANA_BENCH_MAX_SAMPLES} in c-bench mode (got {samples})")
    samples = int(samples)
    poll_us = int(poll_us)
    uio_map = int(uio_map)
    base_seq_start = 5000
    stress_seq_start = base_seq_start + max(1000, samples + 1000)
    deploy_flow.ensure_native_tools_built()
    peer_bin = str(deploy_flow.LINUX_PEER_BIN)
    if not pathlib.Path(uio_dev).exists():
        raise FileNotFoundError(f"ACRN IVSHMEM device not found: {uio_dev}")

    base_iv = _run_ivshmem_phase(
        peer_bin,
        uio_dev,
        samples=samples,
        phase_tag="HWB",
        seq_start=base_seq_start,
        recv_timeout_s=recv_timeout_s,
        poll_us=poll_us,
        ivshmem_mode=ivshmem_mode,
        uio_map=uio_map,
    )

    stress = StressLoadController(cpu_workers=cpu_workers, mem_mb=mem_mb, stress_cpus=stress_cpus)
    stress.start()
    try:
        time.sleep(0.25)
        stress_iv = _run_ivshmem_phase(
            peer_bin,
            uio_dev,
            samples=samples,
            phase_tag="HWS",
            seq_start=stress_seq_start,
            recv_timeout_s=recv_timeout_s,
            poll_us=poll_us,
            ivshmem_mode=ivshmem_mode,
            uio_map=uio_map,
        )
    finally:
        stress.stop()

    wcet_hw: dict[str, Any] = {"valid": False, "note": "No --vuart-tcp provided"}
    hm_hw_output: str | None = None
    if vuart_tcp:
        if ":" not in vuart_tcp:
            raise ValueError(f"Invalid --vuart-tcp format (expected host:port): {vuart_tcp!r}")
        host, port_s = vuart_tcp.rsplit(":", 1)
        port_i = int(port_s)
        trace_raw = _query_vuart_tcp(host, port_i, "trace")
        wcet_hw = decode_wcet_timeline(qemu_live.parse_live_timeline(trace_raw))
        hm_hw_output = _query_vuart_tcp(host, port_i, "hm")

    base_p99 = float(base_iv["latency_us"]["p99"])
    stress_p99 = float(stress_iv["latency_us"]["p99"])
    base_max = float(base_iv["latency_us"]["max"])
    stress_max = float(stress_iv["latency_us"]["max"])
    p99_ratio = round(stress_p99 / base_p99, 3) if base_p99 > 0 else 1.0
    max_ratio = round(stress_max / base_max, 3) if base_max > 0 else 1.0

    sla_ok = True
    sla_notes: list[str] = []
    if max_ivshmem_p99_us is not None and stress_p99 > max_ivshmem_p99_us:
        sla_ok = False
        sla_notes.append(f"Stressed IVSHMEM p99 ({stress_p99} us) > SLA ({max_ivshmem_p99_us} us)")
    if max_interference_ratio is not None and p99_ratio > max_interference_ratio:
        sla_ok = False
        sla_notes.append(f"Interference p99 ratio ({p99_ratio}x) > SLA ({max_interference_ratio}x)")

    invariants: dict[str, bool] = {
        "ivshmem_zero_errors": (
            base_iv["errors"] == 0
            and stress_iv["errors"] == 0
            and base_iv["samples_succeeded"] == samples
            and stress_iv["samples_succeeded"] == samples
        ),
        "rtos_hb_advanced": base_iv["rtos_hb_advanced"] and stress_iv["rtos_hb_advanced"],
        "sla_ok": sla_ok,
    }
    if vuart_tcp:
        invariants["wcet_bench_hw_valid"] = bool(wcet_hw.get("valid"))
        invariants["hm_healthy"] = bool(hm_hw_output and "p0:s0/f0" in hm_hw_output)
    return {
        "ok": True,
        "overall_pass": all(invariants.values()),
        "tool": "jana-hil-cast32a-stress",
        "version": "1.8.0",
        "target": "acrn-hw",
        "environment": "acrn-physical-hardware",
        "uio_dev": uio_dev,
        "config": {
            "samples_per_phase": samples,
            "cpu_workers": cpu_workers,
            "mem_mb": mem_mb,
            "stress_cpus": stress_cpus,
            "ivshmem_mode": ivshmem_mode,
            "zero_fork_exec": ivshmem_mode == "c-bench",
            "poll_us": poll_us,
            "uio_map": uio_map,
            "max_ivshmem_p99_us": max_ivshmem_p99_us,
            "max_interference_ratio": max_interference_ratio,
        },
        "baseline": {"ivshmem": base_iv},
        "stressed": {"ivshmem": stress_iv, "wcet_rdtsc": wcet_hw},
        "interference_summary": {
            "ivshmem_p50_baseline_us": base_iv["latency_us"]["p50"],
            "ivshmem_p50_stressed_us": stress_iv["latency_us"]["p50"],
            "ivshmem_p99_baseline_us": base_p99,
            "ivshmem_p99_stressed_us": stress_p99,
            "ivshmem_max_baseline_us": base_max,
            "ivshmem_max_stressed_us": stress_max,
            "ivshmem_p50_baseline_ns": base_iv["latency_ns"]["p50"],
            "ivshmem_p50_stressed_ns": stress_iv["latency_ns"]["p50"],
            "ivshmem_p99_baseline_ns": base_iv["latency_ns"]["p99"],
            "ivshmem_p99_stressed_ns": stress_iv["latency_ns"]["p99"],
            "ivshmem_max_baseline_ns": base_iv["latency_ns"]["max"],
            "ivshmem_max_stressed_ns": stress_iv["latency_ns"]["max"],
            "p99_ratio": p99_ratio,
            "max_ratio": max_ratio,
            "sla_notes": sla_notes,
        },
        "invariants": invariants,
    }


def render_markdown_report(report: dict[str, Any]) -> str:
    b_iv = report["baseline"]["ivshmem"]
    s_iv = report["stressed"]["ivshmem"]
    b_lat = b_iv["latency_us"]
    s_lat = s_iv["latency_us"]
    summary = report["interference_summary"]
    meas_mode = b_iv.get("measurement_mode", report["config"].get("ivshmem_mode", "c-bench"))
    clock_name = b_iv.get("clock", "CLOCK_MONOTONIC_RAW")
    lines = [
        "<!-- SPDX-License-Identifier: Apache-2.0 -->",
        f"# JANA RTOS Workstation — CAST-32A / AMC 20-193 Stress & WCET/Jitter Report ({'PASS' if report['overall_pass'] else 'FAIL'})",
        "",
        f"- **Target / Environment:** `{report['target']}` (`{report['environment']}`)",
        f"- **IVSHMEM Measurement Engine:** `{meas_mode}` (`zero_fork_exec={b_iv.get('zero_fork_exec', True)}`, `clock={clock_name}`, `poll_us={b_iv.get('poll_us', 0)}`)",
        f"- **Load Config:** `samples={report['config']['samples_per_phase']}`, `cpu_workers={report['config']['cpu_workers']}`, `mem_mb={report['config']['mem_mb']} MiB`, `stress_cpus={report['config']['stress_cpus']}`",
        "",
        "## IVSHMEM Round-Trip Latency (Linux Service VM <-> JANA RTOS)",
        "",
        "| Phase | Samples | Errors | Min (us) | p50 (us) | p95 (us) | p99 (us) | Max (us) | Mean (us) | Jitter (us) |",
        "| :--- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |",
        f"| **Baseline** | {b_lat['count']} | {b_iv['errors']} | {b_lat['min']} | {b_lat['p50']} | {b_lat['p95']} | {b_lat['p99']} | {b_lat['max']} | {b_lat['mean']} | {b_lat['jitter']} |",
        f"| **Stressed** | {s_lat['count']} | {s_iv['errors']} | {s_lat['min']} | {s_lat['p50']} | {s_lat['p95']} | {s_lat['p99']} | {s_lat['max']} | {s_lat['mean']} | {s_lat['jitter']} |",
        "",
        f"- **Interference Ratio:** `p99_ratio={summary['p99_ratio']}x`, `max_ratio={summary['max_ratio']}x`",
        "",
    ]
    w_s = report["stressed"].get("wcet_rdtsc") or {}
    if w_s.get("valid"):
        lines.extend(
            [
                "## Ring 3 `wcet_jitter_bench` RDTSC Telemetry (Stressed Phase)",
                "",
                f"- **Exec Min / Avg / Max (cycles):** `{w_s['exec_min_cycles']}` / `{w_s['exec_avg_cycles']}` / `{w_s['exec_max_cycles']}`",
                f"- **Exec Jitter (cycles):** `{w_s['exec_jitter_cycles']}`",
                f"- **Preemption/Yield Jitter (cycles):** `{w_s['preempt_jitter_cycles']}`",
                "",
            ]
        )
    lines.extend(["## CAST-32A Invariants", ""])
    for k, v in report["invariants"].items():
        lines.append(f"- `{k}`: **{'PASS' if v else 'FAIL'}**")
    lines.append("")
    return "\n".join(lines)


def main() -> int:
    parser = argparse.ArgumentParser(description="JANA RTOS Workstation CAST-32A / AMC 20-193 stress & WCET/jitter harness")
    parser.add_argument("--target", choices=["qemu-live", "acrn-hw"], default="qemu-live", help="Execution target")
    parser.add_argument("--uio-dev", default="/dev/uio0", help="IVSHMEM /dev/uioX device path for --target acrn-hw")
    parser.add_argument(
        "--uio-map",
        type=int,
        default=0,
        help="Linux UIO map index for /dev/uioX (0 = default/backing file, 1 = BAR2 on uio_ivshmem where BAR0 is map 0)",
    )
    parser.add_argument("--vuart-tcp", default=None, help="Optional host:port vUART TCP bridge for --target acrn-hw")
    parser.add_argument("--samples", type=int, default=8, help="IVSHMEM round-trip samples per phase")
    parser.add_argument("--cpu-workers", type=int, default=1, help="Number of Service VM CPU stress worker processes")
    parser.add_argument("--mem-mb", type=int, default=4, help="Memory/LLC thrash buffer size in MiB (0 disables)")
    parser.add_argument("--stress-cpus", default=None, help="Optional Linux CPU affinity list for stress workers (e.g. '0,1')")
    parser.add_argument(
        "--ivshmem-mode",
        choices=["c-bench", "legacy-fork"],
        default="c-bench",
        help="IVSHMEM measurement engine: zero-fork/exec pure-C batch (c-bench, default) or legacy per-sample fork",
    )
    parser.add_argument(
        "--poll-us",
        type=int,
        default=0,
        help="Empty-ring poll interval in microseconds for c-bench mode (0 = low-latency spin+yield)",
    )
    parser.add_argument("--max-ivshmem-p99-us", type=float, default=None, help="Optional hard SLA ceiling for stressed p99 (us)")
    parser.add_argument("--max-interference-ratio", type=float, default=None, help="Optional hard SLA ceiling for stressed/baseline p99 ratio")
    parser.add_argument("--keep-qemu", action="store_true", help="Keep qemu-live running after harness completes")
    parser.add_argument("--json", action="store_true", help="Emit full JSON report to stdout")
    parser.add_argument("--out-json", default=None, help="Write JSON report to file")
    parser.add_argument("--out-md", default=None, help="Write Markdown report to file")
    parser.add_argument("--_stress-worker", choices=["cpu", "mem"], default=None, help=argparse.SUPPRESS)
    args = parser.parse_args()

    if args._stress_worker is not None:
        return _run_stress_worker_loop(args._stress_worker, args.mem_mb, args.stress_cpus)

    if args.samples < 1:
        parser.error("--samples must be >= 1")
    if args.ivshmem_mode == "c-bench" and args.samples > JANA_BENCH_MAX_SAMPLES:
        parser.error(f"--samples must be <= {JANA_BENCH_MAX_SAMPLES} in c-bench mode")
    if args.cpu_workers < 0 or args.mem_mb < 0:
        parser.error("--cpu-workers and --mem-mb must be >= 0")
    if args.poll_us < 0 or args.poll_us > JANA_BENCH_MAX_POLL_US:
        parser.error(f"--poll-us must be 0..{JANA_BENCH_MAX_POLL_US}")
    if args.uio_map < 0 or args.uio_map > JANA_UIO_MAP_MAX:
        parser.error(f"--uio-map must be 0..{JANA_UIO_MAP_MAX}")

    if args.target == "qemu-live":
        report = run_qemu_live_stress(
            samples=args.samples,
            cpu_workers=args.cpu_workers,
            mem_mb=args.mem_mb,
            stress_cpus=args.stress_cpus,
            max_ivshmem_p99_us=args.max_ivshmem_p99_us,
            max_interference_ratio=args.max_interference_ratio,
            keep_qemu_running=args.keep_qemu,
            poll_us=args.poll_us,
            ivshmem_mode=args.ivshmem_mode,
        )
    else:
        report = run_acrn_hw_stress(
            uio_dev=args.uio_dev,
            samples=args.samples,
            cpu_workers=args.cpu_workers,
            mem_mb=args.mem_mb,
            stress_cpus=args.stress_cpus or "0,1",
            vuart_tcp=args.vuart_tcp,
            max_ivshmem_p99_us=args.max_ivshmem_p99_us,
            max_interference_ratio=args.max_interference_ratio,
            poll_us=args.poll_us,
            ivshmem_mode=args.ivshmem_mode,
            uio_map=args.uio_map,
        )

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
        s = report["interference_summary"]
        w = (report["stressed"].get("wcet_rdtsc") or {})
        m = report["config"].get("ivshmem_mode", "c-bench")
        print(
            f"[HIL-CAST32A] {'PASS' if report['overall_pass'] else 'FAIL'} | target={report['target']} | mode={m} | "
            f"base_p50={s['ivshmem_p50_baseline_us']}us p99={s['ivshmem_p99_baseline_us']}us max={s['ivshmem_max_baseline_us']}us | "
            f"stress_p50={s['ivshmem_p50_stressed_us']}us p99={s['ivshmem_p99_stressed_us']}us max={s['ivshmem_max_stressed_us']}us | "
            f"ratio_p99={s['p99_ratio']}x"
        )
        if w.get("valid"):
            print(
                f"[HIL-WCET-RDTSC] exec_min={w['exec_min_cycles']} exec_avg={w['exec_avg_cycles']} "
                f"exec_max={w['exec_max_cycles']} preempt_jitter={w['preempt_jitter_cycles']} cycles"
            )

    return 0 if report["overall_pass"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
