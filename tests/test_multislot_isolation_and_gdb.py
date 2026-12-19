#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""
JANA RTOS Workstation — Multi-Slot #PF Fault Containment, Custom Editor App & Live QEMU GDB Attach Tests (Milestone 10).
@req HLR-TSP-SPACE-001, HLR-TSP-SPACE-002, HLR-SAFE-005, HLR-IDE-003, HLR-IDE-004
@llr LLR-SPACE-001, LLR-HM-001, LLR-IDE-007, LLR-IDE-008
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

CUSTOM_USER_APP = """\
#include <stdint.h>
#include "jana_sdk.h"

#define JANA_CUSTOM_HB_PREFIX 0x4355535400000000ULL /* "CUST" */

static uint32_t g_counter = 0U;

int jana_app_main(void)
{
    for (;;) {
        uint64_t word = JANA_CUSTOM_HB_PREFIX | (uint64_t)g_counter;
        g_counter += 1U;
        (void)jana_sys_heartbeat(word);
        jana_sys_yield();
    }
}
"""


def _http_json(url: str, method: str = "GET", payload: dict | None = None, timeout: float = 45.0) -> dict:
    data = json.dumps(payload).encode("utf-8") if payload is not None else None
    headers = {"Content-Type": "application/json"} if data is not None else {}
    req = urllib.request.Request(url, data=data, headers=headers, method=method)
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        return json.loads(resp.read().decode("utf-8"))


@unittest.skipUnless(
    shutil.which("qemu-system-x86_64") and shutil.which("grub-mkrescue"),
    "qemu-system-x86_64 and grub-mkrescue required",
)
class TestMultislotIsolationAndGdb(unittest.TestCase):
    @classmethod
    def tearDownClass(cls) -> None:
        qemu_live.stop_qemu_live()

    def test_01_multislot_sibling_invasion_pf_containment(self) -> None:
        qemu_live.stop_qemu_live()
        res = sdk_builder.run_multi_slot_isolation_proof(probe="sibling_invasion", keep_qemu_running=True)
        self.assertTrue(res["passed"], msg=json.dumps(res, indent=2))
        self.assertTrue(res["checks"]["loaded_ok"])
        self.assertTrue(res["checks"]["slot0_healthy"])
        self.assertTrue(res["checks"]["slot1_contained"])
        self.assertTrue(res["checks"]["cleanup_ok"])
        self.assertGreater(res["slot0_snap2"]["steps"], res["slot0_snap1"]["steps"])
        self.assertEqual(res["slot0_snap2"]["faulted"], 0)
        self.assertEqual(res["slot1_snap2"]["faulted"], 1)
        self.assertEqual(res["slot1_snap2"]["faults"], 1)
        self.assertIn("p0:s0/f0", res["hm_output"])
        self.assertIn("p1:s2/f1", res["hm_output"])
        self.assertIn("f=4", res["trace_output"])
        self.assertIn("last_p=1", res["trace_output"])

    def test_02_multislot_wx_write_violation_pf_containment(self) -> None:
        res = sdk_builder.run_multi_slot_isolation_proof(probe="wx_write_violation", keep_qemu_running=True)
        self.assertTrue(res["passed"], msg=json.dumps(res, indent=2))
        self.assertTrue(res["checks"]["slot0_healthy"])
        self.assertTrue(res["checks"]["slot1_contained"])
        self.assertTrue(res["checks"]["cleanup_ok"])
        self.assertGreater(res["slot0_snap2"]["steps"], res["slot0_snap1"]["steps"])
        self.assertEqual(res["slot1_snap2"]["faulted"], 1)
        self.assertEqual(res["slot1_snap2"]["faults"], 1)
        self.assertIn("p1:s2/f1", res["hm_output"])
        self.assertIn("f=4", res["trace_output"])
        self.assertIn("last_p=1", res["trace_output"])

    def test_03_custom_user_sdk_app_compile_and_live_run(self) -> None:
        res = sdk_builder.run_custom_app_in_qemu(
            app_name="custom_counter",
            source_code=CUSTOM_USER_APP,
            slot_id=0,
            run_seconds=0.25,
            keep_qemu_running=True,
        )
        self.assertTrue(res["passed"], msg=json.dumps(res, indent=2))
        m = res["live_metrics"]
        self.assertGreaterEqual(m.get("slot0_steps", 0), 1)
        self.assertEqual(m.get("slot0_faults", 0), 0)
        self.assertTrue(m.get("slot0_hb", "").lower().startswith("0x43555354"), msg=f"hb={m.get('slot0_hb')}")
        self.assertIn("slot_hw_scrubbed=OK", res["deploy"]["steps"]["uninstall"])

    def test_04_studio_http_isolation_custom_and_gdb_attach(self) -> None:
        srv = server.create_server("127.0.0.1", 0)
        port = srv.server_address[1]
        base = f"http://127.0.0.1:{port}"
        thread = threading.Thread(target=srv.serve_forever, daemon=True)
        thread.start()
        try:
            iso_res = _http_json(
                f"{base}/api/sdk/isolation-proof",
                method="POST",
                payload={"probe": "sibling_invasion", "keep_qemu_running": True},
            )
            self.assertTrue(iso_res["passed"], msg=json.dumps(iso_res, indent=2))

            cust_res = _http_json(
                f"{base}/api/sdk/custom-run",
                method="POST",
                payload={
                    "app_name": "http_custom_app",
                    "source_code": CUSTOM_USER_APP,
                    "slot_id": 0,
                    "run_seconds": 0.25,
                    "keep_qemu_running": True,
                },
            )
            self.assertTrue(cust_res["passed"], msg=json.dumps(cust_res, indent=2))
            self.assertTrue(cust_res["live_metrics"].get("slot0_hb", "").lower().startswith("0x43555354"))

            gdb_res = _http_json(
                f"{base}/api/debug/attach-qemu-live",
                method="POST",
                payload={"auto_start": True},
            )
            self.assertTrue(gdb_res["ok"], msg=json.dumps(gdb_res, indent=2))
            self.assertTrue(gdb_res["rip"].startswith("0x"))
            self.assertIn("gdb_available", gdb_res)
            self.assertIn("gdb_remote", gdb_res)
            self.assertIn("rip", gdb_res["registers_map"])
            self.assertIn("rsp", gdb_res["registers_map"])
            self.assertIn("rip_symbol", gdb_res)
        finally:
            srv.shutdown()
            srv.server_close()
            thread.join(timeout=3)


if __name__ == "__main__":
    unittest.main(verbosity=2)
