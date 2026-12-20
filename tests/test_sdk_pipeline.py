#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""
JANA RTOS Workstation — Ring 3 SDK (libjana-posix) & 1-Click Pipeline Tests (Milestone 9).
@req HLR-POSIX-001, HLR-SHELL-005, HLR-IDE-003, HLR-IDE-004
@llr LLR-SLOT-001, LLR-IDE-007
"""

from __future__ import annotations

import json
import pathlib
import shutil
import sys
import threading
import unittest
import urllib.request

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from ide import qemu_live, sdk_builder, server  # noqa: E402


def _http_json(url: str, method: str = "GET", payload: dict | None = None, timeout: float = 45.0) -> dict:
    data = json.dumps(payload).encode("utf-8") if payload is not None else None
    headers = {"Content-Type": "application/json"} if data is not None else {}
    req = urllib.request.Request(url, data=data, headers=headers, method=method)
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        return json.loads(resp.read().decode("utf-8"))


class TestSdkPipeline(unittest.TestCase):
    @classmethod
    def tearDownClass(cls) -> None:
        qemu_live.stop_qemu_live()

    def test_01_build_libjana_posix_and_all_examples(self) -> None:
        listing = sdk_builder.list_sdk_examples()
        names = [e["name"] for e in listing["examples"]]
        self.assertEqual(names, ["ivshmem_telemetry", "mq_worker", "pid_controller", "wcet_jitter_bench"])
        for app_name in names:
            res = sdk_builder.build_sdk_app(app_name=app_name, slot_id=0, run_static_check=True)
            self.assertTrue(res["ok"], msg=json.dumps(res, indent=2))
            sig = res["signed_image"]
            self.assertTrue(sig["slot_fit_ok"])
            self.assertEqual(sig["undefined_symbols"], 0)
            self.assertEqual(sig["simd_instructions"], 0)
            self.assertLessEqual(sig["elf_size"], 16384)

    @unittest.skipUnless(
        shutil.which("qemu-system-x86_64") and shutil.which("grub-mkrescue"),
        "qemu-system-x86_64 and grub-mkrescue required",
    )
    def test_02_one_click_pid_controller_live_qemu_and_rdtsc_timeline(self) -> None:
        qemu_live.stop_qemu_live()
        res = sdk_builder.run_one_click_pipeline(
            app_name="pid_controller",
            slot_id=0,
            run_seconds=0.3,
            keep_qemu_running=True,
        )
        self.assertTrue(res["passed"], msg=json.dumps(res, indent=2))
        m = res["live_metrics"]
        self.assertGreaterEqual(m.get("slot0_steps", 0), 1)
        self.assertEqual(m.get("slot0_faults", 0), 0)
        self.assertTrue(m.get("slot0_hb", "").lower().startswith("0x504944"), msg=f"hb={m.get('slot0_hb')}")
        tl = res["timeline"]
        self.assertGreaterEqual(len(tl), 1)
        self.assertTrue(any(e["tsc_delta"] > 0 for e in tl), msg=f"timeline={tl}")
        self.assertIn("slot_hw_scrubbed=OK", res["deploy"]["steps"]["uninstall"])

    @unittest.skipUnless(
        shutil.which("qemu-system-x86_64") and shutil.which("grub-mkrescue"),
        "qemu-system-x86_64 and grub-mkrescue required",
    )
    def test_03_one_click_telemetry_and_mq_worker_live_qemu(self) -> None:
        for app_name, expected_prefix in [
            ("ivshmem_telemetry", "0x54454c"),
            ("mq_worker", "0x4d5157"),
        ]:
            res = sdk_builder.run_one_click_pipeline(
                app_name=app_name,
                slot_id=0,
                run_seconds=0.3,
                keep_qemu_running=True,
            )
            self.assertTrue(res["passed"], msg=f"{app_name}: {json.dumps(res, indent=2)}")
            m = res["live_metrics"]
            self.assertGreaterEqual(m.get("slot0_steps", 0), 1)
            self.assertEqual(m.get("slot0_faults", 0), 0)
            self.assertTrue(
                m.get("slot0_hb", "").lower().startswith(expected_prefix),
                msg=f"{app_name} hb={m.get('slot0_hb')} expected prefix {expected_prefix}",
            )

    @unittest.skipUnless(
        shutil.which("qemu-system-x86_64") and shutil.which("grub-mkrescue"),
        "qemu-system-x86_64 and grub-mkrescue required",
    )
    def test_04_studio_http_sdk_and_one_click_api(self) -> None:
        srv = server.create_server("127.0.0.1", 0)
        port = srv.server_address[1]
        base = f"http://127.0.0.1:{port}"
        thread = threading.Thread(target=srv.serve_forever, daemon=True)
        thread.start()
        try:
            ex = _http_json(f"{base}/api/sdk/examples")
            self.assertTrue(ex["ok"])
            self.assertEqual(len(ex["examples"]), 4)

            bld = _http_json(f"{base}/api/sdk/build", method="POST", payload={"app": "pid_controller", "slot_id": 0})
            self.assertTrue(bld["ok"])

            oc = _http_json(
                f"{base}/api/sdk/one-click",
                method="POST",
                payload={"app": "pid_controller", "slot_id": 0, "run_seconds": 0.25, "keep_qemu_running": True},
            )
            self.assertTrue(oc["passed"])
            self.assertGreaterEqual(len(oc["timeline"]), 1)

            tl = _http_json(f"{base}/api/qemu/live/timeline")
            self.assertTrue(tl["ok"])
            self.assertGreaterEqual(len(tl["entries"]), 1)
        finally:
            srv.shutdown()
            srv.server_close()
            thread.join(timeout=3)


if __name__ == "__main__":
    unittest.main(verbosity=2)
