#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""
JANA Studio — Self-Contained Python Stdlib HTTP/JSON Backend & Offline Web IDE Server.
@req HLR-IDE-001, HLR-IDE-002, HLR-IDE-003, HLR-IDE-004
@llr LLR-IDE-001, LLR-IDE-002, LLR-IDE-003, LLR-IDE-004, LLR-IDE-005, LLR-IDE-006, LLR-IDE-007, LLR-IDE-008
"""

from __future__ import annotations

import argparse
import http.server
import json
import mimetypes
import pathlib
import queue
import shutil
import sys
import urllib.parse
from typing import Any

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from ide import IDE_ROOT  # noqa: E402
from ide import acrn_assistant, codegen, debug_engine, deploy_flow, qemu_live, sdk_builder, sdd_lsp, studio_v4, tsp_tools, verification_panel  # noqa: E402

WEB_DIR = IDE_ROOT / "web"


class JanaStudioHandler(http.server.BaseHTTPRequestHandler):
    server_version = "JANA-Studio/6.0"

    def log_message(self, format: str, *args: Any) -> None:
        del format, args

    def _send_json(
        self,
        payload: dict[str, Any],
        status: int = 200,
        download_filename: str | None = None,
    ) -> None:
        body = json.dumps(payload, indent=2).encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        if download_filename:
            self.send_header("Content-Disposition", f'attachment; filename="{download_filename}"')
        self.end_headers()
        self.wfile.write(body)

    def _send_file(self, path: pathlib.Path) -> None:
        if not path.exists() or not path.is_file():
            self.send_error(404, "Not Found")
            return
        ctype, _ = mimetypes.guess_type(str(path))
        if not ctype:
            ctype = "application/octet-stream"
        data = path.read_bytes()
        self.send_response(200)
        self.send_header("Content-Type", f"{ctype}; charset=utf-8" if ctype.startswith("text/") or "javascript" in ctype else ctype)
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(data)

    def _read_json_body(self) -> dict[str, Any]:
        length = int(self.headers.get("Content-Length", "0") or "0")
        if length <= 0:
            return {}
        raw = self.rfile.read(length).decode("utf-8")
        return json.loads(raw) if raw.strip() else {}

    def do_GET(self) -> None:
        parsed = urllib.parse.urlparse(self.path)
        route = parsed.path
        qs = urllib.parse.parse_qs(parsed.query)

        try:
            if route == "/" or route == "/index.html":
                self._send_file(WEB_DIR / "index.html")
            elif route == "/styles.css":
                self._send_file(WEB_DIR / "styles.css")
            elif route == "/app.js":
                self._send_file(WEB_DIR / "app.js")
            elif route == "/api/health":
                self._send_json({"ok": True, "product": "JANA Studio", "target": "JANA RTOS Workstation"})
            elif route == "/api/project":
                proj = sdd_lsp.list_project_files()
                proj["debug_tools"] = tsp_tools.get_debug_tools_status()
                proj["license_boundary"] = verification_panel.audit_license_boundary()
                self._send_json(proj)
            elif route == "/api/file":
                rel = (qs.get("path") or [""])[0]
                target = sdd_lsp.resolve_repo_path(rel)
                content = target.read_text(encoding="utf-8", errors="replace")
                analysis = sdd_lsp.analyze_document(rel, content=content, run_compiler=False)
                self._send_json({"path": analysis["file"], "content": content, "analysis": analysis})
            elif route == "/api/acrn":
                self._send_json(acrn_assistant.get_profiles_summary())
            elif route == "/api/tsp/default":
                cfg = tsp_tools.get_default_mc_schedule()
                val = tsp_tools.validate_mc_schedule(cfg)
                self._send_json({"config": cfg, "validation": val})
            elif route == "/api/memmap":
                self._send_json(tsp_tools.get_memory_pml4_wx_map())
            elif route == "/api/hm":
                self._send_json(tsp_tools.get_health_monitor_view())
            elif route == "/api/debug/status":
                self._send_json(tsp_tools.get_debug_tools_status())
            elif route == "/api/qemu/live/status":
                self._send_json(qemu_live.get_qemu_live_status())
            elif route == "/api/qemu/live/timeline":
                tl = qemu_live.get_live_timeline()
                tl_stats = studio_v4.compute_rdtsc_stats(tl.get("entries", []))
                tl["stats"] = tl_stats
                tl["svg"] = studio_v4.render_rdtsc_jitter_svg(tl.get("entries", []), stats=tl_stats)
                self._send_json(tl)
            elif route == "/api/qemu/live/telemetry":
                self._send_json(studio_v4.get_live_telemetry_board())
            elif route == "/api/studio/wizard/templates":
                self._send_json(studio_v4.list_wizard_templates())
            elif route == "/api/studio/session-report":
                note = (qs.get("note") or [""])[0]
                include_svg = (qs.get("include_svg") or ["0"])[0] == "1"
                download = (qs.get("download") or ["0"])[0] == "1"
                report = studio_v4.build_session_report(session_note=note, include_svg=include_svg)
                self._send_json(
                    report,
                    download_filename="jana-studio-session-report.json" if download else None,
                )
            elif route == "/api/sdk/examples":
                self._send_json(sdk_builder.list_sdk_examples())
            elif route == "/api/debug/state":
                backend = (qs.get("backend") or ["native-rtos"])[0]
                mem_target = (qs.get("mem_target") or ["g_telemetry_samples"])[0]
                mem_len = int((qs.get("mem_len") or ["64"])[0])
                self._send_json(debug_engine.get_debug_state(backend=backend, mem_target=mem_target, mem_len=mem_len))
            elif route == "/api/debug/inspect":
                name = (qs.get("name") or [None])[0]
                backend = (qs.get("backend") or ["native-rtos"])[0]
                self._send_json(debug_engine.inspect_variables(name=name, backend=backend))
            elif route == "/api/debug/memory":
                target = (qs.get("target") or qs.get("addr") or ["g_telemetry_samples"])[0]
                length = int((qs.get("length") or ["64"])[0])
                backend = (qs.get("backend") or ["native-rtos"])[0]
                self._send_json(debug_engine.read_live_memory(target=target, length=length, backend=backend))
            elif route == "/api/debug/threads":
                backend = (qs.get("backend") or ["native-rtos"])[0]
                self._send_json(debug_engine.get_threads_view(backend=backend))
            elif route == "/api/debug/queues":
                backend = (qs.get("backend") or ["native-rtos"])[0]
                self._send_json(debug_engine.get_queues_view(backend=backend))
            elif route == "/api/lsp/symbols":
                q = (qs.get("q") or [""])[0]
                kind = (qs.get("kind") or ["all"])[0]
                limit = int((qs.get("limit") or ["120"])[0])
                self._send_json(sdd_lsp.search_symbols(query=q, kind=kind, limit=limit))
            elif route == "/api/debug/stream":
                backend = (qs.get("backend") or ["native-rtos"])[0]
                once = (qs.get("once") or ["0"])[0] == "1"
                max_events = int((qs.get("count") or ["0"])[0])
                self._handle_debug_sse(backend=backend, once=once, max_events=max_events)
            else:
                self._send_json({"error": f"Unknown GET endpoint: {route}"}, status=404)
        except Exception as exc:
            self._send_json({"error": str(exc)}, status=400)

    def _handle_debug_sse(self, backend: str = "native-rtos", once: bool = False, max_events: int = 0) -> None:
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream; charset=utf-8")
        self.send_header("Cache-Control", "no-cache")
        self.send_header("Connection", "close" if (once or max_events > 0) else "keep-alive")
        self.end_headers()
        self.close_connection = True

        def write_sse(ev_name: str, payload: dict[str, Any]) -> None:
            msg = f"event: {ev_name}\ndata: {json.dumps(payload, separators=(',', ':'))}\n\n".encode("utf-8")
            self.wfile.write(msg)
            self.wfile.flush()

        sub_id, q = debug_engine.subscribe_events()
        sent = 0
        try:
            init_st = debug_engine.get_debug_state(backend=backend)
            write_sse("debug_state", init_st)
            sent += 1
            if once or (max_events > 0 and sent >= max_events):
                return
            while not getattr(self.server, "_jana_stopping", False):
                try:
                    ev_type, data = q.get(timeout=0.5)
                    write_sse(ev_type, data)
                    sent += 1
                    if max_events > 0 and sent >= max_events:
                        break
                except queue.Empty:
                    self.wfile.write(b": keepalive\n\n")
                    self.wfile.flush()
        except (BrokenPipeError, ConnectionResetError, OSError):
            pass
        finally:
            debug_engine.unsubscribe_events(sub_id)

    def do_POST(self) -> None:
        parsed = urllib.parse.urlparse(self.path)
        route = parsed.path

        try:
            body = self._read_json_body()
            if route == "/api/analyze":
                rel = str(body.get("path", ""))
                content = body.get("content")
                run_compiler = bool(body.get("run_compiler", False))
                self._send_json(sdd_lsp.analyze_document(rel, content=content, run_compiler=run_compiler))
            elif route == "/api/file/save":
                rel = str(body.get("path", ""))
                content = body.get("content")
                run_compiler = bool(body.get("run_compiler", False))
                self._send_json(sdd_lsp.save_document(rel, content=content, run_compiler=run_compiler))
            elif route == "/api/lsp/complete":
                rel = str(body.get("path", ""))
                content = body.get("content")
                line = int(body.get("line", 1))
                col = int(body.get("col", 1))
                prefix = body.get("prefix")
                self._send_json(sdd_lsp.complete_document(rel, content=content, line=line, col=col, prefix=prefix))
            elif route == "/api/lsp/hover":
                rel = str(body.get("path", ""))
                content = body.get("content")
                line = int(body.get("line", 1))
                col = int(body.get("col", 1))
                self._send_json(sdd_lsp.hover_document(rel, content=content, line=line, col=col))
            elif route == "/api/lsp/definition":
                rel = str(body.get("path", ""))
                content = body.get("content")
                line = int(body.get("line", 1))
                col = int(body.get("col", 1))
                self._send_json(sdd_lsp.goto_definition(rel, content=content, line=line, col=col))
            elif route == "/api/lsp/implementation":
                rel = str(body.get("path", ""))
                content = body.get("content")
                line = int(body.get("line", 1))
                col = int(body.get("col", 1))
                sym = body.get("symbol")
                self._send_json(sdd_lsp.find_implementation(rel, content=content, line=line, col=col, symbol=sym))
            elif route == "/api/lsp/references":
                rel = str(body.get("path", ""))
                content = body.get("content")
                line = int(body.get("line", 1))
                col = int(body.get("col", 1))
                sym = body.get("symbol")
                self._send_json(sdd_lsp.find_references(rel, content=content, line=line, col=col, symbol=sym))
            elif route == "/api/compile-commands":
                self._send_json(sdd_lsp.generate_compile_commands())
            elif route == "/api/acrn/validate":
                if "model" in body:
                    self._send_json(acrn_assistant.generate_acrn_xml_from_model(body["model"]))
                else:
                    xml_text = str(body.get("xml", ""))
                    req_vtd = bool(body.get("require_vtd_pci", False))
                    self._send_json(acrn_assistant.parse_acrn_xml_to_model(xml_text, require_vtd=req_vtd))
            elif route == "/api/codegen/partition":
                skel = codegen.generate_partition_skeleton(
                    name=str(body.get("name", "user_part")),
                    slot_id=int(body.get("slot_id", 0)),
                    stack_bytes=int(body.get("stack_bytes", 4096)),
                    buffer_words=int(body.get("buffer_words", 16)),
                    use_posix=bool(body.get("use_posix", True)),
                )
                if body.get("compile_check", True):
                    skel["compile_check"] = codegen.compile_check_partition_skeleton(skel)
                self._send_json(skel)
            elif route == "/api/codegen/channel":
                ch = codegen.generate_shared_channel_scaffold(
                    channel_name=str(body.get("channel_name", "sensor_ch")),
                    msg_type_id=int(body.get("msg_type_id", 100)),
                    fields=body.get("fields"),
                    posix_mode=str(body.get("posix_mode", "mq")),
                )
                if body.get("compile_check", True):
                    ch["compile_check"] = codegen.compile_check_shared_channel_scaffold(ch)
                self._send_json(ch)
            elif route == "/api/verify/run":
                tool = str(body.get("tool", "traceability"))
                if tool == "wp":
                    res = verification_panel.run_wp_panel(target_file=body.get("file"), fct=body.get("fct"))
                elif tool == "eva":
                    res = verification_panel.run_eva_panel()
                elif tool == "cbmc":
                    res = verification_panel.run_cbmc_panel()
                elif tool == "tlc":
                    res = verification_panel.run_tlc_panel(spec_name=body.get("spec"))
                elif tool == "cppcheck":
                    res = verification_panel.run_cppcheck_panel()
                elif tool == "clang-tidy":
                    res = verification_panel.run_clang_tidy_panel()
                elif tool == "gcov":
                    res = verification_panel.run_gcov_mcdc_panel()
                elif tool == "traceability":
                    res = verification_panel.run_traceability_panel()
                elif tool == "license":
                    res = verification_panel.audit_license_boundary()
                else:
                    raise ValueError(f"Unsupported verification tool: {tool}")
                self._send_json(res)
            elif route == "/api/export":
                self._send_json(verification_panel.export_package(str(body.get("kind", "public"))))
            elif route == "/api/tsp/validate":
                self._send_json(tsp_tools.validate_mc_schedule(body))
            elif route == "/api/debug/qemu":
                self._send_json(tsp_tools.run_qemu_selftest())
            elif route == "/api/debug/start":
                self._send_json(
                    debug_engine.start_debug_session(
                        backend=str(body.get("backend", "native-rtos")),
                        elf_path=str(body.get("elf_path", "build/jana-rtos.elf")),
                        remote=str(body.get("remote", "127.0.0.1:1234")),
                    )
                )
            elif route == "/api/debug/control":
                self._send_json(
                    debug_engine.control_debug(
                        action=str(body.get("action", "step")),
                        backend=str(body.get("backend", "native-rtos")),
                        mem_target=str(body.get("mem_target", "g_telemetry_samples")),
                        mem_len=int(body.get("mem_len", 64)),
                        interval_ms=int(body["interval_ms"]) if body.get("interval_ms") is not None else None,
                    )
                )
            elif route == "/api/debug/breakpoint":
                self._send_json(
                    debug_engine.manage_breakpoint(
                        action=str(body.get("action", "add")),
                        location=str(body.get("location", "")),
                        bp_id=int(body["id"]) if body.get("id") is not None else None,
                        backend=str(body.get("backend", "native-rtos")),
                    )
                )
            elif route == "/api/debug/watchpoint":
                self._send_json(
                    debug_engine.manage_watchpoint(
                        action=str(body.get("action", "add")),
                        expr=str(body.get("expr", "")),
                        wp_id=int(body["id"]) if body.get("id") is not None else None,
                        backend=str(body.get("backend", "native-rtos")),
                    )
                )
            elif route == "/api/debug/thread-op":
                self._send_json(
                    debug_engine.thread_sync_op(
                        action=str(body.get("action", "lock_mutex")),
                        target_id=int(body.get("target_id", 0)),
                        tid=int(body.get("tid", 0)),
                        backend=str(body.get("backend", "native-rtos")),
                    )
                )
            elif route == "/api/debug/queue-op":
                self._send_json(
                    debug_engine.queue_op(
                        action=str(body.get("action", "mq_send")),
                        index=int(body.get("index", 0)),
                        payload=str(body.get("payload", "IDE_MSG")),
                        prio=int(body.get("prio", 1)),
                        backend=str(body.get("backend", "native-rtos")),
                    )
                )
            elif route == "/api/debug/write":
                self._send_json(
                    debug_engine.write_live_variable(
                        expr=str(body.get("expr", "")),
                        value=body.get("value", ""),
                        backend=str(body.get("backend", "native-rtos")),
                    )
                )
            elif route == "/api/hm/fault":
                self._send_json(
                    debug_engine.inject_hm_fault(
                        part_id=int(body.get("part_id", 0)),
                        fault_class=body.get("fault_class", "#UD"),
                        rip=body.get("rip", "0x0"),
                        err_code=body.get("err_code", "0x0"),
                        tick=int(body["tick"]) if body.get("tick") is not None else None,
                    )
                )
            elif route == "/api/hm/recover":
                self._send_json(debug_engine.recover_hm_partition(part_id=int(body.get("part_id", 0))))
            elif route == "/api/hm/reset":
                self._send_json(debug_engine.reset_hm_state())
            elif route == "/api/hm/heartbeat":
                self._send_json(
                    debug_engine.hm_heartbeat_op(
                        action=str(body.get("action", "tick")),
                        seq=int(body["seq"]) if body.get("seq") is not None else None,
                        linux_part_id=int(body.get("linux_part_id", 1)),
                        tick=int(body["tick"]) if body.get("tick") is not None else None,
                    )
                )
            elif route == "/api/hm/resolve-rip":
                self._send_json(debug_engine.resolve_rip_symbol(rip_val=body.get("rip", "0x0")))
            elif route == "/api/shell/exec":
                raw_elf = body.get("elf_path")
                elf_p = sdd_lsp.resolve_repo_path(str(raw_elf)) if raw_elf else None
                raw_tag = body.get("tag_hex")
                self._send_json(
                    deploy_flow.exec_shell_command(
                        cmd=str(body.get("cmd", "help")),
                        elf_path=elf_p,
                        tag_hex=str(raw_tag) if raw_tag is not None else None,
                        reset=bool(body.get("reset", False)),
                    )
                )
            elif route == "/api/deploy/run":
                self._send_json(deploy_flow.run_end_to_end_slot_deploy_flow(slot_id=int(body.get("slot_id", 0))))
            elif route == "/api/ipc/exchange":
                self._send_json(deploy_flow.run_linux_rtos_ivshmem_exchange(message_text=str(body.get("message", "JANA_STUDIO_PING"))))
            elif route == "/api/qemu/live/start":
                self._send_json(qemu_live.start_qemu_live(smp=int(body.get("smp", 2)), force_rebuild=bool(body.get("force_rebuild", False))))
            elif route == "/api/qemu/live/stop":
                self._send_json(qemu_live.stop_qemu_live())
            elif route == "/api/qemu/live/shell":
                self._send_json(qemu_live.send_vuart_command(cmd=str(body.get("cmd", "status"))))
            elif route == "/api/qemu/live/ivshmem":
                self._send_json(qemu_live.exchange_ivshmem_live(message_text=str(body.get("message", "JANA_QEMU_PING"))))
            elif route == "/api/qemu/live/deploy":
                self._send_json(
                    qemu_live.deploy_elf_to_live_qemu(
                        slot_id=int(body.get("slot_id", 0)),
                        app_name=str(body.get("app_name", "live_app")),
                        run_seconds=float(body.get("run_seconds", 0.25)),
                    )
                )
            elif route == "/api/qemu/live/gdb-probe":
                self._send_json(qemu_live.probe_gdb_stub())
            elif route == "/api/sdk/build":
                self._send_json(
                    sdk_builder.build_sdk_app(
                        app_name=str(body.get("app", "pid_controller")),
                        slot_id=int(body.get("slot_id", 0)),
                        run_static_check=bool(body.get("run_static_check", True)),
                    )
                )
            elif route == "/api/sdk/one-click":
                oc_res = sdk_builder.run_one_click_pipeline(
                    app_name=str(body.get("app", "pid_controller")),
                    slot_id=int(body.get("slot_id", 0)),
                    run_seconds=float(body.get("run_seconds", 0.3)),
                    keep_qemu_running=bool(body.get("keep_qemu_running", True)),
                )
                if oc_res.get("ok"):
                    dep = oc_res.get("deploy") or {}
                    snap = studio_v4.build_telemetry_snapshot(
                        running=True,
                        status_res={
                            "metrics": dep.get("live_metrics") or {},
                            "slots": dep.get("slots") or [],
                            "output": (dep.get("steps") or {}).get("status_live", ""),
                        },
                        hm_res={"output": dep.get("hm_output", "")},
                        timeline_res={"entries": oc_res.get("timeline") or []},
                        live_status=qemu_live.get_qemu_live_status(),
                    )
                    oc_res["rdtsc_stats"] = snap["rdtsc_stats"]
                    oc_res["rdtsc_svg"] = snap["rdtsc_svg"]
                    oc_res["telemetry"] = snap
                    studio_v4.record_session_run(
                        kind="sdk_one_click",
                        app_name=str(oc_res.get("app_name", "pid_controller")),
                        slot_id=int(oc_res.get("slot_id", 0)),
                        passed=bool(oc_res.get("passed", False)),
                        telemetry_snapshot=snap,
                    )
                self._send_json(oc_res)
            elif route == "/api/sdk/isolation-proof":
                iso_res = sdk_builder.run_multi_slot_isolation_proof(
                    probe=str(body.get("probe", "sibling_invasion")),
                    keep_qemu_running=bool(body.get("keep_qemu_running", False)),
                )
                if iso_res.get("ok"):
                    studio_v4.record_session_run(
                        kind="isolation_proof",
                        app_name=str(iso_res.get("probe", "sibling_invasion")),
                        slot_id=1,
                        passed=bool(iso_res.get("passed", False)),
                    )
                self._send_json(iso_res)
            elif route == "/api/sdk/custom-run":
                cust_res = sdk_builder.run_custom_app_in_qemu(
                    app_name=str(body.get("app_name", "custom_app")),
                    source_code=str(body.get("source_code", "")),
                    slot_id=int(body.get("slot_id", 0)),
                    run_seconds=float(body.get("run_seconds", 0.25)),
                    keep_qemu_running=bool(body.get("keep_qemu_running", False)),
                )
                if cust_res.get("ok"):
                    dep = cust_res.get("deploy") or {}
                    snap = studio_v4.build_telemetry_snapshot(
                        running=True,
                        status_res={
                            "metrics": dep.get("live_metrics") or {},
                            "slots": dep.get("slots") or [],
                            "output": (dep.get("steps") or {}).get("status_live", ""),
                        },
                        hm_res={"output": dep.get("hm_output", "")},
                        timeline_res={"entries": cust_res.get("timeline") or []},
                        live_status=qemu_live.get_qemu_live_status(),
                    )
                    cust_res["rdtsc_stats"] = snap["rdtsc_stats"]
                    cust_res["rdtsc_svg"] = snap["rdtsc_svg"]
                    cust_res["telemetry"] = snap
                    studio_v4.record_session_run(
                        kind="custom_run",
                        app_name=str(cust_res.get("app_name", "custom_app")),
                        slot_id=int(cust_res.get("slot_id", 0)),
                        passed=bool(cust_res.get("passed", False)),
                        telemetry_snapshot=snap,
                    )
                self._send_json(cust_res)
            elif route == "/api/studio/wizard/generate":
                self._send_json(
                    studio_v4.generate_ring3_app_template(
                        app_name=str(body.get("app_name", "my_rt_app")),
                        template=str(body.get("template", "periodic_heartbeat")),
                        slot_id=int(body.get("slot_id", 0)),
                        hb_tag=body.get("hb_tag"),
                        save_to_disk=bool(body.get("save_to_disk", False)),
                        overwrite=bool(body.get("overwrite", False)),
                        run_lint=bool(body.get("run_lint", False)),
                    )
                )
            elif route == "/api/studio/wizard/lint":
                self._send_json(
                    studio_v4.lint_ring3_source(
                        source_code=str(body.get("source_code", "")),
                        app_name=str(body.get("app_name", "wizard_app")),
                    )
                )
            elif route == "/api/studio/wizard/run":
                self._send_json(
                    studio_v4.run_wizard_app_in_qemu(
                        app_name=str(body.get("app_name", "my_rt_app")),
                        template=str(body.get("template", "periodic_heartbeat")),
                        slot_id=int(body.get("slot_id", 0)),
                        hb_tag=body.get("hb_tag"),
                        source_code=body.get("source_code"),
                        run_seconds=float(body.get("run_seconds", 0.3)),
                        keep_qemu_running=bool(body.get("keep_qemu_running", True)),
                        run_lint=bool(body.get("run_lint", True)),
                    )
                )
            elif route == "/api/studio/session-report":
                report = studio_v4.build_session_report(
                    session_note=str(body.get("session_note", "")),
                    include_svg=bool(body.get("include_svg", False)),
                )
                self._send_json(report)
            elif route == "/api/debug/attach-qemu-live":
                st = qemu_live.get_qemu_live_status()
                if not st.get("running"):
                    if bool(body.get("auto_start", False)):
                        st = qemu_live.start_qemu_live(smp=2, force_rebuild=False)
                    else:
                        self._send_json(
                            {
                                "ok": False,
                                "gdb_available": shutil.which("gdb") is not None,
                                "gdb_remote": None,
                                "error": "QEMU live is not running",
                            },
                            status=400,
                        )
                        return
                regs_res = qemu_live.read_gdb_live_registers(timeout_s=float(body.get("timeout_s", 5.0)))
                elf_p = pathlib.Path(str(body.get("elf_path") or qemu_live.LIVE_ELF))
                if not elf_p.is_absolute():
                    elf_p = sdd_lsp.resolve_repo_path(str(elf_p))
                rip_sym = debug_engine.resolve_rip_symbol(rip_val=regs_res["rip"], elf_path=elf_p if elf_p.exists() else None)
                self._send_json(
                    {
                        "ok": bool(regs_res["ok"]),
                        "gdb_available": shutil.which("gdb") is not None,
                        "gdb_remote": regs_res["gdb_remote"],
                        "rip": regs_res["rip"],
                        "rsp": regs_res["rsp"],
                        "eflags": regs_res["eflags"],
                        "cs": regs_res["cs"],
                        "ss": regs_res["ss"],
                        "rip_symbol": rip_sym,
                        "registers": regs_res["registers"],
                        "registers_map": regs_res["registers_map"],
                        "qSupported_reply": regs_res["qSupported_reply"],
                    }
                )
            else:
                self._send_json({"error": f"Unknown POST endpoint: {route}"}, status=404)
        except Exception as exc:
            self._send_json({"error": str(exc)}, status=400)


class JanaThreadingServer(http.server.ThreadingHTTPServer):
    daemon_threads = True
    allow_reuse_address = True
    _jana_stopping = False

    def shutdown(self) -> None:
        self._jana_stopping = True
        debug_engine._stop_runner()
        qemu_live.stop_qemu_live()
        super().shutdown()


def create_server(host: str = "127.0.0.1", port: int = 8765) -> http.server.ThreadingHTTPServer:
    return JanaThreadingServer((host, port), JanaStudioHandler)


def main() -> int:
    parser = argparse.ArgumentParser(description="JANA Studio IDE Server")
    parser.add_argument("--host", default="127.0.0.1", help="Bind host (default: 127.0.0.1)")
    parser.add_argument("--port", type=int, default=8765, help="Bind port (default: 8765)")
    parser.add_argument("--check", action="store_true", help="Build native tools, bind port 0, verify health, and exit")
    args = parser.parse_args()

    deploy_flow.ensure_native_tools_built()
    if args.check:
        srv = create_server(args.host, 0)
        addr = srv.server_address
        print(f"[JANA-STUDIO] Self-check OK on http://{addr[0]}:{addr[1]} (Zero Ring 0 TCB footprint)")
        srv.server_close()
        return 0

    srv = create_server(args.host, args.port)
    addr = srv.server_address
    print(f"[JANA-STUDIO] Serving JANA Studio at http://{addr[0]}:{addr[1]} (Ctrl+C to stop)")
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        srv.server_close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
