#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""
JANA RTOS Workstation — Live End-to-End QEMU Verification Suite (Milestone 8).
@req HLR-SYS-001, HLR-SYS-002, HLR-MC-004, HLR-IPC-002, HLR-IPC-003, HLR-SHELL-003, HLR-SHELL-005, HLR-IDE-003, HLR-IDE-004
@llr LLR-BOOT-002, LLR-SMP-001, LLR-IVSHMEM-003, LLR-IDE-007, LLR-IDE-008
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

from ide import qemu_live, server  # noqa: E402


def _http_json(url: str, method: str = "GET", payload: dict | None = None, timeout: float = 30.0) -> dict:
    data = json.dumps(payload).encode("utf-8") if payload is not None else None
    headers = {"Content-Type": "application/json"} if data is not None else {}
    req = urllib.request.Request(url, data=data, headers=headers, method=method)
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        return json.loads(resp.read().decode("utf-8"))


@unittest.skipUnless(
    shutil.which("qemu-system-x86_64") and shutil.which("grub-mkrescue"),
    "qemu-system-x86_64 and grub-mkrescue required",
)
class TestQemuLiveE2E(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        qemu_live.stop_qemu_live()
        cls.boot_status = qemu_live.start_qemu_live(smp=2, force_rebuild=False)

    @classmethod
    def tearDownClass(cls) -> None:
        qemu_live.stop_qemu_live()

    def test_01_live_qemu_boot_smp_and_vuart_shell(self) -> None:
        st = self.boot_status
        self.assertTrue(st["running"])
        self.assertTrue(st["selftest_pass"])
        self.assertTrue(st["smp_ap_live"])
        self.assertTrue(st["spsc_rt_ok"])
        self.assertTrue(st["ivshmem_bar2_ok"])

        for cmd, expected in [
            ("help", "cmds:"),
            ("status", "smp_online=2"),
            ("cores", "cores="),
            ("hm", "hm:"),
            ("power", "power:"),
            ("memmap", "memmap:"),
            ("ipc", "ipc:"),
        ]:
            res = qemu_live.send_vuart_command(cmd)
            self.assertTrue(res["ok"])
            self.assertIn(expected, res["output"], msg=f"cmd={cmd} output={res['output']}")
            if cmd == "status":
                self.assertGreaterEqual(res["metrics"].get("ap1_ticks", 0), 1)
                self.assertEqual(res["metrics"].get("ivshmem"), "LIVE")

    def test_02_live_ivshmem_linux_to_qemu_rtos(self) -> None:
        res = qemu_live.exchange_ivshmem_live(message_text="E2E_LIVE_IPC_OK", seq=303, msg_type=11)
        self.assertTrue(res["passed"], msg=json.dumps(res, indent=2))
        self.assertEqual(res["received_text"], "ACK:E2E_LIVE_IPC_OK")
        self.assertGreater(res["rtos_hb_after"], res["rtos_hb_before"])

    def test_03_live_ring3_elf64_deploy_exec_preempt_and_scrub(self) -> None:
        res = qemu_live.deploy_elf_to_live_qemu(slot_id=0, app_name="e2e_r3", run_seconds=0.3)
        self.assertTrue(res["passed"], msg=json.dumps(res, indent=2))
        m = res["live_metrics"]
        self.assertGreaterEqual(m.get("slot0_steps", 0), 1)
        self.assertEqual(m.get("slot0_faults", 0), 0)
        self.assertIn("slot_pml4_loaded=OK", res["steps"]["install"])
        self.assertIn("slot_hw_scrubbed=OK", res["steps"]["uninstall"])
        self.assertTrue(m.get("slot0_hb", "0x0").startswith("0x4a414e41") or int(m.get("slot0_hb", "0x0"), 16) >= 0x4A414E41)

    def test_04_gdb_stub_rsp_live_qemu(self) -> None:
        res = qemu_live.probe_gdb_stub(timeout_s=5.0)
        self.assertTrue(res["ok"], msg=json.dumps(res, indent=2))
        self.assertTrue(res["registers_hex_preview"].startswith("+$") or "$" in res["registers_hex_preview"])

    def test_05_studio_http_api_qemu_live_e2e(self) -> None:
        srv = server.create_server("127.0.0.1", 0)
        port = srv.server_address[1]
        base = f"http://127.0.0.1:{port}"
        thread = threading.Thread(target=srv.serve_forever, daemon=True)
        thread.start()
        try:
            st = _http_json(f"{base}/api/qemu/live/status")
            self.assertTrue(st["running"])
            self.assertTrue(st["smp_ap_live"])

            sh = _http_json(f"{base}/api/qemu/live/shell", method="POST", payload={"cmd": "status"})
            self.assertTrue(sh["ok"])
            self.assertEqual(sh["metrics"]["ivshmem"], "LIVE")

            ipc = _http_json(f"{base}/api/qemu/live/ivshmem", method="POST", payload={"message": "HTTP_LIVE_PING"})
            self.assertTrue(ipc["passed"])
            self.assertEqual(ipc["received_text"], "ACK:HTTP_LIVE_PING")

            gdb = _http_json(f"{base}/api/qemu/live/gdb-probe", method="POST", payload={})
            self.assertTrue(gdb["ok"])

            stopped = _http_json(f"{base}/api/qemu/live/stop", method="POST", payload={})
            self.assertFalse(stopped["running"])
        finally:
            srv.shutdown()
            srv.server_close()
            thread.join(timeout=3)


if __name__ == "__main__":
    unittest.main(verbosity=2)
