#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""
JANA Studio — SDD Project Indexer, compile_commands.json, clangd LSP & C11/ACSL/TLA+ Fallback.
@req HLR-IDE-001, HLR-SYS-003, HLR-POSIX-001
@llr LLR-IDE-001
"""

from __future__ import annotations

import json
import pathlib
import re
import shutil
import subprocess
import tempfile
from typing import Any

from ide import BUILD_DIR, CERT_ROOT, REPO_ROOT

PUBLIC_SOURCE_DIRS = [
    "include",
    "kernel",
    "posix",
    "shell",
    "drivers",
    "arch",
    "configs",
    "tests",
    "scripts",
    "ide",
    "docs",
]

KERNEL_C_SOURCES = [
    "kernel/tsp_sched.c",
    "kernel/mc_sched.c",
    "kernel/space_part.c",
    "kernel/spsc_ring.c",
    "kernel/ivshmem_ipc.c",
    "kernel/slot_loader.c",
    "kernel/hm.c",
    "kernel/power_mgr.c",
    "kernel/kmain.c",
    "posix/posix_time.c",
    "posix/posix_io.c",
    "posix/posix_pthread.c",
    "posix/posix_ipc.c",
    "posix/posix_api.c",
    "shell/jana_shell.c",
    "drivers/vuart.c",
    "drivers/ivshmem.c",
    "drivers/ring3_eth.c",
    "drivers/ring3_vtd_io.c",
    "drivers/ring3_nvme.c",
    "arch/x86_64/smp.c",
    "arch/x86_64/idt.c",
]

HOST_C_SOURCES = [
    "tests/test_tsp_sched.c",
    "ide/native/jana_shell_bridge.c",
    "ide/native/jana_linux_peer.c",
]

FREESTANDING_CFLAGS = [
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
    "-ffreestanding",
    "-nostdlib",
    "-mcmodel=small",
    "-mno-red-zone",
    "-mgeneral-regs-only",
    "-mno-mmx",
    "-mno-sse",
    "-mno-sse2",
    "-mno-80387",
    "-fno-pie",
    "-fno-pic",
    "-fno-stack-protector",
    "-fno-strict-aliasing",
    "-fno-common",
    "-fwrapv-pointer",
]

HOST_CFLAGS = [
    "-std=c11",
    "-O2",
    "-Wall",
    "-Wextra",
    "-Werror",
    "-Wpedantic",
    "-Wconversion",
    "-Wsign-conversion",
    "-Wshadow",
    "-Wvla",
    "-Wstack-usage=1024",
]

PSE51_PSE52_ALLOWED_HEADERS = {
    "errno.h",
    "fcntl.h",
    "mqueue.h",
    "pthread.h",
    "sched.h",
    "semaphore.h",
    "stdbool.h",
    "stddef.h",
    "stdint.h",
    "sys/mman.h",
    "time.h",
    "unistd.h",
}

LEGACY_BRAND = "AE" + "GIS"
FORBIDDEN_HEAP_RE = re.compile(r"\b(malloc|calloc|realloc|free|sbrk|alloca)\s*\(")
VLA_HINT_RE = re.compile(
    r"\b(?:const\s+|unsigned\s+|signed\s+)?"
    r"(?:uint8_t|uint16_t|uint32_t|uint64_t|int8_t|int16_t|int32_t|int64_t|char|size_t|int|long|short|bool)"
    r"\s+[a-zA-Z_][a-zA-Z0-9_]*\s*\[\s*(?!sizeof\b)([a-z_][a-zA-Z0-9_\s+\-*/%]*)\s*\]\s*(?:=|;)"
)
SYS_INCLUDE_RE = re.compile(r"^\s*#\s*include\s*<([^>]+)>")
REQ_TAG_RE = re.compile(r"(?:@req|@llr|Rastreabilidade:)\s*([^\n*]+)")
ID_RE = re.compile(r"\b(HLR-[A-Z0-9-]+|LLR-[A-Z0-9-]+)\b")
ACSL_BLOCK_RE = re.compile(r"/\*@(.*?)\*/", re.DOTALL)


def resolve_repo_path(rel_path: str) -> pathlib.Path:
    cleaned = rel_path.strip().lstrip("/\\")
    candidate = (REPO_ROOT / cleaned).resolve()
    root_res = REPO_ROOT.resolve()
    if candidate != root_res and root_res not in candidate.parents:
        raise ValueError(f"Path outside repository root rejected: {rel_path}")
    return candidate


def list_project_files() -> dict[str, Any]:
    files: list[dict[str, Any]] = []
    exts = {".c", ".h", ".S", ".ld", ".py", ".tla", ".cfg", ".xml", ".md", ".sh", ".json", ".js", ".css", ".html"}
    for folder in PUBLIC_SOURCE_DIRS:
        base = REPO_ROOT / folder
        if not base.exists():
            continue
        for p in sorted(base.rglob("*")):
            if p.is_file() and p.suffix in exts and "__pycache__" not in p.parts:
                rel = str(p.relative_to(REPO_ROOT)).replace("\\", "/")
                files.append(
                    {
                        "path": rel,
                        "ext": p.suffix,
                        "license": "Apache-2.0",
                        "scope": "public",
                        "size": p.stat().st_size,
                    }
                )
    if CERT_ROOT.exists():
        for p in sorted(CERT_ROOT.rglob("*")):
            if p.is_file() and p.suffix in exts and "__pycache__" not in p.parts:
                rel = str(p.relative_to(REPO_ROOT)).replace("\\", "/")
                files.append(
                    {
                        "path": rel,
                        "ext": p.suffix,
                        "license": "Proprietary",
                        "scope": "certification",
                        "size": p.stat().st_size,
                    }
                )

    return {
        "project_name": "JANA RTOS Workstation",
        "methodology": "SDD + DO-178C DAL-A / DO-333 / CAST-32A",
        "posix_profile": "IEEE 1003.1-2017 / PSE51 + deterministic PSE52",
        "clangd_available": shutil.which("clangd") is not None,
        "certification_present": CERT_ROOT.exists(),
        "file_count": len(files),
        "files": files,
    }


def generate_compile_commands(output_path: pathlib.Path | None = None) -> dict[str, Any]:
    if output_path is None:
        output_path = BUILD_DIR / "compile_commands.json"
    output_path.parent.mkdir(parents=True, exist_ok=True)

    entries: list[dict[str, Any]] = []
    compiler = shutil.which("clang") or shutil.which("gcc") or "gcc"

    for rel in KERNEL_C_SOURCES:
        if not (REPO_ROOT / rel).exists():
            continue
        cmd = [
            compiler,
            *FREESTANDING_CFLAGS,
            "-Iinclude",
            "-Iinclude/posix",
            "-Iarch/x86_64",
            "-c",
            rel,
            "-o",
            f"build/obj/{pathlib.Path(rel).stem}.o",
        ]
        entries.append(
            {
                "directory": str(REPO_ROOT),
                "arguments": cmd,
                "file": str(REPO_ROOT / rel),
                "profile": "freestanding-rtos",
            }
        )

    for rel in HOST_C_SOURCES:
        if not (REPO_ROOT / rel).exists():
            continue
        cmd = [
            compiler,
            *HOST_CFLAGS,
            "-Iinclude",
            "-c",
            rel,
            "-o",
            f"build/host/{pathlib.Path(rel).stem}.o",
        ]
        entries.append(
            {
                "directory": str(REPO_ROOT),
                "arguments": cmd,
                "file": str(REPO_ROOT / rel),
                "profile": "host-no-posix-include",
            }
        )

    output_path.write_text(json.dumps(entries, indent=2), encoding="utf-8")
    try:
        rel_out = str(output_path.resolve().relative_to(REPO_ROOT.resolve())).replace("\\", "/")
    except ValueError:
        rel_out = str(output_path)
    return {
        "compile_commands_path": rel_out,
        "entry_count": len(entries),
        "clangd_available": shutil.which("clangd") is not None,
    }


def validate_acsl(content: str, rel_path: str) -> list[dict[str, Any]]:
    diags: list[dict[str, Any]] = []
    open_count = content.count("/*@")
    close_count = len(re.findall(r"/\*@.*?\*/", content, re.DOTALL))
    if open_count > close_count:
        diags.append(
            {
                "file": rel_path,
                "line": 1,
                "col": 1,
                "severity": "error",
                "source": "acsl-validator",
                "message": "Unclosed /*@ ... */ ACSL annotation block detected.",
            }
        )

    for m in ACSL_BLOCK_RE.finditer(content):
        block = m.group(1)
        start_line = content[: m.start()].count("\n") + 1
        assert_count = len(re.findall(r"\bassert\b", block))
        if assert_count > 1:
            diags.append(
                {
                    "file": rel_path,
                    "line": start_line,
                    "col": 1,
                    "severity": "warning",
                    "source": "acsl-kaizen",
                    "message": "Multiple 'assert' statements inside one /*@ ... */ block (split into separate blocks per AGENTS.md).",
                }
            )
        if re.search(r"\baxiom\b", block):
            diags.append(
                {
                    "file": rel_path,
                    "line": start_line,
                    "col": 1,
                    "severity": "error",
                    "source": "acsl-kaizen",
                    "message": "Unproven ACSL 'axiom' is forbidden by AGENTS.md Section 2.",
                }
            )
        if "behavior " in block and ("complete behaviors" not in block or "disjoint behaviors" not in block):
            diags.append(
                {
                    "file": rel_path,
                    "line": start_line,
                    "col": 1,
                    "severity": "warning",
                    "source": "acsl-validator",
                    "message": "Contract uses 'behavior' without both 'complete behaviors;' and 'disjoint behaviors;'.",
                }
            )
    return diags


def validate_tlaplus(content: str, rel_path: str) -> list[dict[str, Any]]:
    diags: list[dict[str, Any]] = []
    mod_match = re.search(r"-{4,}\s*MODULE\s+([A-Za-z0-9_]+)\s*-{4,}", content)
    if not mod_match:
        diags.append(
            {
                "file": rel_path,
                "line": 1,
                "col": 1,
                "severity": "error",
                "source": "tlaplus-validator",
                "message": "Missing TLA+ module header '---- MODULE <Name> ----'.",
            }
        )
    else:
        mod_name = mod_match.group(1)
        expected = pathlib.Path(rel_path).stem
        if mod_name != expected:
            diags.append(
                {
                    "file": rel_path,
                    "line": content[: mod_match.start()].count("\n") + 1,
                    "col": 1,
                    "severity": "warning",
                    "source": "tlaplus-validator",
                    "message": f"Module name '{mod_name}' differs from filename '{expected}'.",
                }
            )
    if not re.search(r"^={4,}\s*$", content, re.MULTILINE):
        diags.append(
            {
                "file": rel_path,
                "line": max(1, len(content.splitlines())),
                "col": 1,
                "severity": "error",
                "source": "tlaplus-validator",
                "message": "Missing TLA+ module footer '===='.",
            }
        )
    for required_sym in ("Init", "Next"):
        if not re.search(rf"^{required_sym}\s*==", content, re.MULTILINE):
            diags.append(
                {
                    "file": rel_path,
                    "line": 1,
                    "col": 1,
                    "severity": "warning",
                    "source": "tlaplus-validator",
                    "message": f"TLA+ specification does not define '{required_sym} =='.",
                }
            )
    cfg_path = REPO_ROOT / pathlib.Path(rel_path).with_suffix(".cfg")
    if not cfg_path.exists():
        diags.append(
            {
                "file": rel_path,
                "line": 1,
                "col": 1,
                "severity": "warning",
                "source": "tlaplus-validator",
                "message": f"Companion TLC configuration file '{cfg_path.name}' not found.",
            }
        )
    return diags


def validate_c_freestanding_and_sdd(content: str, rel_path: str) -> list[dict[str, Any]]:
    diags: list[dict[str, Any]] = []
    lines = content.splitlines()
    is_public = not rel_path.startswith("certification/")

    if is_public and "SPDX-License-Identifier: Apache-2.0" not in "\n".join(lines[:10]):
        diags.append(
            {
                "file": rel_path,
                "line": 1,
                "col": 1,
                "severity": "warning",
                "source": "sdd-license",
                "message": "Public file missing 'SPDX-License-Identifier: Apache-2.0' in header.",
            }
        )

    is_rtos_c = rel_path.startswith(("kernel/", "posix/", "shell/", "drivers/", "arch/", "include/"))
    for idx, line in enumerate(lines, start=1):
        if LEGACY_BRAND in line.upper() and rel_path != "AGENTS.md":
            diags.append(
                {
                    "file": rel_path,
                    "line": idx,
                    "col": 1,
                    "severity": "error",
                    "source": "sdd-brand",
                    "message": "Forbidden legacy brand reference found; use JANA RTOS Workstation.",
                }
            )
        if is_rtos_c:
            m_inc = SYS_INCLUDE_RE.match(line)
            if m_inc:
                hdr = m_inc.group(1).strip()
                if hdr not in PSE51_PSE52_ALLOWED_HEADERS:
                    diags.append(
                        {
                            "file": rel_path,
                            "line": idx,
                            "col": 1,
                            "severity": "error",
                            "source": "c11-freestanding",
                            "message": f"Header <{hdr}> is outside freestanding C11 / PSE51-PSE52 allowlist.",
                        }
                    )
            m_heap = FORBIDDEN_HEAP_RE.search(line)
            if m_heap:
                diags.append(
                    {
                        "file": rel_path,
                        "line": idx,
                        "col": m_heap.start() + 1,
                        "severity": "error",
                        "source": "c11-freestanding",
                        "message": f"Dynamic memory API '{m_heap.group(1)}()' is strictly forbidden (HLR-SYS-003).",
                    }
                )
            if VLA_HINT_RE.search(line):
                diags.append(
                    {
                        "file": rel_path,
                        "line": idx,
                        "col": 1,
                        "severity": "error",
                        "source": "c11-freestanding",
                        "message": "Potential Variable-Length Array (VLA) forbidden by -Wvla (HLR-SYS-003).",
                    }
                )

    if rel_path.endswith(".c") and is_rtos_c:
        diags.extend(validate_acsl(content, rel_path))
    elif rel_path.endswith(".h") and is_rtos_c:
        diags.extend(validate_acsl(content, rel_path))
    return diags


def _parse_lsp_messages(raw_bytes: bytes) -> list[dict[str, Any]]:
    messages: list[dict[str, Any]] = []
    idx = 0
    n = len(raw_bytes)
    while idx < n:
        hdr_end = raw_bytes.find(b"\r\n\r\n", idx)
        if hdr_end < 0:
            break
        header = raw_bytes[idx:hdr_end].decode("ascii", errors="replace")
        m_len = re.search(r"Content-Length:\s*(\d+)", header, re.IGNORECASE)
        if not m_len:
            break
        body_len = int(m_len.group(1))
        body_start = hdr_end + 4
        body_end = body_start + body_len
        if body_end > n:
            break
        try:
            messages.append(json.loads(raw_bytes[body_start:body_end].decode("utf-8", errors="replace")))
        except json.JSONDecodeError:
            pass
        idx = body_end
    return messages


def _flatten_lsp_symbols(items: list[dict[str, Any]], out: list[dict[str, Any]]) -> None:
    for sym in items:
        rng = sym.get("range")
        if not isinstance(rng, dict):
            rng = sym.get("location", {}).get("range", {})
        start = rng.get("start", {})
        out.append({"name": sym.get("name", ""), "kind": sym.get("kind", 12), "line": int(start.get("line", 0)) + 1})
        children = sym.get("children")
        if isinstance(children, list) and children:
            _flatten_lsp_symbols(children, out)


def query_clangd_symbols(rel_path: str, content: str) -> dict[str, Any]:
    """Use clangd LSP over stdio when installed, or return deterministic fallback symbols."""
    clangd_bin = shutil.which("clangd")
    if clangd_bin is None:
        symbols = []
        fn_re = re.compile(
            r"^(?:static\s+)?(?:inline\s+)?[a-zA-Z_][a-zA-Z0-9_\s\*]*?\b([a-zA-Z_][a-zA-Z0-9_]*)\s*\([^;{]*\)\s*\{",
            re.MULTILINE,
        )
        for m in fn_re.finditer(content):
            name = m.group(1)
            if name not in {"if", "for", "while", "switch", "else"}:
                line = content[: m.start()].count("\n") + 1
                symbols.append({"name": name, "kind": "Function", "line": line})
        return {
            "provider": "fallback-c11-sdd",
            "clangd_available": False,
            "symbols": symbols,
        }

    generate_compile_commands()
    uri = (REPO_ROOT / rel_path).resolve().as_uri()
    root_uri = REPO_ROOT.resolve().as_uri()
    messages = [
        {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"processId": None, "rootUri": root_uri, "capabilities": {}}},
        {"jsonrpc": "2.0", "method": "initialized", "params": {}},
        {"jsonrpc": "2.0", "method": "textDocument/didOpen", "params": {"textDocument": {"uri": uri, "languageId": "c", "version": 1, "text": content}}},
        {"jsonrpc": "2.0", "id": 2, "method": "textDocument/documentSymbol", "params": {"textDocument": {"uri": uri}}},
        {"jsonrpc": "2.0", "id": 3, "method": "shutdown", "params": None},
        {"jsonrpc": "2.0", "method": "exit", "params": None},
    ]
    payload = b""
    for msg in messages:
        body = json.dumps(msg).encode("utf-8")
        payload += f"Content-Length: {len(body)}\r\n\r\n".encode("ascii") + body

    proc = subprocess.run(
        [clangd_bin, f"--compile-commands-dir={BUILD_DIR}", "--log=error"],
        input=payload,
        capture_output=True,
        timeout=15,
    )
    symbols: list[dict[str, Any]] = []
    for obj in _parse_lsp_messages(proc.stdout):
        if obj.get("id") == 2 and isinstance(obj.get("result"), list):
            _flatten_lsp_symbols(obj["result"], symbols)
    return {
        "provider": "clangd-lsp",
        "clangd_available": True,
        "symbols": symbols,
    }


def run_syntax_compiler_check(rel_path: str, content: str | None = None) -> list[dict[str, Any]]:
    if not rel_path.endswith(".c"):
        return []
    compiler = shutil.which("gcc") or shutil.which("clang")
    if not compiler:
        return []

    is_kernel = rel_path in KERNEL_C_SOURCES or rel_path.startswith(("kernel/", "posix/", "shell/", "drivers/", "arch/"))
    tmp_ctx: tempfile.TemporaryDirectory[str] | None = None
    target_arg = rel_path
    tmp_file_str: str | None = None

    try:
        if content is not None:
            tmp_ctx = tempfile.TemporaryDirectory(prefix="jana_syntax_")
            tmp_file = pathlib.Path(tmp_ctx.name) / pathlib.Path(rel_path).name
            tmp_file.write_text(content, encoding="utf-8")
            target_arg = str(tmp_file)
            tmp_file_str = str(tmp_file).replace("\\", "/")

        if is_kernel:
            cmd = [compiler, *FREESTANDING_CFLAGS, "-Iinclude", "-Iinclude/posix", "-Iarch/x86_64", "-fsyntax-only", target_arg]
        else:
            cmd = [compiler, *HOST_CFLAGS, "-Iinclude", "-fsyntax-only", target_arg]

        proc = subprocess.run(cmd, cwd=str(REPO_ROOT), text=True, capture_output=True, timeout=20)
    finally:
        if tmp_ctx is not None:
            tmp_ctx.cleanup()

    diags: list[dict[str, Any]] = []
    for line in proc.stderr.splitlines():
        m = re.match(r"^([^:]+):(\d+):(\d+):\s*(warning|error|fatal error):\s*(.+)$", line)
        if m:
            diag_file = m.group(1).replace("\\", "/")
            if tmp_file_str is not None and diag_file == tmp_file_str:
                diag_file = rel_path
            diags.append(
                {
                    "file": diag_file,
                    "line": int(m.group(2)),
                    "col": int(m.group(3)),
                    "severity": "error" if "error" in m.group(4) else "warning",
                    "source": pathlib.Path(compiler).name,
                    "message": m.group(5),
                }
            )
    return diags


def analyze_document(rel_path: str, content: str | None = None, run_compiler: bool = False) -> dict[str, Any]:
    target = resolve_repo_path(rel_path)
    provided_content = content is not None
    if content is None:
        content = target.read_text(encoding="utf-8")

    norm_rel = str(target.relative_to(REPO_ROOT)).replace("\\", "/")
    diags: list[dict[str, Any]] = []
    lang = "text"

    if norm_rel.endswith((".c", ".h")):
        lang = "c11-acsl"
        diags.extend(validate_c_freestanding_and_sdd(content, norm_rel))
        if run_compiler and norm_rel.endswith(".c"):
            diags.extend(run_syntax_compiler_check(norm_rel, content=content if provided_content else None))
    elif norm_rel.endswith((".tla", ".cfg")):
        lang = "tlaplus"
        if norm_rel.endswith(".tla"):
            diags.extend(validate_tlaplus(content, norm_rel))
    elif norm_rel.endswith(".xml"):
        lang = "acrn-xml"

    reqs: list[str] = []
    for m in REQ_TAG_RE.finditer(content):
        for rid in ID_RE.findall(m.group(1)):
            if rid not in reqs:
                reqs.append(rid)

    lsp_info = query_clangd_symbols(norm_rel, content) if lang == "c11-acsl" else {"provider": lang, "clangd_available": shutil.which("clangd") is not None, "symbols": []}

    return {
        "file": norm_rel,
        "language": lang,
        "lsp_provider": lsp_info["provider"],
        "clangd_available": lsp_info["clangd_available"],
        "symbols": lsp_info["symbols"],
        "traceability_ids": reqs,
        "diagnostics": diags,
        "error_count": sum(1 for d in diags if d["severity"] == "error"),
        "warning_count": sum(1 for d in diags if d["severity"] == "warning"),
        "line_count": len(content.splitlines()),
    }
