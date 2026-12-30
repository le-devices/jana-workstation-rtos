#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""
JANA RTOS Workstation — WP Contention-Free Scheduling, SDK MISRA/clang-tidy & Live QEMU Negative ELF64 Security (M13).
@req HLR-TSP-SPACE-002, HLR-SHELL-005, HLR-SAFE-004
@llr LLR-SLOT-001, LLR-SPACE-001
"""

from __future__ import annotations

import pathlib
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import unittest

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
SCRIPTS_DIR = REPO_ROOT / "scripts"
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))
if str(SCRIPTS_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPTS_DIR))

import build_and_verify  # noqa: E402
import jana_app_build  # noqa: E402
from ide import deploy_flow, qemu_live  # noqa: E402

SDK_LIB_SRCS = [
    "sdk/lib/jana_rt_crt0.c",
    "sdk/lib/jana_sdk_posix.c",
]
SDK_EXAMPLE_SRCS = [
    "sdk/examples/pid_controller/main.c",
    "sdk/examples/ivshmem_telemetry/main.c",
    "sdk/examples/mq_worker/main.c",
    "sdk/examples/wcet_jitter_bench/main.c",
]
SUPPRESSIONS_FILE = REPO_ROOT / "certification" / "verification" / "misra" / "cppcheck_suppressions.txt"
MISRA_JSON = REPO_ROOT / "certification" / "verification" / "misra" / "misra.json"


def _find_slot_entry(slots: list[dict], slot_id: int) -> dict:
    for entry in slots:
        if entry.get("id") == slot_id:
            return entry
    return {}


class TestM13SecurityAndSdkLint(unittest.TestCase):
    @classmethod
    def tearDownClass(cls) -> None:
        qemu_live.stop_qemu_live()

    def test_01_wp_schedule_isolates_heavy_modules(self) -> None:
        exclusive, parallel = build_and_verify.plan_wp_schedule(list(build_and_verify.VERIFIED_C_SOURCES))
        self.assertEqual(exclusive, ["shell/jana_shell.c", "posix/posix_ipc.c"])
        self.assertEqual(len(exclusive) + len(parallel), 15)
        self.assertEqual(set(exclusive).intersection(set(parallel)), set())
        self.assertEqual(set(exclusive).union(set(parallel)), set(build_and_verify.VERIFIED_C_SOURCES))

    def test_02_sdk_misra_and_clang_tidy_clean(self) -> None:
        if not shutil.which("cppcheck"):
            self.skipTest("cppcheck not installed")
        if not shutil.which("clang-tidy"):
            self.skipTest("clang-tidy not installed")

        with tempfile.TemporaryDirectory(prefix="jana_m13_sdk_cppcheck_") as tmpdir:
            base_cmd = [
                "cppcheck",
                "--enable=all",
                "--check-level=exhaustive",
                "--std=c11",
                "--platform=unix64",
                "--inline-suppr",
                "-D__CPPCHECK__",
                f"--cppcheck-build-dir={tmpdir}",
                "--error-exitcode=1",
                "-Isdk/include",
            ]
            if SUPPRESSIONS_FILE.exists() and MISRA_JSON.exists():
                base_cmd.extend([f"--suppressions-list={SUPPRESSIONS_FILE}", f"--addon={MISRA_JSON}"])
            else:
                base_cmd.extend(["--suppress=missingIncludeSystem", "--suppress=unusedFunction", "--suppress=unmatchedSuppression"])
            # Check SDK library TUs together
            p_lib = subprocess.run([*base_cmd, *SDK_LIB_SRCS], cwd=str(REPO_ROOT), text=True, capture_output=True, timeout=60)
            self.assertEqual(p_lib.returncode, 0, msg=f"cppcheck SDK lib failed:\n{p_lib.stdout}\n{p_lib.stderr}")

            # Check each example separately to avoid multi-TU misra-c2012-8.6 on jana_app_main
            for ex_src in SDK_EXAMPLE_SRCS:
                p_ex = subprocess.run([*base_cmd, ex_src], cwd=str(REPO_ROOT), text=True, capture_output=True, timeout=60)
                self.assertEqual(p_ex.returncode, 0, msg=f"cppcheck {ex_src} failed:\n{p_ex.stdout}\n{p_ex.stderr}")

        p_tidy = subprocess.run(
            ["clang-tidy", *SDK_LIB_SRCS, *SDK_EXAMPLE_SRCS, "--", "-std=c11", "-Isdk/include"],
            cwd=str(REPO_ROOT),
            text=True,
            capture_output=True,
            timeout=60,
        )
        self.assertEqual(p_tidy.returncode, 0, msg=f"clang-tidy SDK failed:\n{p_tidy.stdout}\n{p_tidy.stderr}")

    @unittest.skipUnless(
        shutil.which("qemu-system-x86_64") and shutil.which("grub-mkrescue"),
        "qemu-system-x86_64 and grub-mkrescue required",
    )
    def test_03_live_qemu_elf64_negative_security_rejection(self) -> None:
        sig0 = jana_app_build.build_and_sign_app(app_name="pid_controller", slot_id=0)
        sig1 = jana_app_build.build_and_sign_app(app_name="pid_controller", slot_id=1)
        elf0_bytes = pathlib.Path(sig0["elf_path"]).read_bytes()
        elf1_bytes = pathlib.Path(sig1["elf_path"]).read_bytes()

        qemu_live.stop_qemu_live()
        qemu_live.start_qemu_live(smp=2, force_rebuild=False)
        try:
            mode_maint = qemu_live.send_vuart_command("mode maint")
            self.assertIn("MAINTENANCE", mode_maint["output"])

            qemu_live.upload_raw_bytes_to_mailbox(0, elf0_bytes, int(sig0["integrity_tag_u64"]))
            inst0 = qemu_live.send_vuart_command("app install 0")
            self.assertIn("slot_pml4_loaded=OK", inst0["output"])
            qemu_live.send_vuart_command("app start 0")

            time.sleep(0.2)
            st_before = qemu_live.send_vuart_command("status")
            s0_before = _find_slot_entry(st_before.get("slots", []), 0)
            self.assertGreaterEqual(s0_before.get("steps", 0), 1)
            self.assertEqual(s0_before.get("faults", 1), 0)
            self.assertEqual(s0_before.get("faulted", 1), 0)

            # Attack A: Tampered integrity tag on valid Slot 1 ELF64
            qemu_live.upload_raw_bytes_to_mailbox(1, elf1_bytes, int(sig1["integrity_tag_u64"]) ^ 1)
            res_a = qemu_live.send_vuart_command("app install 1")
            self.assertNotIn("slot_pml4_loaded=OK", res_a["output"], msg=f"Attack A accepted: {res_a['output']}")

            # Attack B: Validly re-signed W+X segment (PF_R | PF_W | PF_X == 7)
            mut_wx = bytearray(elf1_bytes)
            e_phoff = struct.unpack_from("<Q", mut_wx, 32)[0]
            struct.pack_into("<I", mut_wx, e_phoff + 4, 7)
            wx_tag = int(deploy_flow.compute_elf64_integrity_tag(bytes(mut_wx))["integrity_tag_u64"])
            qemu_live.upload_raw_bytes_to_mailbox(1, bytes(mut_wx), wx_tag)
            res_b = qemu_live.send_vuart_command("app install 1")
            self.assertNotIn("slot_pml4_loaded=OK", res_b["output"], msg=f"Attack B accepted: {res_b['output']}")

            # Attack C: Cross-slot address invasion (valid Slot 0 ELF64 targeting 0x04001000 uploaded for Slot 1)
            qemu_live.upload_raw_bytes_to_mailbox(1, elf0_bytes, int(sig0["integrity_tag_u64"]))
            res_c = qemu_live.send_vuart_command("app install 1")
            self.assertNotIn("slot_pml4_loaded=OK", res_c["output"], msg=f"Attack C accepted: {res_c['output']}")

            # Attack D: Corrupted ELF magic
            mut_magic = bytearray(elf1_bytes)
            mut_magic[0:4] = b"\x00BAD"
            qemu_live.upload_raw_bytes_to_mailbox(1, bytes(mut_magic), int(sig1["integrity_tag_u64"]))
            res_d = qemu_live.send_vuart_command("app install 1")
            self.assertNotIn("slot_pml4_loaded=OK", res_d["output"], msg=f"Attack D accepted: {res_d['output']}")

            # Verify Slot 1 stayed empty/unloaded and Slot 0 kept advancing cleanly
            time.sleep(0.2)
            st_after = qemu_live.send_vuart_command("status")
            hm_after = qemu_live.send_vuart_command("hm")
            s0_after = _find_slot_entry(st_after.get("slots", []), 0)
            s1_after = _find_slot_entry(st_after.get("slots", []), 1)
            self.assertTrue(not s1_after or s1_after.get("state", 0) == 0, msg=f"Slot 1 unexpected state: {s1_after}")
            self.assertGreater(s0_after.get("steps", 0), s0_before.get("steps", 0))
            self.assertEqual(s0_after.get("faults", 1), 0)
            self.assertEqual(s0_after.get("faulted", 1), 0)
            self.assertIn("p0:s0/f0", hm_after["output"])
            self.assertIn("p1:s0/f0", hm_after["output"])

            # Clean shutdown and zero-remnant scrub
            qemu_live.send_vuart_command("app stop 0")
            uninst0 = qemu_live.send_vuart_command("app uninstall 0")
            self.assertIn("slot_hw_scrubbed=OK", uninst0["output"])
            mode_op = qemu_live.send_vuart_command("mode op")
            self.assertIn("OPERATIONAL", mode_op["output"])
        finally:
            qemu_live.stop_qemu_live()


if __name__ == "__main__":
    unittest.main(verbosity=2)
