#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""
JANA RTOS Workstation — JANA Studio v4 Test Suite (Milestone 14):
  1. New Ring 3 App Wizard (zero-heap, zero-FPU, MISRA C:2012 + clang-tidy, no disk pollution)
  2. Live RDTSC Jitter SVG Visualizer (stats + multi-slot XML-valid SVG + edge cases)
  3. Live Multi-Slot 0..3 Telemetry Board (concurrent Slots 0/1/2/3 + HM status)
  4. Export Session Report JSON + SHA-256 tamper detection
@req HLR-IDE-001, HLR-IDE-003, HLR-IDE-004, HLR-POSIX-001, HLR-SAFE-005
@llr LLR-IDE-007, LLR-IDE-008, LLR-SLOT-001, LLR-HM-001
"""

from __future__ import annotations

import json
import pathlib
import shutil
import sys
import tempfile
import threading
import time
import unittest
import urllib.request
import xml.etree.ElementTree as ET

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
SCRIPTS_DIR = REPO_ROOT / "scripts"
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))
if str(SCRIPTS_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPTS_DIR))

import jana_app_build  # noqa: E402
from ide import qemu_live, sdk_builder, server, studio_v4  # noqa: E402


def _http_req(
    url: str,
    method: str = "GET",
    payload: dict | None = None,
    timeout: float = 60.0,
) -> tuple[int, dict[str, str], bytes]:
    data = json.dumps(payload).encode("utf-8") if payload is not None else None
    headers = {"Content-Type": "application/json"} if data is not None else {}
    req = urllib.request.Request(url, data=data, headers=headers, method=method)
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        return resp.status, dict(resp.headers.items()), resp.read()


def _http_json(url: str, method: str = "GET", payload: dict | None = None, timeout: float = 60.0) -> dict:
    _, _, raw = _http_req(url, method=method, payload=payload, timeout=timeout)
    return json.loads(raw.decode("utf-8"))


class TestM14StudioV4(unittest.TestCase):
    @classmethod
    def tearDownClass(cls) -> None:
        qemu_live.stop_qemu_live()

    def test_01_wizard_templates_misra_clang_tidy_build_and_no_disk_pollution(self) -> None:
        sdk_examples_before = sorted(str(p.relative_to(REPO_ROOT)) for p in jana_app_build.SDK_EXAMPLES.rglob("*"))
        tpl_info = studio_v4.list_wizard_templates()
        self.assertTrue(tpl_info["ok"])
        tpl_ids = [t["id"] for t in tpl_info["templates"]]
        self.assertEqual(
            set(tpl_ids),
            {"periodic_heartbeat", "pid_loop", "mq_pipeline", "wcet_probe"},
        )

        for slot_id, tpl_id in enumerate(tpl_ids):
            gen = studio_v4.generate_ring3_app_template(
                app_name=f"m14_wiz_{tpl_id}",
                template=tpl_id,
                slot_id=slot_id,
                hb_tag=f"W{slot_id}T{slot_id}",
                save_to_disk=False,
                run_lint=True,
            )
            self.assertTrue(gen["ok"], msg=f"Template {tpl_id} lint failed: {json.dumps(gen.get('lint'), indent=2)}")
            self.assertFalse(gen["saved_to_disk"])
            self.assertIn("SPDX-License-Identifier: Apache-2.0", gen["source_code"])
            self.assertIn("int jana_app_main(void)", gen["source_code"])
            lint = gen["lint"]
            self.assertEqual(lint["heap_violations"], [])
            self.assertEqual(lint["fpu_violations"], [])
            if shutil.which("cppcheck"):
                self.assertTrue(lint["cppcheck_ok"], msg=lint["cppcheck_output"])
            if shutil.which("clang-tidy"):
                self.assertTrue(lint["clang_tidy_ok"], msg=lint["clang_tidy_output"])

            # Freestanding compile, link against libjana-posix.a, 0 SIMD/FPU, W^X sign for each slot 0..3
            built = sdk_builder.build_custom_sdk_source(
                app_name=f"m14_wiz_{tpl_id}",
                source_code=gen["source_code"],
                slot_id=slot_id,
                run_static_check=True,
            )
            self.assertTrue(built["ok"], msg=f"Build failed for {tpl_id} on slot {slot_id}: {built}")
            sig = built["signed_image"]
            self.assertTrue(sig["slot_fit_ok"])
            self.assertEqual(sig["undefined_symbols"], 0)
            self.assertEqual(sig["simd_instructions"], 0)
            self.assertTrue(sig["wx_verified"])

        # sdk/examples/ must remain completely unpolluted on disk
        sdk_examples_after = sorted(str(p.relative_to(REPO_ROOT)) for p in jana_app_build.SDK_EXAMPLES.rglob("*"))
        self.assertEqual(sdk_examples_before, sdk_examples_after)

        # No cppcheck .dump files leaked anywhere in repository
        dumps = list(REPO_ROOT.rglob("*.dump"))
        self.assertEqual(dumps, [], msg=f"Unexpected .dump files found: {dumps}")

    def test_02_wizard_validation_and_negative_lint(self) -> None:
        for bad_name in ("", "../escape", "bad space", "a" * 60):
            with self.assertRaises(ValueError):
                studio_v4.generate_ring3_app_template(app_name=bad_name)
        with self.assertRaises(ValueError):
            studio_v4.generate_ring3_app_template(app_name="ok_app", template="no_such_template")
        for bad_slot in (-1, 4, 9, True, False):
            with self.assertRaises(ValueError):
                studio_v4.generate_ring3_app_template(app_name="ok_app", slot_id=bad_slot)
        for bad_tag in ("TOOLONG", "A B", "X!"):
            with self.assertRaises(ValueError):
                studio_v4.generate_ring3_app_template(app_name="ok_app", hb_tag=bad_tag)
        for ov in (False, True):
            with self.assertRaises(ValueError):
                studio_v4.generate_ring3_app_template(
                    app_name="pid_controller",
                    save_to_disk=True,
                    overwrite=ov,
                )

        # Isolated save_to_disk=True happy path, duplicate protection & overwrite=True
        orig_sdk_examples = jana_app_build.SDK_EXAMPLES
        try:
            with tempfile.TemporaryDirectory(prefix="jana_m14_save_") as tmp_dir:
                jana_app_build.SDK_EXAMPLES = pathlib.Path(tmp_dir)
                saved = studio_v4.generate_ring3_app_template(
                    app_name="wiz_saved_app",
                    template="periodic_heartbeat",
                    slot_id=0,
                    save_to_disk=True,
                    overwrite=False,
                    run_lint=False,
                )
                self.assertTrue(saved["saved_to_disk"])
                self.assertEqual(saved["saved_path"], "sdk/examples/wiz_saved_app/main.c")
                disk_file = pathlib.Path(tmp_dir) / "wiz_saved_app" / "main.c"
                self.assertTrue(disk_file.exists())
                self.assertIn("int jana_app_main(void)", disk_file.read_text(encoding="utf-8"))

                with self.assertRaises(ValueError):
                    studio_v4.generate_ring3_app_template(
                        app_name="wiz_saved_app",
                        save_to_disk=True,
                        overwrite=False,
                    )
                overwritten = studio_v4.generate_ring3_app_template(
                    app_name="wiz_saved_app",
                    template="pid_loop",
                    save_to_disk=True,
                    overwrite=True,
                    run_lint=False,
                )
                self.assertTrue(overwritten["saved_to_disk"])
                self.assertIn("jana_rt_pid_step", disk_file.read_text(encoding="utf-8"))
        finally:
            jana_app_build.SDK_EXAMPLES = orig_sdk_examples

        # Build failure with run_lint=False must not fabricate running=True or clobber telemetry
        qemu_live.stop_qemu_live()
        sentinel_snap = studio_v4.build_telemetry_snapshot(running=False)
        studio_v4.record_session_run("sentinel", "sentinel_app", 0, True, telemetry_snapshot=sentinel_snap)
        broken_res = studio_v4.run_wizard_app_in_qemu(
            app_name="broken_c_app",
            source_code="int jana_app_main(void) { SYNTAX ERROR HERE !!! }",
            slot_id=0,
            run_lint=False,
            keep_qemu_running=False,
        )
        self.assertFalse(broken_res["ok"])
        self.assertFalse(broken_res["passed"])
        self.assertEqual(broken_res["stage"], "build_check")
        self.assertIsNone(broken_res["telemetry"])
        self.assertIs(studio_v4._LAST_RUN_TELEMETRY, sentinel_snap)

        bad_src = (
            "/* SPDX-License-Identifier: Apache-2.0 */\n"
            "#include \"jana_sdk.h\"\n"
            "int jana_app_main(void) {\n"
            "    double bad_fpu = 1.5;\n"
            "    void *p = malloc(32);\n"
            "    (void)bad_fpu;\n"
            "    (void)p;\n"
            "    return 0;\n"
            "}\n"
        )
        bad_lint = studio_v4.lint_ring3_source(bad_src, app_name="bad_app")
        self.assertFalse(bad_lint["ok"])
        self.assertIn("malloc", bad_lint["heap_violations"])
        self.assertIn("double", bad_lint["fpu_violations"])

    def test_03_rdtsc_stats_and_svg_visualizer_edge_cases(self) -> None:
        # Empty case
        empty_stats = studio_v4.compute_rdtsc_stats([])
        self.assertEqual(empty_stats["count"], 0)
        self.assertFalse(empty_stats["has_samples"])
        self.assertEqual(empty_stats["jitter_cycles"], 0)
        empty_svg = studio_v4.render_rdtsc_jitter_svg([], stats=empty_stats)
        root_empty = ET.fromstring(empty_svg)
        self.assertTrue(root_empty.tag.endswith("svg"))
        self.assertIn("No RDTSC timeline samples", empty_svg)

        # Single-sample case
        one_entries = [{"slot_id": 2, "steps": 1, "yields": 1, "preempts": 0, "tsc_delta": 4200, "hb_word": "0x5732"}]
        one_stats = studio_v4.compute_rdtsc_stats(one_entries)
        self.assertEqual(one_stats["count"], 1)
        self.assertTrue(one_stats["has_samples"])
        self.assertEqual(one_stats["min_cycles"], 4200)
        self.assertEqual(one_stats["avg_cycles"], 4200.0)
        self.assertEqual(one_stats["p50_cycles"], 4200)
        self.assertEqual(one_stats["p99_cycles"], 4200)
        self.assertEqual(one_stats["max_cycles"], 4200)
        self.assertEqual(one_stats["jitter_cycles"], 0)
        one_svg = studio_v4.render_rdtsc_jitter_svg(one_entries, stats=one_stats)
        ET.fromstring(one_svg)
        self.assertIn('data-slot="2"', one_svg)
        self.assertIn(studio_v4.SLOT_COLORS[2], one_svg)

        # Zero-cycle edge case (no division by zero, bar sits ON X-axis, never below)
        zero_entries = [{"slot_id": 0, "steps": 1, "yields": 0, "preempts": 0, "tsc_delta": 0, "hb_word": "0x0"}]
        zero_svg = studio_v4.render_rdtsc_jitter_svg(zero_entries)
        root_zero = ET.fromstring(zero_svg)
        zero_bars = [el for el in root_zero.iter() if el.attrib.get("class") == "rdtsc-bar"]
        self.assertEqual(len(zero_bars), 1)
        self.assertLessEqual(
            float(zero_bars[0].attrib["y"]) + float(zero_bars[0].attrib["height"]),
            176.05,
            msg="Zero-cycle bar must not render below X-axis (y=176)",
        )

        # Malformed / None entries must be skipped cleanly without crashing
        malformed = [
            "not_a_dict",
            {"slot_id": 0, "tsc_delta": None},
            {"slot_id": None, "tsc_delta": 250},
            {"slot_id": 1, "tsc_delta": 750},
        ]
        mstats = studio_v4.compute_rdtsc_stats(malformed)  # type: ignore[arg-type]
        self.assertEqual(mstats["count"], 2)
        self.assertEqual(mstats["min_cycles"], 250)
        self.assertEqual(mstats["max_cycles"], 750)
        msvg = studio_v4.render_rdtsc_jitter_svg(malformed, stats=mstats)  # type: ignore[arg-type]
        root_m = ET.fromstring(msvg)
        self.assertEqual(len([el for el in root_m.iter() if el.attrib.get("class") == "rdtsc-bar"]), 2)

        # High-density (300 samples) chart: zero bar overlap and bars stay inside [pad_l, pad_l + chart_w]
        dense = [{"slot_id": i % 4, "tsc_delta": 100 + (i % 50)} for i in range(300)]
        dense_svg = studio_v4.render_rdtsc_jitter_svg(dense)
        root_dense = ET.fromstring(dense_svg)
        dense_bars = [el for el in root_dense.iter() if el.attrib.get("class") == "rdtsc-bar"]
        self.assertEqual(len(dense_bars), 300)
        xs = [float(el.attrib["x"]) for el in dense_bars]
        ws = [float(el.attrib["width"]) for el in dense_bars]
        self.assertGreaterEqual(min(xs), 64.0)
        self.assertLessEqual(max(x + w for x, w in zip(xs, ws)), 644.05)
        for i in range(len(xs) - 1):
            self.assertLessEqual(xs[i] + ws[i], xs[i + 1] + 0.02, msg=f"Bar overlap at index {i}")

        # Multi-slot distribution
        multi = [
            {"slot_id": 0, "steps": 1, "yields": 1, "preempts": 0, "tsc_delta": 1000, "hb_word": "0x5049440000000001"},
            {"slot_id": 1, "steps": 2, "yields": 2, "preempts": 0, "tsc_delta": 2000, "hb_word": "0x4d51570000000002"},
            {"slot_id": 2, "steps": 3, "yields": 3, "preempts": 1, "tsc_delta": 3000, "hb_word": "0x54454c0000000003"},
            {"slot_id": 3, "steps": 4, "yields": 4, "preempts": 1, "tsc_delta": 9000, "hb_word": "0x5743000000000004"},
            {"slot_id": 0, "steps": 5, "yields": 5, "preempts": 1, "tsc_delta": 5000, "hb_word": "0x5049440000000005"},
        ]
        ms = studio_v4.compute_rdtsc_stats(multi)
        self.assertEqual(ms["count"], 5)
        self.assertEqual(ms["min_cycles"], 1000)
        self.assertEqual(ms["avg_cycles"], 4000.0)
        self.assertEqual(ms["p50_cycles"], 3000)
        self.assertEqual(ms["p99_cycles"], 9000)
        self.assertEqual(ms["max_cycles"], 9000)
        self.assertEqual(ms["jitter_cycles"], 8000)
        self.assertEqual(set(ms["by_slot"].keys()), {"0", "1", "2", "3"})
        multi_svg = studio_v4.render_rdtsc_jitter_svg(multi, stats=ms)
        ET.fromstring(multi_svg)
        for sid in range(4):
            self.assertIn(f'data-slot="{sid}"', multi_svg)
            self.assertIn(studio_v4.SLOT_COLORS[sid], multi_svg)
        self.assertIn("p50", multi_svg)
        self.assertIn("p99", multi_svg)

    def test_04_hm_parser_hb_decoder_and_offline_board(self) -> None:
        hm = studio_v4.parse_hm_output("hm: safe=0 hb=0 p0:s0/f0 p1:s2/f1 p2:s0/f0 p3:s3/f2\n")
        self.assertFalse(hm["safe_mode"])
        self.assertEqual(hm["hb_state_name"], "ONLINE")
        self.assertEqual(hm["partitions"][0]["state_name"], "HEALTHY")
        self.assertEqual(hm["partitions"][1]["state_name"], "STOPPED")
        self.assertEqual(hm["partitions"][1]["faults"], 1)
        self.assertEqual(hm["partitions"][3]["state_name"], "ISOLATED")
        self.assertEqual(hm["partitions"][3]["faults"], 2)

        self.assertEqual(studio_v4.decode_hb_ascii("0x50494400000003e8"), "PID")
        self.assertEqual(studio_v4.decode_hb_ascii("0x57431000000009c0"), "WC")
        self.assertEqual(studio_v4.decode_hb_ascii("0x57495a3100000001"), "WIZ1")
        self.assertEqual(studio_v4.decode_hb_ascii("0x0000000000000000"), "")
        self.assertEqual(studio_v4.decode_hb_ascii("invalid"), "")

        qemu_live.stop_qemu_live()
        offline = studio_v4.get_live_telemetry_board()
        self.assertTrue(offline["ok"])
        self.assertFalse(offline["running"])
        self.assertEqual([s["slot_id"] for s in offline["slots"]], [0, 1, 2, 3])
        for slot in offline["slots"]:
            self.assertEqual(slot["state_name"], "EMPTY")
            self.assertFalse(slot["faulted"])
        ET.fromstring(offline["rdtsc_svg"])

    @unittest.skipUnless(
        shutil.which("qemu-system-x86_64") and shutil.which("grub-mkrescue"),
        "qemu-system-x86_64 and grub-mkrescue required",
    )
    def test_05_live_qemu_wizard_multislot_0_to_3_board_and_session_report_http(self) -> None:
        sdk_examples_before = sorted(str(p.relative_to(REPO_ROOT)) for p in jana_app_build.SDK_EXAMPLES.rglob("*"))
        qemu_live.stop_qemu_live()

        srv = server.create_server("127.0.0.1", 0)
        port = srv.server_address[1]
        base = f"http://127.0.0.1:{port}"
        thread = threading.Thread(target=srv.serve_forever, daemon=True)
        thread.start()
        try:
            # 1. Verify Studio v4 static UI serves cleanly with all M14 widgets
            st_html, _, raw_html = _http_req(f"{base}/")
            self.assertEqual(st_html, 200)
            html_txt = raw_html.decode("utf-8")
            for elem_id in (
                "panel-ring3-wizard",
                "panel-rdtsc-visualizer",
                "panel-multislot-board",
                "btn-wiz-load-editor",
                "btn-wiz-run",
                "rdtsc-jitter-svg",
                "slot-board-grid",
                "btn-export-session-report",
            ):
                self.assertIn(elem_id, html_txt, msg=f"Missing UI element {elem_id} in index.html")

            # 2. Wizard HTTP generate (no disk pollution) + 1-click live QEMU run on Slot 1
            tpls = _http_json(f"{base}/api/studio/wizard/templates")
            self.assertEqual(len(tpls["templates"]), 4)

            gen = _http_json(
                f"{base}/api/studio/wizard/generate",
                method="POST",
                payload={
                    "app_name": "studio_v4_demo",
                    "template": "pid_loop",
                    "slot_id": 1,
                    "hb_tag": "WIZ1",
                    "save_to_disk": False,
                    "run_lint": True,
                },
            )
            self.assertTrue(gen["ok"])
            self.assertFalse(gen["saved_to_disk"])

            # Verify /api/studio/wizard/lint (positive + negative) and rejected /api/studio/wizard/run on bad source
            lint_ok_http = _http_json(
                f"{base}/api/studio/wizard/lint",
                method="POST",
                payload={"app_name": "studio_v4_demo", "source_code": gen["source_code"]},
            )
            self.assertTrue(lint_ok_http["ok"])
            lint_bad_http = _http_json(
                f"{base}/api/studio/wizard/run",
                method="POST",
                payload={
                    "app_name": "bad_heap_app",
                    "source_code": '#include "jana_sdk.h"\nint jana_app_main(void) { void *p = malloc(8); (void)p; return 0; }\n',
                    "slot_id": 0,
                    "run_lint": True,
                },
            )
            self.assertFalse(lint_bad_http["ok"])
            self.assertFalse(lint_bad_http["passed"])
            self.assertEqual(lint_bad_http["stage"], "lint")

            # Concurrent telemetry polling while wizard 1-click deploys on Slot 1
            poll_errors: list[str] = []
            poll_count = [0]
            poll_stop = threading.Event()

            def _bg_poller() -> None:
                while not poll_stop.is_set():
                    try:
                        snap = _http_json(f"{base}/api/qemu/live/telemetry", timeout=15.0)
                        if not snap.get("ok") or len(snap.get("slots", [])) != 4:
                            poll_errors.append(f"invalid_snap:{snap}")
                        poll_count[0] += 1
                    except Exception as exc:
                        poll_errors.append(f"{type(exc).__name__}:{exc}")
                    time.sleep(0.1)

            poller_th = threading.Thread(target=_bg_poller, daemon=True)
            poller_th.start()
            try:
                wiz_run = _http_json(
                    f"{base}/api/studio/wizard/run",
                    method="POST",
                    payload={
                        "app_name": "studio_v4_demo",
                        "template": "pid_loop",
                        "slot_id": 1,
                        "hb_tag": "WIZ1",
                        "run_seconds": 0.25,
                        "keep_qemu_running": True,
                        "run_lint": True,
                    },
                )
            finally:
                poll_stop.set()
                poller_th.join(timeout=5)
            self.assertEqual(poll_errors, [], msg=f"Concurrent telemetry poll errors: {poll_errors}")
            self.assertGreaterEqual(poll_count[0], 1)
            self.assertTrue(wiz_run["passed"], msg=json.dumps(wiz_run, indent=2))
            self.assertFalse(wiz_run["saved_to_disk"])
            self.assertEqual(wiz_run["slot_id"], 1)
            self.assertGreaterEqual(wiz_run["slot_metrics"].get("steps", 0), 1)
            self.assertEqual(wiz_run["slot_metrics"].get("faults", 1), 0)
            self.assertTrue(wiz_run["slot_metrics"].get("hb", "").lower().startswith("0x57495a31"))
            self.assertGreaterEqual(wiz_run["rdtsc_stats"]["count"], 1)
            self.assertGreater(wiz_run["rdtsc_stats"]["max_cycles"], 0)
            ET.fromstring(wiz_run["rdtsc_svg"])
            self.assertIn('data-slot="1"', wiz_run["rdtsc_svg"])

            # 3. Live Multi-Slot 0..3 Telemetry Board with concurrent Slots 0, 1 (#PF contained), 2 (wizard), 3 (EMPTY)
            sig0 = jana_app_build.build_and_sign_app(app_name="pid_controller", slot_id=0)
            probe_src = REPO_ROOT / "sdk" / "fault_probes" / "sibling_invasion.c"
            sig1 = jana_app_build.build_and_sign_app(app_name="sibling_invasion", slot_id=1, src_path=probe_src)
            gen2 = studio_v4.generate_ring3_app_template(
                app_name="slot2_hb",
                template="periodic_heartbeat",
                slot_id=2,
                hb_tag="SLT2",
                save_to_disk=False,
                run_lint=False,
            )
            built2 = sdk_builder.build_custom_sdk_source(
                app_name="slot2_hb",
                source_code=gen2["source_code"],
                slot_id=2,
                run_static_check=False,
            )
            sig2 = built2["signed_image"]

            qemu_live.send_vuart_command("mode maint")
            qemu_live.upload_elf_to_mailbox(0, sig0["elf_path"], sig0["integrity_tag_u64"])
            self.assertIn("slot_pml4_loaded=OK", qemu_live.send_vuart_command("app install 0")["output"])
            qemu_live.upload_elf_to_mailbox(1, sig1["elf_path"], sig1["integrity_tag_u64"])
            self.assertIn("slot_pml4_loaded=OK", qemu_live.send_vuart_command("app install 1")["output"])
            qemu_live.upload_elf_to_mailbox(2, sig2["elf_path"], sig2["integrity_tag_u64"])
            self.assertIn("slot_pml4_loaded=OK", qemu_live.send_vuart_command("app install 2")["output"])

            qemu_live.send_vuart_command("app start 0")
            qemu_live.send_vuart_command("app start 1")
            qemu_live.send_vuart_command("app start 2")
            time.sleep(0.35)

            board = _http_json(f"{base}/api/qemu/live/telemetry")
            self.assertTrue(board["ok"])
            self.assertTrue(board["running"])
            self.assertEqual([s["slot_id"] for s in board["slots"]], [0, 1, 2, 3])
            s0, s1, s2, s3 = board["slots"]

            # Slot 0 healthy pid_controller
            self.assertEqual(s0["state_name"], "RUNNING")
            self.assertGreaterEqual(s0["steps"], 1)
            self.assertEqual(s0["faults"], 0)
            self.assertFalse(s0["faulted"])
            self.assertEqual(s0["hb_tag"], "PID")
            self.assertEqual(s0["hm_state_name"], "HEALTHY")

            # Slot 1 #PF fault contained by Health Monitor
            self.assertTrue(s1["faulted"])
            self.assertEqual(s1["faults"], 1)
            self.assertEqual(s1["hm_state_name"], "STOPPED")
            self.assertEqual(s1["hm_faults"], 1)

            # Slot 2 healthy wizard periodic_heartbeat
            self.assertEqual(s2["state_name"], "RUNNING")
            self.assertGreaterEqual(s2["steps"], 1)
            self.assertEqual(s2["faults"], 0)
            self.assertFalse(s2["faulted"])
            self.assertEqual(s2["hb_tag"], "SLT2")
            self.assertEqual(s2["hm_state_name"], "HEALTHY")

            # Slot 3 untouched EMPTY
            self.assertEqual(s3["state_name"], "EMPTY")
            self.assertEqual(s3["steps"], 0)
            self.assertFalse(s3["faulted"])
            self.assertEqual(s3["hm_state_name"], "HEALTHY")

            # RDTSC Jitter Visualizer live stats + XML-valid SVG
            rstats = board["rdtsc_stats"]
            self.assertGreaterEqual(rstats["count"], 2)
            self.assertLessEqual(rstats["min_cycles"], rstats["p50_cycles"])
            self.assertLessEqual(rstats["p50_cycles"], rstats["p99_cycles"])
            self.assertLessEqual(rstats["p99_cycles"], rstats["max_cycles"])
            self.assertEqual(rstats["jitter_cycles"], rstats["max_cycles"] - rstats["min_cycles"])
            ET.fromstring(board["rdtsc_svg"])
            self.assertIn('data-slot="0"', board["rdtsc_svg"])
            self.assertIn('data-slot="2"', board["rdtsc_svg"])

            # 4. Export Session Report (JSON) with Content-Disposition + SHA-256 verification
            st_rep, hdrs_rep, raw_rep = _http_req(
                f"{base}/api/studio/session-report?download=1&include_svg=1&note=M14_E2E"
            )
            self.assertEqual(st_rep, 200)
            cd = next((v for k, v in hdrs_rep.items() if k.lower() == "content-disposition"), "")
            self.assertIn("jana-studio-session-report.json", cd)
            report = json.loads(raw_rep.decode("utf-8"))
            self.assertTrue(report["ok"])
            self.assertEqual(report["schema"], "jana-studio-session-report/v1")
            self.assertEqual(report["studio_version"], "4.0")
            self.assertEqual(report["session_note"], "M14_E2E")
            self.assertEqual(len(report["telemetry"]["slots"]), 4)
            self.assertGreaterEqual(report["rdtsc"]["stats"]["count"], 2)
            self.assertIn("<svg", report["rdtsc"]["svg"])
            self.assertTrue(any(r["app_name"] == "studio_v4_demo" for r in report["recent_runs"]))
            self.assertTrue(studio_v4.verify_session_report(report))

            # Tamper detection: changing one field must fail SHA-256 verification
            tampered = json.loads(json.dumps(report))
            tampered["session_note"] = "TAMPERED"
            self.assertFalse(studio_v4.verify_session_report(tampered))

            # POST /api/studio/session-report
            post_rep = _http_json(
                f"{base}/api/studio/session-report",
                method="POST",
                payload={"session_note": "M14_POST_CHECK", "include_svg": False},
            )
            self.assertTrue(post_rep["ok"])
            self.assertEqual(post_rep["session_note"], "M14_POST_CHECK")
            self.assertNotIn("svg", post_rep["rdtsc"])
            self.assertTrue(studio_v4.verify_session_report(post_rep))

            # Clean stop & hardware scrub of all active slots
            for sid in (0, 1, 2):
                qemu_live.send_vuart_command(f"app stop {sid}")
                un = qemu_live.send_vuart_command(f"app uninstall {sid}")
                self.assertIn("slot_hw_scrubbed=OK", un["output"])
            self.assertIn("OPERATIONAL", qemu_live.send_vuart_command("mode op")["output"])

            # Verify sdk/examples/ remained 100% unpolluted after full live session
            sdk_examples_after = sorted(str(p.relative_to(REPO_ROOT)) for p in jana_app_build.SDK_EXAMPLES.rglob("*"))
            self.assertEqual(sdk_examples_before, sdk_examples_after)
        finally:
            srv.shutdown()
            srv.server_close()
            thread.join(timeout=5)


if __name__ == "__main__":
    unittest.main(verbosity=2)
