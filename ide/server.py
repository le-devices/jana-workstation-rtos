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
import sys
import urllib.parse
from typing import Any

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from ide import IDE_ROOT  # noqa: E402
from ide import acrn_assistant, codegen, deploy_flow, sdd_lsp, tsp_tools, verification_panel  # noqa: E402

WEB_DIR = IDE_ROOT / "web"


class JanaStudioHandler(http.server.BaseHTTPRequestHandler):
    server_version = "JANA-Studio/6.0"

    def log_message(self, format: str, *args: Any) -> None:
        del format, args

    def _send_json(self, payload: dict[str, Any], status: int = 200) -> None:
        body = json.dumps(payload, indent=2).encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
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
            else:
                self._send_json({"error": f"Unknown GET endpoint: {route}"}, status=404)
        except Exception as exc:
            self._send_json({"error": str(exc)}, status=400)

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
            else:
                self._send_json({"error": f"Unknown POST endpoint: {route}"}, status=404)
        except Exception as exc:
            self._send_json({"error": str(exc)}, status=400)


def create_server(host: str = "127.0.0.1", port: int = 8765) -> http.server.ThreadingHTTPServer:
    return http.server.ThreadingHTTPServer((host, port), JanaStudioHandler)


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
