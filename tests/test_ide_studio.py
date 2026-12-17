#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""
JANA RTOS Workstation — Automated Test Suite for JANA Studio (Milestone 6).
@req HLR-IDE-001, HLR-IDE-002, HLR-IDE-003, HLR-IDE-004, HLR-SYS-003
@llr LLR-IDE-001, LLR-IDE-002, LLR-IDE-003, LLR-IDE-004, LLR-IDE-005, LLR-IDE-006, LLR-IDE-007, LLR-IDE-008
"""

from __future__ import annotations

import json
import pathlib
import subprocess
import sys
import tempfile
import threading
import unittest
import urllib.request
import zipfile

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from ide import CERT_ROOT, acrn_assistant, codegen, deploy_flow, sdd_lsp, server, tsp_tools, verification_panel  # noqa: E402


class TestJanaStudioIde(unittest.TestCase):
    def test_01_sdd_project_and_compile_commands(self) -> None:
        proj = sdd_lsp.list_project_files()
        self.assertGreater(proj["file_count"], 20)
        paths = {f["path"] for f in proj["files"]}
        self.assertIn("kernel/tsp_sched.c", paths)
        self.assertIn("ide/server.py", paths)

        with tempfile.TemporaryDirectory(prefix="jana_cc_") as tmp:
            cc_path = pathlib.Path(tmp) / "compile_commands.json"
            res = sdd_lsp.generate_compile_commands(cc_path)
            self.assertGreater(res["entry_count"], 15)
            entries = json.loads(cc_path.read_text(encoding="utf-8"))
            kernel_entries = [e for e in entries if e["profile"] == "freestanding-rtos"]
            host_entries = [e for e in entries if e["profile"] == "host-no-posix-include"]
            self.assertTrue(kernel_entries)
            self.assertTrue(host_entries)
            for ke in kernel_entries:
                self.assertIn("-Iinclude/posix", ke["arguments"])
            for he in host_entries:
                self.assertNotIn("-Iinclude/posix", he["arguments"])

    def test_02_lsp_fallback_c11_acsl_tlaplus(self) -> None:
        ok_c = sdd_lsp.analyze_document("kernel/tsp_sched.c", run_compiler=True)
        self.assertEqual(ok_c["error_count"], 0)
        self.assertIn("HLR-TSP-TIME-001", ok_c["traceability_ids"])
        self.assertGreater(len(ok_c["symbols"]), 0)

        bad_c = (
            "// no spdx\n"
            "#include <stdlib.h>\n"
            "/*@ assert a; assert b; */\n"
            "/*@ axiom bad_ax: \\true; */\n"
            "void f(int n) {\n"
            "    int raw_vla[n];\n"
            "    uint32_t arr[n];\n"
            "    void *p = malloc(16);\n"
            "    (void)raw_vla;\n"
            "    (void)arr;\n"
            "    (void)p;\n"
            "}\n"
        )
        bad_res = sdd_lsp.analyze_document("kernel/tsp_sched.c", content=bad_c, run_compiler=False)
        self.assertGreaterEqual(bad_res["error_count"], 5)
        sources = {d["source"] for d in bad_res["diagnostics"]}
        self.assertIn("c11-freestanding", sources)
        self.assertIn("acsl-kaizen", sources)
        self.assertTrue(any("allowlist" in d["message"] for d in bad_res["diagnostics"]))

        # Unsaved edited content must be compiled when run_compiler=True
        edited_bad = "// SPDX-License-Identifier: Apache-2.0\nvoid broken_edit(void) { undeclared_sym = 1; }\n"
        edited_res = sdd_lsp.analyze_document("kernel/tsp_sched.c", content=edited_bad, run_compiler=True)
        self.assertGreater(edited_res["error_count"], 0)

        # LSP Content-Length framing + DocumentSymbol/SymbolInformation parser
        lsp_body = json.dumps({
            "jsonrpc": "2.0",
            "id": 2,
            "result": [
                {"name": "fn_doc", "kind": 12, "range": {"start": {"line": 9, "character": 0}}},
                {"name": "fn_info", "kind": 12, "location": {"range": {"start": {"line": 19, "character": 0}}}},
            ],
        }).encode("utf-8")
        lsp_msgs = sdd_lsp._parse_lsp_messages(f"Content-Length: {len(lsp_body)}\r\n\r\n".encode("ascii") + lsp_body)
        flat_syms: list[dict] = []
        sdd_lsp._flatten_lsp_symbols(lsp_msgs[0]["result"], flat_syms)
        self.assertEqual([(s["name"], s["line"]) for s in flat_syms], [("fn_doc", 10), ("fn_info", 20)])

        if (CERT_ROOT / "specs" / "tla" / "TspScheduler.tla").exists():
            tla_ok = sdd_lsp.analyze_document("certification/specs/tla/TspScheduler.tla")
            self.assertEqual(tla_ok["error_count"], 0)

        bad_tla = sdd_lsp.analyze_document("certification/specs/tla/BadSpec.tla", content="EXTENDS Naturals\n")
        self.assertGreaterEqual(bad_tla["error_count"], 2)

        with self.assertRaises(ValueError):
            sdd_lsp.resolve_repo_path("../../etc/passwd")

    def test_03_acrn_topology_assistant(self) -> None:
        summary = acrn_assistant.get_profiles_summary()
        self.assertEqual(summary["default_profile"], "configs/acrn/hybrid_scenario_reference.xml")
        self.assertEqual(len(summary["profiles"]), 2)
        for p in summary["profiles"]:
            self.assertTrue(p["valid"], msg=f"ACRN profile invalid: {p['errors']}")

        good_model = {
            "hv": {
                "rdt_enabled": True,
                "clos_masks": ["0x0ff", "0xf00"],
                "power_management": {
                    "hwp_enabled": False,
                    "turbo_enabled": False,
                    "rtvm_fixed_pstate_locked": True,
                    "rtvm_max_cstate": "C1E",
                    "package_cstate_limit": "C0",
                },
                "ivshmem": {"enabled": True, "name": "hv:/jana_ipc_shm", "size_mb": 2},
            },
            "rt_vm": {"name": "JANA_RTOS", "pcpus": [{"pcpu_id": 2, "real_time_vcpu": True, "clos": 1}]},
            "service_vm": {"name": "ACRN_Service_VM", "pcpus": [{"pcpu_id": 0, "clos": 0}]},
        }
        gen_ok = acrn_assistant.generate_acrn_xml_from_model(good_model)
        self.assertTrue(gen_ok["valid"], msg=str(gen_ok["errors"]))

        bad_model = json.loads(json.dumps(good_model))
        bad_model["hv"]["power_management"]["hwp_enabled"] = True
        bad_model["service_vm"]["pcpus"][0]["pcpu_id"] = 2  # overlapping pCPU!
        gen_bad = acrn_assistant.generate_acrn_xml_from_model(bad_model)
        self.assertFalse(gen_bad["valid"])
        self.assertGreaterEqual(len(gen_bad["errors"]), 2)

        # Malformed XML numeric fields & special XML characters must not crash
        parsed_bad = acrn_assistant.parse_acrn_xml_to_model(
            "<acrn-config><vm><load_order>PRE_LAUNCHED_VM</load_order><cpu_affinity><pcpu><pcpu_id>abc</pcpu_id></pcpu></cpu_affinity></vm></acrn-config>"
        )
        self.assertFalse(parsed_bad["valid"])
        esc_model = json.loads(json.dumps(good_model))
        esc_model["rt_vm"]["name"] = "JANA<RTOS&1"
        gen_esc = acrn_assistant.generate_acrn_xml_from_model(esc_model)
        self.assertFalse(gen_esc["valid"])

    def test_04_partition_skeleton_generator_freestanding_compile(self) -> None:
        framac_bin = verification_panel.wp_tool.find_framac()
        for use_posix in (True, False):
            skel = codegen.generate_partition_skeleton(
                name=f"sensor_app_{'px' if use_posix else 'fs'}",
                slot_id=1,
                stack_bytes=4096,
                buffer_words=16,
                use_posix=use_posix,
            )
            self.assertTrue(skel["zero_heap"])
            chk = codegen.compile_check_partition_skeleton(skel)
            self.assertTrue(chk["compiled"], msg=f"Freestanding compile failed: {chk}")
            self.assertEqual(chk["simd_instructions"], [])

            with tempfile.TemporaryDirectory(prefix="jana_skel_wp_") as tmp:
                tmp_p = pathlib.Path(tmp)
                c_file = None
                for fname, code in skel["files"].items():
                    p = tmp_p / fname
                    p.write_text(code, encoding="utf-8")
                    if fname.endswith(".c"):
                        c_file = p
                wp_proc = subprocess.run(
                    [framac_bin, "-wp", "-wp-rte", "-wp-cache", "none", f"-cpp-extra-args=-I{tmp_p} -Iinclude", str(c_file)],
                    cwd=str(REPO_ROOT),
                    text=True,
                    capture_output=True,
                    timeout=60,
                )
                self.assertEqual(wp_proc.returncode, 0, msg=wp_proc.stderr)
                self.assertRegex(wp_proc.stdout, r"Proved goals:\s*(\d+)\s*/\s*\1\b", msg=wp_proc.stdout)

        with self.assertRaises(ValueError):
            codegen.generate_partition_skeleton("bad_slot", slot_id=8)
        with self.assertRaises(ValueError):
            codegen.generate_partition_skeleton("bad_stack", stack_bytes=1000)

    def test_05_shared_channel_scaffolder(self) -> None:
        for mode in ("mq", "shm_open"):
            ch = codegen.generate_shared_channel_scaffold(
                "flight_cmd",
                msg_type_id=9,
                fields=[{"name": "a", "type": "uint8_t"}, {"name": "ts", "type": "uint64_t"}],
                posix_mode=mode,
            )
            self.assertLessEqual(ch["struct_bytes"], 32)
            self.assertEqual(len(ch["files"]), 3)
            self.assertIn("SPDX-License-Identifier: Apache-2.0", ch["files"]["flight_cmd_channel.h"])
            comp = codegen.compile_check_shared_channel_scaffold(ch)
            self.assertTrue(comp["compiled"], msg=f"Shared channel ({mode}) compile failed: {comp}")

        with self.assertRaises(ValueError):
            codegen.generate_shared_channel_scaffold(
                "too_big",
                fields=[{"name": f"w{i}", "type": "uint64_t"} for i in range(5)],
            )
        with self.assertRaises(ValueError):
            codegen.generate_shared_channel_scaffold(
                "padded_overflow",
                fields=[
                    {"name": "a", "type": "uint8_t"},
                    {"name": "b", "type": "uint64_t"},
                    {"name": "c", "type": "uint64_t"},
                    {"name": "d", "type": "uint64_t"},
                    {"name": "e", "type": "uint8_t"},
                ],
            )
        with self.assertRaises(ValueError):
            codegen.sanitize_ident("int")

    def test_06_wp_json_traceability_and_license_export(self) -> None:
        wp_proc = subprocess.run(
            ["python3", "scripts/wp_tool.py", "kernel/tsp_sched.c", "--fct", "jana_sched_get_active_partition", "--cache", "none", "--json"],
            cwd=str(REPO_ROOT),
            text=True,
            capture_output=True,
            timeout=60,
        )
        self.assertEqual(wp_proc.returncode, 0, msg=wp_proc.stderr)
        wp_data = json.loads(wp_proc.stdout)
        self.assertTrue(wp_data["summary"]["passed"])
        self.assertGreater(wp_data["summary"]["total"], 10)

        trace = verification_panel.run_traceability_panel()
        if CERT_ROOT.exists():
            self.assertEqual(trace["status"], "PASS", msg=str(trace))

        boundary = verification_panel.audit_license_boundary()
        self.assertTrue(boundary["boundary_clean"], msg=f"Boundary issues: {boundary}")

        if (CERT_ROOT / "specs" / "tla" / "TspScheduler.tla").exists():
            tlc_res = verification_panel.run_tlc_panel("TspScheduler")
            self.assertEqual(tlc_res["status"], "PASS", msg=str(tlc_res))
            self.assertEqual(tlc_res["diagnostics"], [])

        if (CERT_ROOT / "verification" / "framac" / "eva_entry.c").exists():
            eva_res = verification_panel.run_eva_panel()
            self.assertEqual(eva_res["status"], "PASS", msg=str(eva_res))
            self.assertTrue(eva_res["zero_alarms"])
            self.assertEqual(eva_res["diagnostics"], [])

        cpp_res = verification_panel.run_cppcheck_panel()
        if cpp_res["status"] != "NOT_INSTALLED":
            self.assertEqual(cpp_res["status"], "PASS", msg=str(cpp_res))
            self.assertEqual(cpp_res["diagnostics"], [])

        ct_res = verification_panel.run_clang_tidy_panel(["kernel/tsp_sched.c"])
        if ct_res["status"] != "NOT_INSTALLED":
            self.assertEqual(ct_res["status"], "PASS", msg=str(ct_res))
            self.assertEqual(ct_res["diagnostics"], [])

        with tempfile.TemporaryDirectory(prefix="jana_exp_") as tmp:
            pub = verification_panel.export_package("public", out_dir=pathlib.Path(tmp))
            self.assertFalse(pub["contains_certification"])
            with zipfile.ZipFile(pub["archive_path"]) as zf:
                names = zf.namelist()
                self.assertIn("ide/server.py", names)
                self.assertFalse(any(n.startswith("certification/") for n in names))

            if CERT_ROOT.exists():
                cert = verification_panel.export_package("certification", out_dir=pathlib.Path(tmp))
                self.assertTrue(cert["strictly_isolated_in_certification"])

    def test_07_tsp_cast32a_memmap_hm_debug(self) -> None:
        cfg = tsp_tools.get_default_mc_schedule()
        val = tsp_tools.validate_mc_schedule(cfg)
        self.assertTrue(val["valid"], msg=str(val["errors"]))
        self.assertTrue(val["cast32a_mutual_exclusion"])
        self.assertIn("jana_mc_schedule_config_t", val["c_config_snippet"])
        self.assertEqual(val["power_slack_eval"][0]["selected_cstate"], "C0")
        self.assertEqual(val["power_slack_eval"][1]["selected_cstate"], "C1E")

        # CAST-32A cross-core violation
        bad_cfg = json.loads(json.dumps(cfg))
        bad_cfg["core_configs"][1]["windows"][0]["partition_id"] = 0
        bad_val = tsp_tools.validate_mc_schedule(bad_cfg)
        self.assertFalse(bad_val["valid"])
        self.assertTrue(any("CAST-32A" in e for e in bad_val["errors"]))

        mm = tsp_tools.get_memory_pml4_wx_map()
        self.assertTrue(mm["kernel_elf_wx_valid"])
        self.assertEqual(len(mm["static_slots"]), 8)

        hm = tsp_tools.get_health_monitor_view()
        self.assertEqual(hm["trace_capacity"], 16)

        dbg = tsp_tools.get_debug_tools_status()
        self.assertIn("target remote", dbg["gdb_script"])

    def test_08_ring3_shell_deploy_and_zero_remnant_scrub(self) -> None:
        with tempfile.TemporaryDirectory(prefix="jana_sh_") as tmp:
            st_file = pathlib.Path(tmp) / "sh.bin"
            deploy_flow.exec_shell_command("", state_file=st_file, reset=True)
            for cmd, expected in [
                ("help", "cmds: help status"),
                ("status", "status: parts=3 iso=1 nxe=1 smep=1 smap=1"),
                ("cores", "cores=2"),
                ("sched", "sched: mf_ticks=6"),
                ("memmap", "memmap:"),
                ("hm", "hm: safe=0"),
                ("ipc", "ipc: caps=2"),
                ("power", "power: max_c="),
                ("unknown_cmd", "err: unknown cmd"),
            ]:
                res = deploy_flow.exec_shell_command(cmd, state_file=st_file)
                self.assertEqual(res["status"], 0)
                self.assertIn(expected, res["output"])

        for slot_id in (0, 3):
            dep = deploy_flow.run_end_to_end_slot_deploy_flow(slot_id=slot_id)
            self.assertTrue(dep["passed"], msg=f"Slot {slot_id} deploy failed: {dep}")
            self.assertTrue(dep["steps"]["uninstall_zero_remnant"])

        # Negative test: forged integrity tag must be rejected
        with tempfile.TemporaryDirectory(prefix="jana_bad_sig_") as tmp:
            tmp_p = pathlib.Path(tmp)
            sig = deploy_flow.build_and_sign_slot_elf64(slot_id=2, out_dir=tmp_p, app_name="forged_app")
            st_file = tmp_p / "state.bin"
            deploy_flow.exec_shell_command("", state_file=st_file, reset=True)
            deploy_flow.exec_shell_command("mode maint", state_file=st_file)
            bad_inst = deploy_flow.exec_shell_command(
                "app install 2",
                state_file=st_file,
                elf_path=pathlib.Path(sig["elf_path"]),
                tag_hex="0x00000000deadbeef",
            )
            self.assertIn("err: app op failed", bad_inst["output"])
            self.assertEqual(bad_inst["slots"][2]["state"], "EMPTY")

            bad_slot_proc = subprocess.run(
                [str(deploy_flow.SHELL_BRIDGE_BIN), "--sign-elf", sig["elf_path"], "--slot", "abc"],
                cwd=str(REPO_ROOT),
                text=True,
                capture_output=True,
                timeout=15,
            )
            self.assertEqual(bad_slot_proc.returncode, 2)

    def test_09_linux_rtos_ivshmem_exchange(self) -> None:
        ipc = deploy_flow.run_linux_rtos_ivshmem_exchange("RT_TELEM_42")
        self.assertTrue(ipc["passed"], msg=str(ipc))
        self.assertEqual(ipc["received_text"], "ACK:RT_TELEM_42")

    def test_10_http_server_rest_and_static_ui(self) -> None:
        deploy_flow.ensure_native_tools_built()
        srv = server.create_server("127.0.0.1", 0)
        port = srv.server_address[1]
        thread = threading.Thread(target=srv.serve_forever, daemon=True)
        thread.start()
        try:
            base = f"http://127.0.0.1:{port}"
            for path in ("/", "/styles.css", "/app.js", "/api/health", "/api/project", "/api/acrn", "/api/tsp/default", "/api/memmap", "/api/hm", "/api/debug/status"):
                with urllib.request.urlopen(base + path, timeout=10) as resp:
                    self.assertEqual(resp.status, 200)
                    body = resp.read().decode("utf-8")
                    self.assertGreater(len(body), 10)

            for route, payload in [
                ("/api/codegen/partition", {"name": "http_part", "slot_id": 0, "compile_check": True}),
                ("/api/codegen/channel", {"channel_name": "http_ch", "posix_mode": "mq", "compile_check": True}),
                ("/api/analyze", {"path": "kernel/tsp_sched.c", "content": "// SPDX-License-Identifier: Apache-2.0\nvoid bad_fn(void) { missing_var = 1; }\n", "run_compiler": True}),
                ("/api/shell/exec", {"cmd": "status"}),
                ("/api/ipc/exchange", {"message": "HTTP_IPC_OK"}),
                ("/api/verify/run", {"tool": "license"}),
            ]:
                req = urllib.request.Request(
                    base + route,
                    data=json.dumps(payload).encode("utf-8"),
                    headers={"Content-Type": "application/json"},
                    method="POST",
                )
                with urllib.request.urlopen(req, timeout=30) as resp:
                    self.assertEqual(resp.status, 200)
                    parsed = json.loads(resp.read().decode("utf-8"))
                    self.assertNotIn("error", parsed)
                    if route == "/api/codegen/channel":
                        self.assertTrue(parsed["compile_check"]["compiled"])
                    if route == "/api/analyze":
                        self.assertGreater(parsed["error_count"], 0)
        finally:
            srv.shutdown()
            srv.server_close()


if __name__ == "__main__":
    unittest.main(verbosity=2)
