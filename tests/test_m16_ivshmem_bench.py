#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""
JANA RTOS Workstation — Milestone 16 Tests: Pure-C Zero-fork/exec IVSHMEM Benchmark (--mode bench) & CAST-32A Integration.
@req HLR-IDE-004, HLR-IPC-002, HLR-IPC-003, HLR-MC-001, HLR-MC-004, HLR-MC-005, HLR-SYS-005
@llr LLR-IDE-008, LLR-IVSHMEM-003, LLR-SMP-001, LLR-SLOT-001
"""

from __future__ import annotations

import json
import mmap
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile
import time
import unittest

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
SCRIPTS_DIR = REPO_ROOT / "scripts"
for p in (str(REPO_ROOT), str(SCRIPTS_DIR)):
    if p not in sys.path:
        sys.path.insert(0, p)

import hil_cast32a_stress  # noqa: E402
from ide import deploy_flow, qemu_live  # noqa: E402

LEGACY_BRAND = "AE" + "GIS"
STRICT_WARN_FLAGS = [
    "-std=c11",
    "-O2",
    "-Wall",
    "-Wextra",
    "-Werror",
    "-Wpedantic",
    "-Wconversion",
    "-Wsign-conversion",
    "-Wshadow",
    "-Wstrict-prototypes",
    "-Wmissing-prototypes",
    "-Wcast-qual",
    "-Wundef",
    "-Wvla",
    "-Wdouble-promotion",
    "-Wnull-dereference",
    "-Wformat=2",
    "-Wstack-usage=1024",
    "-fanalyzer",
]


def _assert_stats_consistent(test: unittest.TestCase, ns_stats: dict, us_stats: dict, expected_count: int) -> None:
    test.assertEqual(ns_stats["count"], expected_count)
    test.assertEqual(us_stats["count"], expected_count)
    if expected_count == 0:
        for k in ("min", "p50", "p95", "p99", "max", "mean", "jitter"):
            test.assertEqual(ns_stats[k], 0)
            test.assertEqual(us_stats[k], 0.0)
        return

    test.assertGreaterEqual(ns_stats["min"], 0)
    test.assertLessEqual(ns_stats["min"], ns_stats["p50"])
    test.assertLessEqual(ns_stats["p50"], ns_stats["p95"])
    test.assertLessEqual(ns_stats["p95"], ns_stats["p99"])
    test.assertLessEqual(ns_stats["p99"], ns_stats["max"])
    test.assertEqual(ns_stats["jitter"], ns_stats["max"] - ns_stats["min"])
    test.assertGreaterEqual(ns_stats["mean"], float(ns_stats["min"]) - 0.01)
    test.assertLessEqual(ns_stats["mean"], float(ns_stats["max"]) + 0.01)

    for k in ("min", "p50", "p95", "p99", "max", "mean", "jitter"):
        test.assertAlmostEqual(
            float(ns_stats[k]) / 1000.0,
            float(us_stats[k]),
            delta=0.002,
            msg=f"Mismatch ns/us for {k}: ns={ns_stats[k]} us={us_stats[k]}",
        )


class TestM16IvshmemBench(unittest.TestCase):
    @classmethod
    def tearDownClass(cls) -> None:
        qemu_live.stop_qemu_live()

    def test_01_compile_strict_and_zero_dynamic_alloc(self) -> None:
        peer_src = REPO_ROOT / "ide" / "native" / "jana_linux_peer.c"
        src_text = peer_src.read_text(encoding="utf-8")
        self.assertIn("SPDX-License-Identifier: Apache-2.0", src_text)
        self.assertNotIn(LEGACY_BRAND, src_text)
        self.assertIsNone(
            re.search(r"\b(malloc|calloc|realloc|free|alloca|strdup|strndup)\s*\(", src_text),
            msg="Dynamic allocation call found in jana_linux_peer.c",
        )

        with tempfile.TemporaryDirectory(prefix="jana_peer_strict_") as tmp:
            out_bin = pathlib.Path(tmp) / "jana_linux_peer_strict"
            cmd = [
                "gcc",
                *STRICT_WARN_FLAGS,
                f"-I{REPO_ROOT / 'include'}",
                str(REPO_ROOT / "kernel" / "ivshmem_ipc.c"),
                str(peer_src),
                "-o",
                str(out_bin),
            ]
            proc = subprocess.run(cmd, cwd=str(REPO_ROOT), text=True, capture_output=True, timeout=60)
            self.assertEqual(proc.returncode, 0, msg=f"Strict compile failed:\n{proc.stderr}")

            nm_proc = subprocess.run(["nm", "-u", str(out_bin)], text=True, capture_output=True, timeout=15)
            self.assertEqual(nm_proc.returncode, 0, msg=nm_proc.stderr)
            forbidden = ("malloc", "calloc", "realloc", "free", "strdup", "strndup", "aligned_alloc", "posix_memalign")
            undef_syms = [line.split()[-1].split("@")[0] for line in nm_proc.stdout.splitlines() if line.strip()]
            for sym in forbidden:
                self.assertNotIn(sym, undef_syms, msg=f"Forbidden heap symbol linked: {sym}")

        if shutil.which("cppcheck"):
            cpp_p = subprocess.run(
                [
                    "cppcheck",
                    "--enable=all",
                    "--std=c11",
                    "--platform=unix64",
                    "--suppress=missingIncludeSystem",
                    "--suppress=normalCheckLevelMaxBranches",
                    "--suppress=checkersReport",
                    "--suppress=unmatchedSuppression",
                    "--error-exitcode=1",
                    f"-I{REPO_ROOT / 'include'}",
                    str(peer_src),
                ],
                cwd=str(REPO_ROOT),
                text=True,
                capture_output=True,
                timeout=60,
            )
            self.assertEqual(cpp_p.returncode, 0, msg=f"cppcheck failed:\n{cpp_p.stderr}\n{cpp_p.stdout}")

        deploy_flow.ensure_native_tools_built()
        self.assertTrue(deploy_flow.LINUX_PEER_BIN.is_file())

    def test_02_host_synthetic_pure_c_batch_bench_and_stats(self) -> None:
        deploy_flow.ensure_native_tools_built()
        peer = str(deploy_flow.LINUX_PEER_BIN)

        with tempfile.TemporaryDirectory(prefix="jana_bench_host_") as tmp:
            shm = str(pathlib.Path(tmp) / "ivshmem_sim.bin")
            init_p = subprocess.run(
                [peer, "--dev", shm, "--mode", "init", "--create"],
                text=True,
                capture_output=True,
                timeout=15,
            )
            self.assertEqual(init_p.returncode, 0, msg=init_p.stderr or init_p.stdout)

            # 2a. 200 measured samples + 10 warmup samples at --poll-us 0 (zero-fork/exec pure C)
            echo_proc = subprocess.Popen(
                [peer, "--dev", shm, "--mode", "rtos-echo-loop", "--samples", "210", "--timeout-ms", "5000", "--poll-us", "0"],
                text=True,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
            )
            try:
                bench_p = subprocess.run(
                    [
                        peer,
                        "--dev",
                        shm,
                        "--mode",
                        "bench",
                        "--samples",
                        "200",
                        "--warmup",
                        "10",
                        "--seq",
                        "1000",
                        "--type",
                        "7",
                        "--text",
                        "HOST",
                        "--poll-us",
                        "0",
                        "--timeout-ms",
                        "5000",
                    ],
                    text=True,
                    capture_output=True,
                    timeout=30,
                )
                echo_out, echo_err = echo_proc.communicate(timeout=15)
            finally:
                if echo_proc.poll() is None:
                    echo_proc.kill()
                    echo_proc.wait(timeout=5)

            self.assertEqual(echo_proc.returncode, 0, msg=f"echo failed: {echo_err}\n{echo_out}")
            self.assertEqual(bench_p.returncode, 0, msg=f"bench failed: {bench_p.stderr}\n{bench_p.stdout}")
            rep = json.loads(bench_p.stdout)
            self.assertEqual(rep["mode"], "bench")
            self.assertEqual(rep["status"], 0)
            self.assertTrue(rep["zero_fork_exec"])
            self.assertIn(rep["clock"], ("CLOCK_MONOTONIC_RAW", "CLOCK_MONOTONIC"))
            self.assertEqual(rep["phase"], "HOST")
            self.assertEqual(rep["samples_requested"], 200)
            self.assertEqual(rep["samples_succeeded"], 200)
            self.assertEqual(rep["warmup_samples"], 10)
            self.assertEqual(rep["errors"], 0)
            self.assertEqual(rep["timeouts"], 0)
            self.assertEqual(rep["first_error"], "")
            self.assertTrue(rep["rtos_hb_advanced"])
            self.assertGreaterEqual(rep["rtos_hb_after"] - rep["rtos_hb_before"], 210)
            _assert_stats_consistent(self, rep["latency_ns"], rep["latency_us"], 200)

            # 2b. Single-sample boundary (--samples 1) with --poll-us 50
            echo1 = subprocess.Popen(
                [peer, "--dev", shm, "--mode", "rtos-echo-loop", "--samples", "1", "--timeout-ms", "3000"],
                text=True,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
            )
            try:
                b1 = subprocess.run(
                    [
                        peer,
                        "--dev",
                        shm,
                        "--mode",
                        "bench",
                        "--samples",
                        "1",
                        "--seq",
                        "2000",
                        "--type",
                        "3",
                        "--text",
                        "ONE",
                        "--poll-us",
                        "50",
                        "--timeout-ms",
                        "3000",
                    ],
                    text=True,
                    capture_output=True,
                    timeout=15,
                )
                echo1.communicate(timeout=10)
            finally:
                if echo1.poll() is None:
                    echo1.kill()
                    echo1.wait(timeout=5)

            self.assertEqual(b1.returncode, 0, msg=b1.stderr or b1.stdout)
            rep1 = json.loads(b1.stdout)
            _assert_stats_consistent(self, rep1["latency_ns"], rep1["latency_us"], 1)
            self.assertEqual(rep1["latency_ns"]["jitter"], 0)
            self.assertEqual(rep1["latency_ns"]["min"], rep1["latency_ns"]["max"])
            self.assertEqual(rep1["latency_ns"]["min"], rep1["latency_ns"]["p50"])
            self.assertEqual(rep1["latency_ns"]["min"], rep1["latency_ns"]["p99"])

            # 2c. Full static buffer boundary (--samples 16384 --warmup 16) with rtos-echo-loop --samples 16400
            echo_full = subprocess.Popen(
                [peer, "--dev", shm, "--mode", "rtos-echo-loop", "--samples", "16400", "--timeout-ms", "10000", "--poll-us", "0"],
                text=True,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
            )
            try:
                bfull = subprocess.run(
                    [
                        peer,
                        "--dev",
                        shm,
                        "--mode",
                        "bench",
                        "--samples",
                        "16384",
                        "--warmup",
                        "16",
                        "--seq",
                        "10000",
                        "--type",
                        "2",
                        "--text",
                        "FULL",
                        "--poll-us",
                        "0",
                        "--timeout-ms",
                        "10000",
                    ],
                    text=True,
                    capture_output=True,
                    timeout=30,
                )
                ef_out, ef_err = echo_full.communicate(timeout=15)
            finally:
                if echo_full.poll() is None:
                    echo_full.kill()
                    echo_full.wait(timeout=5)
            self.assertEqual(echo_full.returncode, 0, msg=f"echo_full failed: {ef_err}\n{ef_out}")
            self.assertEqual(bfull.returncode, 0, msg=f"bfull failed: {bfull.stderr}\n{bfull.stdout}")
            rep_full = json.loads(bfull.stdout)
            self.assertEqual(rep_full["samples_succeeded"], 16384)
            self.assertEqual(rep_full["errors"], 0)
            self.assertFalse(rep_full["aborted_early"])
            _assert_stats_consistent(self, rep_full["latency_ns"], rep_full["latency_us"], 16384)

            # 2d. UINT64_MAX wrap & boundary seq_start with warmup must remain strictly disjoint
            for edge_seq in ("18446744073709551615", "18446744069414584315"):
                echo_w = subprocess.Popen(
                    [peer, "--dev", shm, "--mode", "rtos-echo-loop", "--samples", "20", "--timeout-ms", "3000"],
                    text=True,
                    stdout=subprocess.PIPE,
                    stderr=subprocess.PIPE,
                )
                try:
                    bw = subprocess.run(
                        [
                            peer,
                            "--dev",
                            shm,
                            "--mode",
                            "bench",
                            "--samples",
                            "10",
                            "--warmup",
                            "10",
                            "--seq",
                            edge_seq,
                            "--type",
                            "6",
                            "--text",
                            "WRAP",
                            "--timeout-ms",
                            "3000",
                        ],
                        text=True,
                        capture_output=True,
                        timeout=15,
                    )
                    echo_w.communicate(timeout=10)
                finally:
                    if echo_w.poll() is None:
                        echo_w.kill()
                        echo_w.wait(timeout=5)
                self.assertEqual(bw.returncode, 0, msg=f"edge_seq={edge_seq}: {bw.stderr}\n{bw.stdout}")
                rep_w = json.loads(bw.stdout)
                self.assertEqual(rep_w["samples_succeeded"], 10)
                self.assertEqual(rep_w["errors"], 0)

    def test_03_stale_drain_truncation_timeout_uninit_and_cli_edge_cases(self) -> None:
        deploy_flow.ensure_native_tools_built()
        peer = str(deploy_flow.LINUX_PEER_BIN)

        with tempfile.TemporaryDirectory(prefix="jana_bench_edge_") as tmp:
            shm = str(pathlib.Path(tmp) / "ivshmem_edge.bin")
            subprocess.run([peer, "--dev", shm, "--mode", "init", "--create"], check=True, capture_output=True)

            # 3a. Pre-existing unread stale frames in RTOS->Linux ring must be drained cleanly
            for stale_seq in (10, 11, 12):
                subprocess.run(
                    [peer, "--dev", shm, "--mode", "send-linux", "--seq", str(stale_seq), "--type", "9", "--text", "OLD"],
                    check=True,
                    capture_output=True,
                )
                subprocess.run([peer, "--dev", shm, "--mode", "rtos-echo"], check=True, capture_output=True)

            echo_p = subprocess.Popen(
                [peer, "--dev", shm, "--mode", "rtos-echo-loop", "--samples", "10", "--timeout-ms", "3000"],
                text=True,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
            )
            try:
                bench_d = subprocess.run(
                    [
                        peer,
                        "--dev",
                        shm,
                        "--mode",
                        "bench",
                        "--samples",
                        "10",
                        "--seq",
                        "500",
                        "--type",
                        "5",
                        "--text",
                        "DRAIN",
                        "--timeout-ms",
                        "3000",
                    ],
                    text=True,
                    capture_output=True,
                    timeout=15,
                )
                echo_p.communicate(timeout=10)
            finally:
                if echo_p.poll() is None:
                    echo_p.kill()
                    echo_p.wait(timeout=5)

            self.assertEqual(bench_d.returncode, 0, msg=bench_d.stderr or bench_d.stdout)
            rep_d = json.loads(bench_d.stdout)
            self.assertGreaterEqual(rep_d["drained_stale"], 3)
            self.assertEqual(rep_d["errors"], 0)
            self.assertEqual(rep_d["samples_succeeded"], 10)

            # 3b. Long --text phase tag truncation boundary (> 28 bytes) must match 32-byte ACK cleanly
            echo_long = subprocess.Popen(
                [peer, "--dev", shm, "--mode", "rtos-echo-loop", "--samples", "5", "--timeout-ms", "3000"],
                text=True,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
            )
            try:
                bench_long = subprocess.run(
                    [
                        peer,
                        "--dev",
                        shm,
                        "--mode",
                        "bench",
                        "--samples",
                        "5",
                        "--seq",
                        "700",
                        "--type",
                        "4",
                        "--text",
                        "VERY_LONG_BENCHMARK_PHASE_PREFIX_1234567890",
                        "--timeout-ms",
                        "3000",
                    ],
                    text=True,
                    capture_output=True,
                    timeout=15,
                )
                echo_long.communicate(timeout=10)
            finally:
                if echo_long.poll() is None:
                    echo_long.kill()
                    echo_long.wait(timeout=5)

            self.assertEqual(bench_long.returncode, 0, msg=bench_long.stderr or bench_long.stdout)
            rep_long = json.loads(bench_long.stdout)
            self.assertEqual(rep_long["errors"], 0)
            self.assertEqual(rep_long["samples_succeeded"], 5)

            # 3c. Receive timeout with no responder must return rc=1 and structured JSON report
            bench_to = subprocess.run(
                [
                    peer,
                    "--dev",
                    shm,
                    "--mode",
                    "bench",
                    "--samples",
                    "2",
                    "--seq",
                    "900",
                    "--timeout-ms",
                    "40",
                    "--poll-us",
                    "1000",
                ],
                text=True,
                capture_output=True,
                timeout=15,
            )
            self.assertEqual(bench_to.returncode, 1)
            rep_to = json.loads(bench_to.stdout)
            self.assertEqual(rep_to["samples_succeeded"], 0)
            self.assertEqual(rep_to["errors"], 2)
            self.assertEqual(rep_to["timeouts"], 2)
            self.assertIn("timeout", rep_to["first_error"].lower())
            _assert_stats_consistent(self, rep_to["latency_ns"], rep_to["latency_us"], 0)

            # 3d. Uninitialized zeroed IVSHMEM backing file must fail cleanly (rc=1) with valid JSON
            uninit_shm = pathlib.Path(tmp) / "uninit.bin"
            uninit_shm.write_bytes(b"\x00" * 4096)
            bench_un = subprocess.run(
                [peer, "--dev", str(uninit_shm), "--mode", "bench", "--samples", "2"],
                text=True,
                capture_output=True,
                timeout=15,
            )
            self.assertEqual(bench_un.returncode, 1)
            rep_un = json.loads(bench_un.stdout)
            self.assertNotEqual(rep_un["status"], 0)
            self.assertGreaterEqual(rep_un["errors"], 1)

            # 3e. Matching seq with mismatched msg_type / payload must be caught as an error (rc=1)
            mismatch_shm = str(pathlib.Path(tmp) / "mismatch.bin")
            subprocess.run([peer, "--dev", mismatch_shm, "--mode", "init", "--create"], check=True, capture_output=True)
            # Queue a spoofed request in LINUX_TO_RTOS (seq=1234, wrong type=99, wrong text) before bench starts
            subprocess.run(
                [peer, "--dev", mismatch_shm, "--mode", "send-linux", "--seq", "1234", "--type", "99", "--text", "WRONG"],
                check=True,
                capture_output=True,
            )
            bench_mm_proc = subprocess.Popen(
                [
                    peer,
                    "--dev",
                    mismatch_shm,
                    "--mode",
                    "bench",
                    "--samples",
                    "1",
                    "--seq",
                    "1234",
                    "--type",
                    "12",
                    "--text",
                    "TEST",
                    "--timeout-ms",
                    "3000",
                    "--poll-us",
                    "1000",
                ],
                text=True,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
            )
            try:
                # Wait until bench has finished pre-drain and enqueued its own frame (l2r_count == 2)
                deadline = time.monotonic() + 2.0
                while time.monotonic() < deadline:
                    st_p = subprocess.run(
                        [peer, "--dev", mismatch_shm, "--mode", "status"],
                        text=True,
                        capture_output=True,
                        timeout=5,
                    )
                    if st_p.returncode == 0 and json.loads(st_p.stdout).get("l2r_count", 0) >= 2:
                        break
                    time.sleep(0.01)
                # Echo the first queued LINUX_TO_RTOS frame (the spoofed wrong-type/wrong-payload frame)
                subprocess.run([peer, "--dev", mismatch_shm, "--mode", "rtos-echo"], check=True, capture_output=True)
                mm_out, mm_err = bench_mm_proc.communicate(timeout=15)
            finally:
                if bench_mm_proc.poll() is None:
                    bench_mm_proc.kill()
                    bench_mm_proc.wait(timeout=5)
            self.assertEqual(bench_mm_proc.returncode, 1, msg=f"stderr={mm_err}\nstdout={mm_out}")
            rep_mm = json.loads(mm_out)
            self.assertEqual(rep_mm["samples_succeeded"], 0)
            self.assertEqual(rep_mm["errors"], 1)
            self.assertEqual(rep_mm["timeouts"], 0)
            self.assertIn("mismatch", rep_mm["first_error"].lower())

            # 3f. Send-overflow retry path (pre-filled 16-slot LINUX_TO_RTOS ring + delayed echo responder)
            ovf_shm = str(pathlib.Path(tmp) / "overflow.bin")
            subprocess.run([peer, "--dev", ovf_shm, "--mode", "init", "--create"], check=True, capture_output=True)
            for k in range(16):
                subprocess.run(
                    [peer, "--dev", ovf_shm, "--mode", "send-linux", "--seq", str(10 + k), "--type", "1", "--text", f"FILL{k}"],
                    check=True,
                    capture_output=True,
                )
            bench_ovf = subprocess.Popen(
                [peer, "--dev", ovf_shm, "--mode", "bench", "--samples", "5", "--seq", "500", "--timeout-ms", "3000", "--poll-us", "100"],
                text=True,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
            )
            echo_ovf = None
            try:
                time.sleep(0.05)
                echo_ovf = subprocess.Popen(
                    [peer, "--dev", ovf_shm, "--mode", "rtos-echo-loop", "--samples", "21", "--timeout-ms", "3000", "--poll-us", "0"],
                    text=True,
                    stdout=subprocess.PIPE,
                    stderr=subprocess.PIPE,
                )
                ovf_out, ovf_err = bench_ovf.communicate(timeout=15)
                eovf_out, eovf_err = echo_ovf.communicate(timeout=15)
            finally:
                for p_clean in (bench_ovf, echo_ovf):
                    if p_clean is not None and p_clean.poll() is None:
                        p_clean.kill()
                        p_clean.wait(timeout=5)
            self.assertEqual(bench_ovf.returncode, 0, msg=f"ovf bench failed: {ovf_err}\n{ovf_out}")
            self.assertEqual(echo_ovf.returncode, 0, msg=f"ovf echo failed: {eovf_err}\n{eovf_out}")
            rep_ovf = json.loads(ovf_out)
            self.assertEqual(rep_ovf["samples_succeeded"], 5)
            self.assertEqual(rep_ovf["errors"], 0)
            self.assertGreaterEqual(rep_ovf["drained_stale"], 16)

            # 3g. Consecutive-timeout early abort on dead peer (caps dead-peer wait at 16 timeouts)
            dead_shm = str(pathlib.Path(tmp) / "dead_peer.bin")
            subprocess.run([peer, "--dev", dead_shm, "--mode", "init", "--create"], check=True, capture_output=True)
            t_dead0 = time.monotonic()
            bench_dead = subprocess.run(
                [peer, "--dev", dead_shm, "--mode", "bench", "--samples", "40", "--timeout-ms", "10", "--poll-us", "500"],
                text=True,
                capture_output=True,
                timeout=15,
            )
            self.assertEqual(bench_dead.returncode, 1)
            rep_dead = json.loads(bench_dead.stdout)
            self.assertTrue(rep_dead["aborted_early"])
            self.assertEqual(rep_dead["errors"], 16)
            self.assertEqual(rep_dead["timeouts"], 16)
            self.assertEqual(rep_dead["samples_succeeded"], 0)
            self.assertLess(time.monotonic() - t_dead0, 5.0)

            # 3h. Non-zero --uio-map page offset preserves page 0 untouched (ACRN uio_ivshmem BAR2 map 1)
            uio_shm = pathlib.Path(tmp) / "uio_bar2_sim.bin"
            page_sz = mmap.PAGESIZE
            sentinel = b"BAR0_REGS_UNTOUCHED!"
            uio_shm.write_bytes(sentinel + b"\x00" * (page_sz - len(sentinel)))
            subprocess.run(
                [peer, "--dev", str(uio_shm), "--uio-map", "1", "--mode", "init"],
                check=True,
                capture_output=True,
            )
            echo_u1 = subprocess.Popen(
                [peer, "--dev", str(uio_shm), "--uio-map", "1", "--mode", "rtos-echo-loop", "--samples", "8", "--timeout-ms", "3000"],
                text=True,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
            )
            try:
                b_u1 = subprocess.run(
                    [peer, "--dev", str(uio_shm), "--uio-map", "1", "--mode", "bench", "--samples", "8", "--timeout-ms", "3000"],
                    text=True,
                    capture_output=True,
                    timeout=15,
                )
                echo_u1.communicate(timeout=10)
            finally:
                if echo_u1.poll() is None:
                    echo_u1.kill()
                    echo_u1.wait(timeout=5)
            self.assertEqual(b_u1.returncode, 0, msg=b_u1.stderr or b_u1.stdout)
            self.assertEqual(json.loads(b_u1.stdout)["samples_succeeded"], 8)
            self.assertEqual(uio_shm.read_bytes()[: len(sentinel)], sentinel)

            # 3i. Invalid CLI arguments must be rejected with exit code 2
            bad_invocations = [
                ["--dev", shm, "--mode", "bench", "--samples", "0"],
                ["--dev", shm, "--mode", "bench", "--samples", "-5"],
                ["--dev", shm, "--mode", "bench", "--samples", "16385"],
                ["--dev", shm, "--mode", "bench", "--samples", "abc"],
                ["--dev", shm, "--mode", "bench", "--timeout-ms", "0"],
                ["--dev", shm, "--mode", "bench", "--poll-us", "-1"],
                ["--dev", shm, "--mode", "bench", "--poll-us", "1000001"],
                ["--dev", shm, "--mode", "bench", "--warmup", "1025"],
                ["--dev", shm, "--mode", "bench", "--uio-map", "-1"],
                ["--dev", shm, "--mode", "bench", "--uio-map", "17"],
                ["--dev", shm, "--mode", "bench", "--seq", "-1"],
                ["--dev", shm, "--mode", "bench", "--samples"],
                ["--dev", shm, "--mode", "unknown_mode"],
            ]
            for extra in bad_invocations:
                bad_p = subprocess.run([peer, *extra], text=True, capture_output=True, timeout=15)
                self.assertEqual(bad_p.returncode, 2, msg=f"Expected rc=2 for {extra}, got {bad_p.returncode}")

    def test_04_hil_cast32a_acrn_hw_with_c_bench_and_legacy_fallback(self) -> None:
        deploy_flow.ensure_native_tools_built()
        peer = str(deploy_flow.LINUX_PEER_BIN)

        with tempfile.TemporaryDirectory(prefix="jana_acrn_hw_sim_") as tmp:
            shm = str(pathlib.Path(tmp) / "uio0_sim.bin")
            subprocess.run([peer, "--dev", shm, "--mode", "init", "--create"], check=True, capture_output=True)

            # 4a. acrn-hw with default pure-C c-bench (2 phases x 25 samples = 50 echoes)
            echo_hw = subprocess.Popen(
                [peer, "--dev", shm, "--mode", "rtos-echo-loop", "--samples", "50", "--timeout-ms", "10000"],
                text=True,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
            )
            try:
                rep_hw = hil_cast32a_stress.run_acrn_hw_stress(
                    uio_dev=shm,
                    samples=25,
                    cpu_workers=1,
                    mem_mb=2,
                    stress_cpus=None,
                    poll_us=0,
                    ivshmem_mode="c-bench",
                )
                echo_hw.communicate(timeout=15)
            finally:
                if echo_hw.poll() is None:
                    echo_hw.kill()
                    echo_hw.wait(timeout=5)

            self.assertTrue(rep_hw["overall_pass"], msg=json.dumps(rep_hw["invariants"], indent=2))
            self.assertEqual(rep_hw["target"], "acrn-hw")
            self.assertEqual(rep_hw["config"]["ivshmem_mode"], "c-bench")
            self.assertTrue(rep_hw["config"]["zero_fork_exec"])
            self.assertTrue(rep_hw["baseline"]["ivshmem"]["zero_fork_exec"])
            self.assertTrue(rep_hw["stressed"]["ivshmem"]["zero_fork_exec"])
            _assert_stats_consistent(
                self,
                rep_hw["baseline"]["ivshmem"]["latency_ns"],
                rep_hw["baseline"]["ivshmem"]["latency_us"],
                25,
            )
            _assert_stats_consistent(
                self,
                rep_hw["stressed"]["ivshmem"]["latency_ns"],
                rep_hw["stressed"]["ivshmem"]["latency_us"],
                25,
            )
            md = hil_cast32a_stress.render_markdown_report(rep_hw)
            self.assertIn("c-bench", md)
            self.assertIn("zero_fork_exec=True", md)
            self.assertIn("Jitter (us)", md)

            # 4b. acrn-hw backward-compatible legacy-fork fallback (2 phases x 3 samples = 6 echoes)
            echo_leg = subprocess.Popen(
                [peer, "--dev", shm, "--mode", "rtos-echo-loop", "--samples", "6", "--timeout-ms", "10000"],
                text=True,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
            )
            try:
                rep_leg = hil_cast32a_stress.run_acrn_hw_stress(
                    uio_dev=shm,
                    samples=3,
                    cpu_workers=0,
                    mem_mb=0,
                    stress_cpus=None,
                    ivshmem_mode="legacy-fork",
                )
                echo_leg.communicate(timeout=15)
            finally:
                if echo_leg.poll() is None:
                    echo_leg.kill()
                    echo_leg.wait(timeout=5)

            self.assertTrue(rep_leg["overall_pass"], msg=json.dumps(rep_leg["invariants"], indent=2))
            self.assertEqual(rep_leg["config"]["ivshmem_mode"], "legacy-fork")
            self.assertFalse(rep_leg["config"]["zero_fork_exec"])

            # 4c. acrn-hw high-volume (>1000 samples/phase) verifies disjoint Phase A/B seq_start & uio_map=1
            shm_u1 = str(pathlib.Path(tmp) / "uio1_sim.bin")
            subprocess.run([peer, "--dev", shm_u1, "--uio-map", "1", "--mode", "init", "--create"], check=True, capture_output=True)
            echo_hi = subprocess.Popen(
                [peer, "--dev", shm_u1, "--uio-map", "1", "--mode", "rtos-echo-loop", "--samples", "2200", "--timeout-ms", "10000"],
                text=True,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
            )
            try:
                rep_hi = hil_cast32a_stress.run_acrn_hw_stress(
                    uio_dev=shm_u1,
                    samples=1100,
                    cpu_workers=0,
                    mem_mb=0,
                    stress_cpus=None,
                    poll_us=0,
                    ivshmem_mode="c-bench",
                    uio_map=1,
                )
                echo_hi.communicate(timeout=15)
            finally:
                if echo_hi.poll() is None:
                    echo_hi.kill()
                    echo_hi.wait(timeout=5)
            self.assertTrue(rep_hi["overall_pass"], msg=json.dumps(rep_hi["invariants"], indent=2))
            self.assertEqual(rep_hi["config"]["uio_map"], 1)
            self.assertEqual(rep_hi["baseline"]["ivshmem"]["samples_succeeded"], 1100)
            self.assertEqual(rep_hi["stressed"]["ivshmem"]["samples_succeeded"], 1100)

            # 4d. CLI & API validation edge cases
            with self.assertRaises(ValueError):
                hil_cast32a_stress.run_acrn_hw_stress(uio_dev=shm, samples=0)
            with self.assertRaises(ValueError):
                hil_cast32a_stress.run_acrn_hw_stress(uio_dev=shm, samples=16385)
            with self.assertRaises(ValueError):
                hil_cast32a_stress.run_acrn_hw_stress(uio_dev=shm, samples=2, poll_us=-1)
            with self.assertRaises(ValueError):
                hil_cast32a_stress.run_acrn_hw_stress(uio_dev=shm, samples=2, poll_us=1000001)
            with self.assertRaises(ValueError):
                hil_cast32a_stress.run_acrn_hw_stress(uio_dev=shm, samples=2, uio_map=-1)
            with self.assertRaises(ValueError):
                hil_cast32a_stress.run_acrn_hw_stress(uio_dev=shm, samples=2, uio_map=17)
            with self.assertRaises(ValueError):
                hil_cast32a_stress.run_acrn_hw_stress(uio_dev=shm, samples=2, ivshmem_mode="invalid")

            for bad_cli in (
                ["--target", "qemu-live", "--samples", "0"],
                ["--target", "qemu-live", "--samples", "16385"],
                ["--target", "qemu-live", "--samples", "2", "--poll-us", "-1"],
                ["--target", "qemu-live", "--samples", "2", "--poll-us", "1000001"],
                ["--target", "acrn-hw", "--uio-dev", shm, "--samples", "2", "--uio-map", "-1"],
                ["--target", "acrn-hw", "--uio-dev", shm, "--samples", "2", "--uio-map", "17"],
            ):
                p = subprocess.run(
                    ["python3", str(SCRIPTS_DIR / "hil_cast32a_stress.py"), *bad_cli],
                    cwd=str(REPO_ROOT),
                    text=True,
                    capture_output=True,
                    timeout=30,
                )
                self.assertNotEqual(p.returncode, 0, msg=f"Expected failure for {bad_cli}")

    @unittest.skipUnless(
        shutil.which("qemu-system-x86_64") and shutil.which("grub-mkrescue"),
        "qemu-system-x86_64 and grub-mkrescue required",
    )
    def test_05_live_qemu_pure_c_bench_and_cast32a_integration(self) -> None:
        qemu_live.stop_qemu_live()
        deploy_flow.ensure_native_tools_built()
        peer = str(deploy_flow.LINUX_PEER_BIN)

        st = qemu_live.start_qemu_live(smp=2, force_rebuild=False)
        try:
            shm_path = str(st["shm_path"])
            bench_q = subprocess.run(
                [
                    peer,
                    "--dev",
                    shm_path,
                    "--mode",
                    "bench",
                    "--samples",
                    "40",
                    "--seq",
                    "3000",
                    "--type",
                    "12",
                    "--text",
                    "QLIVE",
                    "--poll-us",
                    "0",
                    "--timeout-ms",
                    "5000",
                ],
                cwd=str(REPO_ROOT),
                text=True,
                capture_output=True,
                timeout=60,
            )
            self.assertEqual(bench_q.returncode, 0, msg=f"QEMU bench failed:\n{bench_q.stderr}\n{bench_q.stdout}")
            rep_q = json.loads(bench_q.stdout)
            self.assertTrue(rep_q["zero_fork_exec"])
            self.assertEqual(rep_q["samples_succeeded"], 40)
            self.assertEqual(rep_q["errors"], 0)
            self.assertEqual(rep_q["timeouts"], 0)
            self.assertTrue(rep_q["rtos_hb_advanced"])
            _assert_stats_consistent(self, rep_q["latency_ns"], rep_q["latency_us"], 40)
            self.assertGreater(rep_q["latency_ns"]["p50"], 0)

            rep_hil = hil_cast32a_stress.run_qemu_live_stress(
                samples=16,
                cpu_workers=1,
                mem_mb=4,
                keep_qemu_running=False,
                poll_us=0,
                ivshmem_mode="c-bench",
            )
            self.assertTrue(rep_hil["overall_pass"], msg=json.dumps(rep_hil["invariants"], indent=2))
            self.assertEqual(rep_hil["config"]["ivshmem_mode"], "c-bench")
            self.assertTrue(rep_hil["config"]["zero_fork_exec"])
            self.assertEqual(rep_hil["baseline"]["ivshmem"]["measurement_mode"], "c-bench")
            self.assertEqual(rep_hil["stressed"]["ivshmem"]["measurement_mode"], "c-bench")
            self.assertTrue(rep_hil["baseline"]["ivshmem"]["zero_fork_exec"])
            self.assertTrue(rep_hil["stressed"]["ivshmem"]["zero_fork_exec"])
            _assert_stats_consistent(
                self,
                rep_hil["baseline"]["ivshmem"]["latency_ns"],
                rep_hil["baseline"]["ivshmem"]["latency_us"],
                16,
            )
            _assert_stats_consistent(
                self,
                rep_hil["stressed"]["ivshmem"]["latency_ns"],
                rep_hil["stressed"]["ivshmem"]["latency_us"],
                16,
            )
            self.assertTrue(rep_hil["stressed"]["wcet_rdtsc"]["valid"])
            self.assertTrue(rep_hil["invariants"]["scrub_ok"])
        finally:
            qemu_live.stop_qemu_live()


if __name__ == "__main__":
    unittest.main(verbosity=2)
