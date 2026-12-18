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

from ide import CERT_ROOT, acrn_assistant, codegen, debug_engine, deploy_flow, sdd_lsp, server, tsp_tools, verification_panel  # noqa: E402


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
            host_files = {pathlib.Path(e["file"]).name for e in host_entries}
            self.assertIn("jana_debug_engine.c", host_files)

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

    def test_11_lsp_autocomplete_hover_goto_and_safe_save(self) -> None:
        # 1. Project C11 / JANA symbol completion
        comp_fn = sdd_lsp.complete_document("kernel/hm.c", content="jana_hm_re", line=1, col=11)
        labels = [it["label"] for it in comp_fn["items"]]
        self.assertIn("jana_hm_report_fault", labels)
        self.assertIn("jana_hm_recover_partition", labels)

        # 2. Struct member access completion (hm->)
        c_member = "void f(jana_hm_state_t *hm) {\n    hm->\n}\n"
        comp_mem = sdd_lsp.complete_document("kernel/hm.c", content=c_member, line=2, col=9)
        mem_labels = [it["label"] for it in comp_mem["items"]]
        self.assertIn("safe_mode", mem_labels)
        self.assertIn("parts", mem_labels)
        self.assertIn("trace", mem_labels)

        # 2b. Chained / indexed struct member completion
        c_chain = "void g(jana_hm_state_t *hm) {\n    hm->trace.\n    g_mc_sched.core_states[0].\n}\n"
        comp_tr = sdd_lsp.complete_document("kernel/hm.c", content=c_chain, line=2, col=15)
        self.assertIn("entries", [it["label"] for it in comp_tr["items"]])
        comp_mc = sdd_lsp.complete_document("kernel/mc_sched.c", content=c_chain, line=3, col=31)
        self.assertIn("ticks_remaining_in_window", [it["label"] for it in comp_mc["items"]])
        # 3. ACSL completion inside /*@ ... */
        comp_acsl = sdd_lsp.complete_document("kernel/hm.c", content="/*@ req\n", line=1, col=8)
        self.assertIn("requires", [it["label"] for it in comp_acsl["items"]])

        # 4. POSIX PSE51/PSE52 completion
        comp_px = sdd_lsp.complete_document("kernel/kmain.c", content="clock_get", line=1, col=10)
        self.assertIn("clock_gettime", [it["label"] for it in comp_px["items"]])

        # 5. TLA+ completion
        comp_tla = sdd_lsp.complete_document("certification/specs/tla/TspScheduler.tla", content="INV", line=1, col=4)
        self.assertIn("INVARIANT", [it["label"] for it in comp_tla["items"]])

        # 6. Hover & Go-to-Definition
        hover = sdd_lsp.hover_document("kernel/kmain.c", content="jana_hm_report_fault(0);", line=1, col=6)
        self.assertTrue(hover["found"])
        self.assertIn("jana_hm_report_fault", hover["detail"])

        gdef = sdd_lsp.goto_definition("kernel/kmain.c", content="jana_hm_report_fault(0);", line=1, col=6)
        self.assertTrue(gdef["found"])
        self.assertEqual(gdef["target_file"], "kernel/hm.c")
        self.assertGreater(gdef["target_line"], 100)

        # 7. Safe Save validation & temporary write/cleanup
        with self.assertRaises(ValueError):
            sdd_lsp.save_document("../../etc/passwd", "x")
        with self.assertRaises(ValueError):
            sdd_lsp.save_document(".git/config", "x")
        with self.assertRaises(ValueError):
            sdd_lsp.save_document("certification/.git/config", "x")
        with self.assertRaises(ValueError):
            sdd_lsp.save_document(".", "x")
        with self.assertRaises(ValueError):
            sdd_lsp.save_document("build/bad.c", "x")
        with self.assertRaises(ValueError):
            sdd_lsp.save_document("tests/_tmp_null.c", "abc\x00def")

        tmp_rel = "tests/_tmp_ide_save_test.c"
        tmp_abs = REPO_ROOT / tmp_rel
        try:
            saved = sdd_lsp.save_document(tmp_rel, "// SPDX-License-Identifier: Apache-2.0\nint jana_tmp_ok(void) { return 0; }\n")
            self.assertTrue(saved["saved"])
            self.assertEqual(saved["path"], tmp_rel)
            self.assertIsNone(saved["tcb_warning"])
            self.assertIn("jana_tmp_ok", tmp_abs.read_text(encoding="utf-8"))
        finally:
            if tmp_abs.exists():
                tmp_abs.unlink()

    def test_12_live_debugger_variables_write_and_breakpoints(self) -> None:
        st = debug_engine.start_debug_session(backend="native-rtos")
        self.assertTrue(st["ok"])
        self.assertEqual(st["backend"], "native-rtos")
        self.assertIn("rip", st["registers"])
        self.assertIn("cr3", st["registers"])
        self.assertGreaterEqual(len(st["call_stack"]), 2)
        self.assertEqual(st["call_stack"][0]["line"], 613)
        self.assertEqual(st["call_stack"][1]["line"], 1185)

        vars_by_name = {v["name"]: v for v in st["variables"]}
        self.assertEqual(vars_by_name["g_dbg_tick"]["c_type"], "uint64_t")
        self.assertEqual(vars_by_name["g_dbg_tick"]["size_bytes"], 8)
        self.assertTrue(vars_by_name["g_dbg_tick"]["addr"].startswith("0x"))
        self.assertEqual(vars_by_name["g_hm_state.safe_mode"]["c_type"], "bool")
        self.assertEqual(vars_by_name["g_hm_state.safe_mode"]["size_bytes"], 1)
        self.assertEqual(vars_by_name["g_mc_sched"]["c_type"], "jana_mc_sched_state_t")
        self.assertGreater(vars_by_name["g_mc_sched"]["size_bytes"], 100)

        # Live write scalar & struct field with readback confirmation
        w1 = debug_engine.write_live_variable("g_dbg_tick", "77")
        self.assertTrue(w1["ok"], msg=str(w1))
        self.assertTrue(w1["verified_readback"])
        self.assertEqual(w1["new_value_dec"], "77")
        self.assertEqual(w1["new_value_hex"], "0x000000000000004d")

        w2 = debug_engine.write_live_variable("g_mc_sched.core_states[0].ticks_remaining_in_window", "3")
        self.assertTrue(w2["ok"], msg=str(w2))
        self.assertEqual(w2["c_type"], "uint32_t")
        self.assertEqual(w2["size_bytes"], 4)

        insp = debug_engine.inspect_variables("g_dbg_tick")
        self.assertEqual(insp["variables"][0]["value_dec"], "77")

        # Strict validation failures
        self.assertFalse(debug_engine.write_live_variable("g_mc_sched.core_states[0].ticks_remaining_in_window", "-5")["ok"])
        self.assertFalse(debug_engine.write_live_variable("g_mc_sched.core_states[0].ticks_remaining_in_window", "999999999999")["ok"])
        self.assertFalse(debug_engine.write_live_variable("g_hm_state.safe_mode", "maybe")["ok"])
        self.assertFalse(debug_engine.write_live_variable("g_dbg_phase", "1")["ok"])  # read-only
        self.assertFalse(debug_engine.write_live_variable("g_dbg_active_core", "99")["ok"])  # out of domain

        # Breakpoint + Continue + Step + Stop
        debug_engine.manage_breakpoint("clear")
        bp = debug_engine.manage_breakpoint("add", location="jana_hm_hb_tick")
        self.assertTrue(bp["ok"])
        self.assertEqual(len(bp["breakpoints"]), 1)

        cont = debug_engine.control_debug("continue")
        self.assertEqual(cont["session_state"], "BREAKPOINT")
        self.assertGreaterEqual(cont["breakpoints"][0]["hit_count"], 1)

        # Deleting the hit breakpoint must clear BREAKPOINT state
        bp_id = cont["breakpoints"][0]["id"]
        debug_engine.manage_breakpoint("remove", bp_id=bp_id)
        after_del = debug_engine.get_debug_state("native-rtos")
        self.assertEqual(after_del["session_state"], "PAUSED")
        self.assertEqual(after_del["last_hit_bp"], -1)

        stepped = debug_engine.control_debug("step")
        self.assertEqual(stepped["session_state"], "PAUSED")

        stopped = debug_engine.control_debug("stop")
        self.assertEqual(stopped["session_state"], "STOPPED")
        debug_engine.manage_breakpoint("clear")

    def test_13_array_inspector_live_edit_and_memory_dump(self) -> None:
        debug_engine.start_debug_session(backend="native-rtos")
        insp = debug_engine.inspect_variables()
        arrs = {a["name"]: a for a in insp["arrays"]}

        self.assertIn("g_telemetry_samples", arrs)
        telem = arrs["g_telemetry_samples"]
        self.assertEqual(telem["c_type"], "int32_t[16]")
        self.assertEqual(telem["size_bytes"], 64)
        self.assertEqual(telem["elem_size"], 4)
        self.assertEqual(telem["length"], 16)
        addr0 = int(telem["elements"][0]["addr"], 16)
        addr1 = int(telem["elements"][1]["addr"], 16)
        self.assertEqual(addr1 - addr0, 4)

        # Live edit signed array element, uint8_t buffer element, and struct array field
        w_arr = debug_engine.write_live_variable("g_telemetry_samples[3]", "-42")
        self.assertTrue(w_arr["ok"], msg=str(w_arr))
        self.assertEqual(w_arr["new_value_dec"], "-42")

        w_buf = debug_engine.write_live_variable("g_ipc_payload_buf[0]", "0x41")
        self.assertTrue(w_buf["ok"], msg=str(w_buf))
        self.assertEqual(w_buf["new_value_dec"], "65")

        w_spsc = debug_engine.write_live_variable("g_spsc_ring.slots[2].payload", "123456")
        self.assertTrue(w_spsc["ok"], msg=str(w_spsc))
        self.assertEqual(w_spsc["new_value_dec"], "123456")

        # Confirm persisted values in memory
        insp2 = debug_engine.inspect_variables()
        arrs2 = {a["name"]: a for a in insp2["arrays"]}
        self.assertEqual(arrs2["g_telemetry_samples"]["elements"][3]["value_dec"], "-42")
        self.assertEqual(arrs2["g_ipc_payload_buf"]["elements"][0]["value_dec"], "65")
        spsc_fields = {f["field"]: f for f in arrs2["g_spsc_ring.slots"]["elements"][2]["fields"]}
        self.assertEqual(spsc_fields["payload"]["value_dec"], "123456")

        # Bounds & type overflow rejection
        self.assertFalse(debug_engine.write_live_variable("g_telemetry_samples[99]", "1")["ok"])
        self.assertFalse(debug_engine.write_live_variable("g_ipc_payload_buf[0]", "300")["ok"])

        # Live Hex + ASCII memory dump
        mem = debug_engine.read_live_memory("g_ipc_payload_buf", 32)
        self.assertTrue(mem["ok"])
        self.assertEqual(mem["memory"]["rows"][0]["bytes"][0], 0x41)
        self.assertTrue(mem["memory"]["rows"][0]["ascii"].startswith("A"))
        self.assertFalse(debug_engine.read_live_memory("0x1000", 32)["ok"])

    def test_14_gdb_mi2_parser_and_rip_decoder(self) -> None:
        rec1 = debug_engine.GdbMiParser.parse_line(
            '101^done,stack=[frame={level="0",addr="0x00101234",func="jana_kmain",file="kernel/kmain.c",line="1020"}]'
        )
        self.assertEqual(rec1["kind"], "result")
        self.assertEqual(rec1["token"], 101)
        self.assertEqual(rec1["class"], "done")
        self.assertEqual(rec1["data"]["stack"][0]["frame"]["func"], "jana_kmain")

        rec2 = debug_engine.GdbMiParser.parse_line('*stopped,reason="breakpoint-hit",bkptno="1"')
        self.assertEqual(rec2["kind"], "exec")
        self.assertEqual(rec2["class"], "stopped")
        self.assertEqual(rec2["data"]["bkptno"], "1")

        # Real symbolic RIP decoding via nm/addr2line (both ELF symbols and live engine ASLR/non-PIE RIP)
        syms = debug_engine.list_elf_symbols()
        self.assertGreater(len(syms), 0)
        target_sym = syms[0]
        dec = debug_engine.resolve_rip_symbol(target_sym["addr"])
        self.assertEqual(dec["symbol"], target_sym["symbol"])
        self.assertTrue(dec["clickable"])
        self.assertTrue(dec["file"].endswith(".c"))

        live_st = debug_engine.start_debug_session(backend="native-rtos")
        self.assertEqual(live_st["rip_symbol"]["symbol"], "jana_mc_sched_tick_core")
        self.assertEqual(live_st["rip_symbol"]["file"], "kernel/mc_sched.c")
        self.assertGreaterEqual(live_st["rip_symbol"]["line"], 613)
        self.assertTrue(live_st["rip_symbol"]["clickable"])

        # End-to-end GdbMiSession protocol verification with a real fake-GDB/MI v2 subprocess
        fake_gdb_script = """import sys
print('=thread-group-added,id="i1"', flush=True)
print('(gdb)', flush=True)
bps = {}
next_bp = 1
var_val = 77
for raw in sys.stdin:
    line = raw.strip()
    if not line:
        continue
    if line == '-gdb-exit':
        print('^exit', flush=True)
        break
    tok = ''
    i = 0
    while i < len(line) and line[i].isdigit():
        tok += line[i]
        i += 1
    cmd = line[i:]
    if cmd.startswith('-target-select remote '):
        print(f'{tok}^connected', flush=True)
    elif cmd == '-data-list-register-names':
        print(f'{tok}^done,register-names=["rax","rip","rsp","cr3"]', flush=True)
    elif cmd == '-data-list-register-values x':
        print(f'{tok}^done,register-values=[{{number="0",value="0x0"}},{{number="1",value="0x0000000000401000"}},{{number="2",value="0x0102ff00"}},{{number="3",value="0x01030000"}}]', flush=True)
    elif cmd == '-stack-list-frames':
        print(f'{tok}^done,stack=[frame={{level="0",addr="0x00101234",func="jana_kmain",file="kernel/kmain.c",line="1185"}}]', flush=True)
    elif cmd == '-break-list':
        body = ','.join(f'bkpt={{number="{bid}",type="breakpoint",enabled="{b["en"]}",addr="0x101234",func="{b["loc"]}",times="1"}}' for bid, b in bps.items())
        print(f'{tok}^done,BreakpointTable={{nr_rows="{len(bps)}",body=[{body}]}}', flush=True)
    elif cmd.startswith('-break-insert '):
        loc = cmd.split(' ', 1)[1]
        bps[next_bp] = {'loc': loc, 'en': 'y'}
        print(f'{tok}^done,bkpt={{number="{next_bp}",func="{loc}"}}', flush=True)
        next_bp += 1
    elif cmd.startswith('-break-disable '):
        bid = int(cmd.split(' ', 1)[1])
        bps[bid]['en'] = 'n'
        print(f'{tok}^done', flush=True)
    elif cmd.startswith('-break-delete '):
        for p in cmd.split()[1:]:
            bps.pop(int(p), None)
        print(f'{tok}^done', flush=True)
    elif cmd in ('-exec-step', '-exec-continue', '-exec-run', '-exec-start'):
        print(f'{tok}^running', flush=True)
        print('*running,thread-id="all"', flush=True)
        print('*stopped,reason="breakpoint-hit",bkptno="1"', flush=True)
    elif cmd == '-exec-interrupt':
        print(f'{tok}^done', flush=True)
        print('*stopped,reason="signal-received"', flush=True)
    elif cmd == '-data-evaluate-expression "g_dbg_tick"':
        print(f'{tok}^done,value="{var_val}"', flush=True)
    elif cmd == '-data-evaluate-expression "sizeof(g_dbg_tick)"':
        print(f'{tok}^done,value="8"', flush=True)
    elif cmd == '-data-evaluate-expression "&(g_dbg_tick)"':
        print(f'{tok}^done,value="0x601020"', flush=True)
    elif cmd.startswith('-var-create - * "g_dbg_tick"'):
        print(f'{tok}^done,name="var1",type="uint64_t"', flush=True)
    elif cmd.startswith('-var-assign "var1" '):
        var_val = int(cmd.split('"')[-2], 0)
        print(f'{tok}^done,value="{var_val}"', flush=True)
    elif cmd.startswith('-var-delete '):
        print(f'{tok}^done', flush=True)
    elif cmd.startswith('-data-read-memory-bytes '):
        print(f'{tok}^done,memory=[{{begin="0x00601020",offset="0x0",contents="4142434400000000"}}]', flush=True)
    else:
        print(f'{tok}^done', flush=True)
    print('(gdb)', flush=True)
"""
        with tempfile.TemporaryDirectory(prefix="jana_fake_gdb_") as tmp:
            fg = pathlib.Path(tmp) / "fake_gdb.py"
            fg.write_text(fake_gdb_script, encoding="utf-8")
            sess = debug_engine.GdbMiSession(gdb_cmd=[sys.executable, str(fg)])
            try:
                with self.assertRaises(ValueError):
                    sess.start(elf_path="../../etc/passwd", remote="127.0.0.1:1234")
                st_gdb = sess.start(elf_path="ide/server.py", remote="127.0.0.1:1234")
                self.assertTrue(st_gdb["ok"])
                self.assertEqual(st_gdb["backend"], "gdb-mi2")
                self.assertEqual(st_gdb["registers"]["cr3"], "0x01030000")
                self.assertEqual(st_gdb["call_stack"][0]["func"], "jana_kmain")

                bp_add = sess.manage_breakpoint("add", location="jana_hm_hb_tick")
                self.assertEqual(len(bp_add["breakpoints"]), 1)
                bp_tog = sess.manage_breakpoint("toggle", bp_id=1)
                self.assertFalse(bp_tog["breakpoints"][0]["enabled"])
                st_step = sess.control("step")
                self.assertEqual(st_step["session_state"], "BREAKPOINT")

                insp_gdb = sess.inspect_variables("g_dbg_tick")
                self.assertEqual(insp_gdb["variables"][0]["c_type"], "uint64_t")
                self.assertEqual(insp_gdb["variables"][0]["size_bytes"], 8)
                wr_gdb = sess.write_expr("g_dbg_tick", "99")
                self.assertTrue(wr_gdb["ok"])
                self.assertEqual(wr_gdb["new_value_dec"], "99")
                self.assertEqual(wr_gdb["new_value_hex"], "0x63")

                mem_gdb = sess.read_memory("g_dbg_tick", 8)
                self.assertTrue(mem_gdb["ok"])
                self.assertEqual(mem_gdb["memory"]["rows"][0]["ascii"], "ABCD....")

                sess.manage_breakpoint("remove", bp_id=1)
                self.assertEqual(sess.get_state()["breakpoints"], [])
            finally:
                sess.stop()

    def test_15_live_hm_fault_recover_heartbeat_and_http_v2(self) -> None:
        debug_engine.start_debug_session(backend="native-rtos")
        hm0 = debug_engine.get_live_hm_view()
        self.assertEqual(hm0["source"], "kernel/hm.c (live)")
        self.assertGreaterEqual(len(hm0["trace"]), 1)
        self.assertEqual(hm0["trace"][0]["rip_decoded"]["symbol"], "jana_mc_sched_tick_core")
        self.assertTrue(hm0["trace"][0]["rip_decoded"]["clickable"])

        syms = debug_engine.list_elf_symbols()
        fault_rip = syms[0]["addr"] if syms else "0x00100000"
        hm1 = debug_engine.inject_hm_fault(part_id=0, fault_class="#UD", rip=fault_rip, err_code="0x4", tick=42)
        self.assertEqual(hm1["parts"][0]["state"], "RESTARTING")
        last_trace = hm1["trace"][-1]
        self.assertEqual(last_trace["fault_class"], "#UD")
        self.assertTrue(last_trace["rip_decoded"]["clickable"])

        hm_rec = debug_engine.recover_hm_partition(part_id=0)
        self.assertEqual(hm_rec["parts"][0]["state"], "HEALTHY")

        # Drive real Linux heartbeat ONLINE -> LOST -> SAFE_DEGRADED
        for _ in range(5):
            hm_hb = debug_engine.hm_heartbeat_op("tick", linux_part_id=1)
        self.assertEqual(hm_hb["heartbeat"]["state"], "SAFE_DEGRADED")
        self.assertTrue(hm_hb["safe_mode"])
        hm_feed = debug_engine.hm_heartbeat_op("feed")
        self.assertEqual(hm_feed["heartbeat"]["feed_count"], 2)

        # Recovery denied while safe_mode is active, then reset_hm_state clears it
        hm_denied = debug_engine.recover_hm_partition(part_id=1)
        self.assertFalse(hm_denied["ok"])
        self.assertIn("DENIED", hm_denied["status_message"])
        hm_reset = debug_engine.reset_hm_state()
        self.assertTrue(hm_reset["ok"])
        self.assertFalse(hm_reset["safe_mode"])

        # Verify all new HTTP v2 endpoints
        debug_engine.start_debug_session(backend="native-rtos")
        srv = server.create_server("127.0.0.1", 0)
        port = srv.server_address[1]
        thread = threading.Thread(target=srv.serve_forever, daemon=True)
        thread.start()
        try:
            base = f"http://127.0.0.1:{port}"
            for path in ("/api/debug/state", "/api/debug/inspect", "/api/debug/memory?target=g_telemetry_samples&length=32"):
                with urllib.request.urlopen(base + path, timeout=10) as resp:
                    self.assertEqual(resp.status, 200)
                    data = json.loads(resp.read().decode("utf-8"))
                    self.assertTrue(data["ok"])

            for route, payload in [
                ("/api/lsp/complete", {"path": "kernel/hm.c", "content": "jana_hm_re", "line": 1, "col": 11}),
                ("/api/lsp/hover", {"path": "kernel/kmain.c", "content": "jana_hm_report_fault", "line": 1, "col": 5}),
                ("/api/lsp/definition", {"path": "kernel/kmain.c", "content": "jana_hm_report_fault", "line": 1, "col": 5}),
                ("/api/debug/control", {"action": "step"}),
                ("/api/debug/breakpoint", {"action": "add", "location": "jana_sched_tick"}),
                ("/api/debug/write", {"expr": "g_telemetry_samples[0]", "value": "999"}),
                ("/api/hm/fault", {"part_id": 0, "fault_class": "#DE", "rip": fault_rip}),
                ("/api/hm/recover", {"part_id": 0}),
                ("/api/hm/reset", {}),
                ("/api/hm/heartbeat", {"action": "feed"}),
                ("/api/hm/resolve-rip", {"rip": fault_rip}),
            ]:
                req = urllib.request.Request(
                    base + route,
                    data=json.dumps(payload).encode("utf-8"),
                    headers={"Content-Type": "application/json"},
                    method="POST",
                )
                with urllib.request.urlopen(req, timeout=15) as resp:
                    self.assertEqual(resp.status, 200)
                    parsed = json.loads(resp.read().decode("utf-8"))
                    self.assertNotIn("error", parsed, msg=f"{route} returned error: {parsed}")
        finally:
            srv.shutdown()
            srv.server_close()


if __name__ == "__main__":
    unittest.main(verbosity=2)
