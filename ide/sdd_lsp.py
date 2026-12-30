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
    "ide/native/jana_debug_engine.c",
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


C11_KEYWORDS_TYPES = [
    ("uint8_t", "Type", "stdint.h — unsigned 8-bit integer (1B)"),
    ("uint16_t", "Type", "stdint.h — unsigned 16-bit integer (2B)"),
    ("uint32_t", "Type", "stdint.h — unsigned 32-bit integer (4B)"),
    ("uint64_t", "Type", "stdint.h — unsigned 64-bit integer (8B)"),
    ("int8_t", "Type", "stdint.h — signed 8-bit integer (1B)"),
    ("int16_t", "Type", "stdint.h — signed 16-bit integer (2B)"),
    ("int32_t", "Type", "stdint.h — signed 32-bit integer (4B)"),
    ("int64_t", "Type", "stdint.h — signed 64-bit integer (8B)"),
    ("size_t", "Type", "stddef.h — unsigned size type"),
    ("ssize_t", "Type", "unistd.h — signed size type"),
    ("bool", "Type", "stdbool.h — C11 boolean"),
    ("true", "Keyword", "stdbool.h — boolean true"),
    ("false", "Keyword", "stdbool.h — boolean false"),
    ("void", "Keyword", "C11 void type"),
    ("static", "Keyword", "C11 static linkage / storage"),
    ("inline", "Keyword", "C11 inline function"),
    ("const", "Keyword", "C11 immutable qualifier"),
    ("typedef", "Keyword", "C11 type alias"),
    ("struct", "Keyword", "C11 composite struct"),
    ("enum", "Keyword", "C11 enumeration"),
    ("_Static_assert", "Keyword", "C11 compile-time assertion"),
    ("sizeof", "Keyword", "C11 compile-time byte size operator"),
    ("return", "Keyword", "C11 function return"),
    ("if", "Keyword", "C11 conditional branch"),
    ("else", "Keyword", "C11 alternate branch"),
    ("for", "Keyword", "C11 bounded loop"),
    ("while", "Keyword", "C11 loop"),
    ("switch", "Keyword", "C11 multi-way branch"),
]

POSIX_PSE51_PSE52_ITEMS = [
    ("clock_gettime", "Function", "int clock_gettime(clockid_t clk_id, struct timespec *tp) — POSIX PSE51"),
    ("clock_getres", "Function", "int clock_getres(clockid_t clk_id, struct timespec *res) — POSIX PSE51"),
    ("clock_nanosleep", "Function", "int clock_nanosleep(clockid_t clk_id, int flags, const struct timespec *req, struct timespec *rem)"),
    ("CLOCK_MONOTONIC", "Macro", "POSIX monotonic clock identifier"),
    ("TIMER_ABSTIME", "Macro", "clock_nanosleep absolute time flag"),
    ("sched_get_priority_min", "Function", "int sched_get_priority_min(int policy) — POSIX PSE51"),
    ("sched_get_priority_max", "Function", "int sched_get_priority_max(int policy) — POSIX PSE51"),
    ("SCHED_FIFO", "Macro", "POSIX deterministic FIFO scheduling policy"),
    ("SCHED_RR", "Macro", "POSIX round-robin scheduling policy"),
    ("sysconf", "Function", "long sysconf(int name) — query _SC_NPROCESSORS_CONF / _SC_NPROCESSORS_ONLN"),
    ("_SC_NPROCESSORS_CONF", "Macro", "Configured processor count"),
    ("_SC_NPROCESSORS_ONLN", "Macro", "Online processor count"),
    ("pthread_create", "Function", "int pthread_create(pthread_t *thread, const pthread_attr_t *attr, void *(*start)(void *), void *arg)"),
    ("pthread_attr_init", "Function", "int pthread_attr_init(pthread_attr_t *attr)"),
    ("pthread_attr_setschedparam", "Function", "int pthread_attr_setschedparam(pthread_attr_t *attr, const struct sched_param *param)"),
    ("pthread_mutex_init", "Function", "int pthread_mutex_init(pthread_mutex_t *mutex, const pthread_mutexattr_t *attr)"),
    ("pthread_mutex_lock", "Function", "int pthread_mutex_lock(pthread_mutex_t *mutex)"),
    ("pthread_mutex_unlock", "Function", "int pthread_mutex_unlock(pthread_mutex_t *mutex)"),
    ("pthread_mutexattr_setprotocol", "Function", "int pthread_mutexattr_setprotocol(pthread_mutexattr_t *attr, int protocol)"),
    ("PTHREAD_PRIO_PROTECT", "Macro", "Priority ceiling mutex protocol (zero priority inversion)"),
    ("sem_init", "Function", "int sem_init(sem_t *sem, int pshared, unsigned int value)"),
    ("sem_trywait", "Function", "int sem_trywait(sem_t *sem)"),
    ("sem_post", "Function", "int sem_post(sem_t *sem)"),
    ("shm_open", "Function", "int shm_open(const char *name, int oflag, mode_t mode) — PSE52"),
    ("mmap", "Function", "void *mmap(void *addr, size_t len, int prot, int flags, int fd, off_t offset)"),
    ("munmap", "Function", "int munmap(void *addr, size_t len)"),
    ("mq_open", "Function", "mqd_t mq_open(const char *name, int oflag, ...) — PSE52"),
    ("mq_send", "Function", "int mq_send(mqd_t mqdes, const char *msg_ptr, size_t msg_len, unsigned int msg_prio)"),
    ("mq_receive", "Function", "ssize_t mq_receive(mqd_t mqdes, char *msg_ptr, size_t msg_len, unsigned int *msg_prio)"),
    ("mq_close", "Function", "int mq_close(mqd_t mqdes)"),
    ("write", "Function", "ssize_t write(int fd, const void *buf, size_t count)"),
    ("close", "Function", "int close(int fd)"),
    ("O_RDONLY", "Macro", "Open read-only flag"),
    ("O_RDWR", "Macro", "Open read-write flag"),
    ("O_CREAT", "Macro", "Create object if missing"),
    ("PROT_READ", "Macro", "Page readable"),
    ("PROT_WRITE", "Macro", "Page writable (W^X enforces !PROT_EXEC)"),
]

ACSL_COMPLETIONS = [
    ("requires", "ACSL", "Function precondition clause"),
    ("ensures", "ACSL", "Function postcondition clause"),
    ("assigns", "ACSL", "Frame condition listing modified locations"),
    ("behavior", "ACSL", "Named behavior specification block"),
    ("assumes", "ACSL", "Hypothesis inside a behavior block"),
    ("complete behaviors;", "ACSL", "All behavior assumes cover preconditions"),
    ("disjoint behaviors;", "ACSL", "Behavior assumes are mutually exclusive"),
    ("\\valid", "ACSL", "\\valid(p) — valid read/write pointer"),
    ("\\valid_read", "ACSL", "\\valid_read(p) — valid readable pointer"),
    ("\\separated", "ACSL", "\\separated(p, q) — non-aliasing memory regions"),
    ("\\old", "ACSL", "\\old(expr) — pre-state value"),
    ("\\result", "ACSL", "Return value of the function"),
    ("\\forall", "ACSL", "Universal quantifier"),
    ("\\exists", "ACSL", "Existential quantifier"),
    ("\\true", "ACSL", "Logic truth value"),
    ("\\false", "ACSL", "Logic false value"),
    ("loop invariant", "ACSL", "Inductive loop invariant"),
    ("loop assigns", "ACSL", "Loop frame condition"),
    ("loop variant", "ACSL", "Termination measure (strictly decreasing)"),
    ("assert", "ACSL", "Point assertion (one per /*@ ... */ block)"),
    ("predicate", "ACSL", "ACSL logic predicate definition"),
    ("logic", "ACSL", "ACSL logic function definition"),
]

TLAPLUS_COMPLETIONS = [
    ("MODULE", "TLA+", "---- MODULE Name ----"),
    ("EXTENDS", "TLA+", "Import standard modules (Naturals, Integers, Sequences, FiniteSets)"),
    ("CONSTANTS", "TLA+", "Declare constant parameters"),
    ("VARIABLES", "TLA+", "Declare state variables"),
    ("Init", "TLA+", "Initial state predicate"),
    ("Next", "TLA+", "Next-state transition relation"),
    ("Spec", "TLA+", "Temporal formula Init /\\ [][Next]_vars"),
    ("INVARIANT", "TLA+", "State invariant property"),
    ("PROPERTY", "TLA+", "Temporal liveness property"),
    ("THEOREM", "TLA+", "TLA+ theorem"),
    ("UNCHANGED", "TLA+", "UNCHANGED <<vars>>"),
    ("LET", "TLA+", "Local binding LET x == ... IN ..."),
    ("IF", "TLA+", "IF cond THEN a ELSE b"),
    ("Naturals", "TLA+", "Standard module Naturals"),
    ("FiniteSets", "TLA+", "Standard module FiniteSets (Cardinality)"),
    ("Sequences", "TLA+", "Standard module Sequences"),
]

_SYMBOL_INDEX_CACHE: dict[str, Any] | None = None
SAFE_SAVE_REJECT_PREFIXES = (".git/", "build/", "tools/", ".frama-c/", "states/", "__pycache__/")
SAFE_SAVE_REJECT_PARTS = {".git", "build", "tools", ".frama-c", "states", "__pycache__"}
SAFE_SAVE_ALLOWED_EXTS = {".c", ".h", ".S", ".ld", ".py", ".tla", ".cfg", ".xml", ".md", ".sh", ".json", ".js", ".css", ".html", ".txt"}


def invalidate_symbol_index() -> None:
    global _SYMBOL_INDEX_CACHE
    _SYMBOL_INDEX_CACHE = None


def build_project_symbol_index(force: bool = False) -> dict[str, Any]:
    """Index functions (declarations + implementations), structs (with fields), enums, macros, and ACSL predicates."""
    global _SYMBOL_INDEX_CACHE
    if _SYMBOL_INDEX_CACHE is not None and not force:
        return _SYMBOL_INDEX_CACHE

    functions: dict[str, dict[str, Any]] = {}
    structs: dict[str, dict[str, Any]] = {}
    enums: dict[str, dict[str, Any]] = {}
    macros: dict[str, dict[str, Any]] = {}
    predicates: dict[str, dict[str, Any]] = {}
    typedefs: dict[str, dict[str, Any]] = {}

    scan_dirs = ["include", "kernel", "posix", "shell", "drivers", "arch", "ide"]
    fn_sig_re = re.compile(
        r"^(?:static\s+)?(?:inline\s+)?([a-zA-Z_][a-zA-Z0-9_\s\*]*?)\b([a-zA-Z_][a-zA-Z0-9_]*)\s*\(([^;{}]*)\)\s*(?:;|\{)",
        re.MULTILINE,
    )
    struct_re = re.compile(r"typedef\s+struct\s*\{([^}]*)\}\s*([a-zA-Z_][a-zA-Z0-9_]*)\s*;", re.DOTALL)
    enum_re = re.compile(r"typedef\s+enum\s*\{([^}]*)\}\s*([a-zA-Z_][a-zA-Z0-9_]*)\s*;", re.DOTALL)
    typedef_simple_re = re.compile(r"^\s*typedef\s+(?!struct\b)(?!enum\b)([^;]+?)\s+([a-zA-Z_][a-zA-Z0-9_]*)\s*;", re.MULTILINE)
    field_re = re.compile(r"^\s*(?:JANA_CACHELINE_ALIGN\s+)?([a-zA-Z_][a-zA-Z0-9_\s\*]+?)\s+([a-zA-Z_][a-zA-Z0-9_]*)(?:\s*\[([^\]]+)\])?\s*;\s*$")
    macro_re = re.compile(r"^\s*#\s*define\s+([A-Z][A-Z0-9_]+)\s+([^\n/]+)", re.MULTILINE)
    pred_re = re.compile(r"^\s*(?:predicate|logic\s+[a-zA-Z_]+)\s+(jana_[a-zA-Z0-9_]+)", re.MULTILINE)

    for folder in scan_dirs:
        base = REPO_ROOT / folder
        if not base.exists():
            continue
        for p in sorted(base.rglob("*")):
            if not p.is_file() or p.suffix not in {".h", ".c"} or "__pycache__" in p.parts:
                continue
            rel = str(p.relative_to(REPO_ROOT)).replace("\\", "/")
            text = p.read_text(encoding="utf-8", errors="replace")

            file_reqs: list[str] = []
            for rm in REQ_TAG_RE.finditer(text[:1200]):
                for rid in ID_RE.findall(rm.group(1)):
                    if rid not in file_reqs:
                        file_reqs.append(rid)

            for m in macro_re.finditer(text):
                name = m.group(1)
                val = m.group(2).strip()
                line_no = text[: m.start()].count("\n") + 1
                macros.setdefault(name, {"name": name, "value": val, "file": rel, "line": line_no})

            for m in struct_re.finditer(text):
                body, sname = m.group(1), m.group(2)
                line_no = text[: m.start()].count("\n") + 1
                end_line_no = text[: m.end()].count("\n") + 1
                fields: list[dict[str, str]] = []
                for fline in body.splitlines():
                    fm = field_re.match(fline)
                    if fm:
                        ftype = re.sub(r"\s+", " ", fm.group(1).strip())
                        fname = fm.group(2).strip()
                        arr = f"[{fm.group(3).strip()}]" if fm.group(3) else ""
                        fields.append({"name": fname, "type": f"{ftype}{arr}"})
                structs[sname] = {
                    "name": sname,
                    "fields": fields,
                    "file": rel,
                    "line": line_no,
                    "end_line": end_line_no,
                    "reqs": file_reqs,
                }

            for m in enum_re.finditer(text):
                body, ename = m.group(1), m.group(2)
                line_no = text[: m.start()].count("\n") + 1
                end_line_no = text[: m.end()].count("\n") + 1
                enumerators = [
                    re.split(r"[=\s]", tok.strip())[0]
                    for tok in body.split(",")
                    if tok.strip() and not tok.strip().startswith("/*")
                ]
                enums[ename] = {
                    "name": ename,
                    "enumerators": enumerators,
                    "file": rel,
                    "line": line_no,
                    "end_line": end_line_no,
                    "reqs": file_reqs,
                }

            for m in typedef_simple_re.finditer(text):
                base_t = re.sub(r"\s+", " ", m.group(1).strip())
                tname = m.group(2).strip()
                if "(" not in base_t:
                    line_no = text[: m.start()].count("\n") + 1
                    typedefs.setdefault(tname, {"name": tname, "underlying": base_t, "file": rel, "line": line_no})

            for m in pred_re.finditer(text):
                pname = m.group(1)
                line_no = text[: m.start()].count("\n") + 1
                predicates.setdefault(pname, {"name": pname, "file": rel, "line": line_no})

            for m in fn_sig_re.finditer(text):
                ret_t = re.sub(r"\s+", " ", m.group(1).strip())
                fname = m.group(2).strip()
                params = re.sub(r"\s+", " ", m.group(3).strip())
                hdr_txt = m.group(0)
                if (
                    fname in {"if", "for", "while", "switch", "else", "sizeof"}
                    or hdr_txt.lstrip().startswith("typedef")
                    or ret_t == "typedef"
                    or ret_t.startswith("typedef ")
                    or "(*" in hdr_txt
                ):
                    continue
                line_no = text[: m.start()].count("\n") + 1
                is_def = hdr_txt.rstrip().endswith("{")
                is_static = "static " in hdr_txt or hdr_txt.lstrip().startswith("static")
                is_inline = "inline " in hdr_txt
                sig_str = f"{ret_t} {fname}({params})"
                loc_rec = {
                    "file": rel,
                    "line": line_no,
                    "signature": sig_str,
                    "is_static": is_static,
                    "is_inline": is_inline,
                }
                existing = functions.get(fname)
                if existing is None:
                    functions[fname] = {
                        "name": fname,
                        "signature": sig_str,
                        "return_type": ret_t,
                        "file": rel,
                        "line": line_no,
                        "is_def": is_def,
                        "reqs": list(file_reqs),
                        "declarations": [] if is_def else [loc_rec],
                        "implementations": [loc_rec] if is_def else [],
                    }
                else:
                    if is_def:
                        existing["implementations"].append(loc_rec)
                        if not existing.get("is_def", False):
                            existing["signature"] = sig_str
                            existing["return_type"] = ret_t
                            existing["file"] = rel
                            existing["line"] = line_no
                            existing["is_def"] = True
                    else:
                        existing["declarations"].append(loc_rec)
                    for rid in file_reqs:
                        if rid not in existing["reqs"]:
                            existing["reqs"].append(rid)

    _SYMBOL_INDEX_CACHE = {
        "functions": functions,
        "structs": structs,
        "enums": enums,
        "macros": macros,
        "predicates": predicates,
        "typedefs": typedefs,
    }
    return _SYMBOL_INDEX_CACHE


def _extract_word_at(content: str, line_1: int, col_1: int) -> tuple[str, str, str]:
    """Return (prefix_before_cursor, full_word_under_cursor, line_prefix_before_cursor)."""
    lines = content.splitlines()
    if line_1 < 1 or line_1 > len(lines):
        return "", "", ""
    line_str = lines[line_1 - 1]
    idx = max(0, min(len(line_str), col_1 - 1))
    left = line_str[:idx]
    right = line_str[idx:]
    m_left = re.search(r"([\\A-Za-z_][A-Za-z0-9_]*)$", left)
    m_right = re.match(r"^([A-Za-z0-9_]*)", right)
    prefix = m_left.group(1) if m_left else ""
    full = prefix + (m_right.group(1) if m_right else "")
    return prefix, full, left


def _is_inside_acsl(content: str, line_1: int, col_1: int) -> bool:
    lines = content.splitlines()
    upto = "\n".join(lines[: max(0, line_1 - 1)])
    if line_1 >= 1 and line_1 <= len(lines):
        upto += ("\n" if upto else "") + lines[line_1 - 1][: max(0, col_1 - 1)]
    last_open = upto.rfind("/*@")
    last_close = upto.rfind("*/")
    if last_open > last_close:
        return True
    cur_line = lines[line_1 - 1] if 1 <= line_1 <= len(lines) else ""
    return "//@" in cur_line[: max(0, col_1 - 1)]


def _query_clangd_lsp_action(method: str, rel_path: str, content: str, line_1: int, col_1: int) -> Any:
    clangd_bin = shutil.which("clangd")
    if clangd_bin is None:
        return None
    generate_compile_commands()
    uri = (REPO_ROOT / rel_path).resolve().as_uri()
    root_uri = REPO_ROOT.resolve().as_uri()
    messages = [
        {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"processId": None, "rootUri": root_uri, "capabilities": {}}},
        {"jsonrpc": "2.0", "method": "initialized", "params": {}},
        {"jsonrpc": "2.0", "method": "textDocument/didOpen", "params": {"textDocument": {"uri": uri, "languageId": "c", "version": 1, "text": content}}},
        {"jsonrpc": "2.0", "id": 2, "method": method, "params": {"textDocument": {"uri": uri}, "position": {"line": max(0, line_1 - 1), "character": max(0, col_1 - 1)}}},
        {"jsonrpc": "2.0", "id": 3, "method": "shutdown", "params": None},
        {"jsonrpc": "2.0", "method": "exit", "params": None},
    ]
    payload = b""
    for msg in messages:
        body = json.dumps(msg).encode("utf-8")
        payload += f"Content-Length: {len(body)}\r\n\r\n".encode("ascii") + body
    try:
        proc = subprocess.run(
            [clangd_bin, f"--compile-commands-dir={BUILD_DIR}", "--log=error"],
            input=payload,
            capture_output=True,
            timeout=10,
        )
        for obj in _parse_lsp_messages(proc.stdout):
            if obj.get("id") == 2:
                return obj.get("result")
    except Exception:
        return None
    return None


def _resolve_local_var_type(content: str, var_name: str) -> str | None:
    m = re.search(rf"\b([a-zA-Z_][a-zA-Z0-9_]*_t)\s*\*?\s*\b{re.escape(var_name)}\b", content)
    if m:
        return m.group(1)
    return None


def _resolve_member_chain_structs(content: str, chain_expr: str, idx: dict[str, Any]) -> list[dict[str, Any]]:
    parts = [re.sub(r"\[[^\]]*\]", "", p).strip() for p in re.split(r"(?:->|\.)", chain_expr) if p.strip()]
    if not parts:
        return []
    root = parts[0]
    structs_map = idx.get("structs", {})
    var_type = _resolve_local_var_type(content, root)
    cur_structs: list[dict[str, Any]] = []
    if var_type and var_type in structs_map:
        cur_structs = [structs_map[var_type]]
    else:
        needle = re.sub(r"^g_", "", root).lower()
        for sname, sinfo in structs_map.items():
            if needle and needle in sname.lower():
                cur_structs.append(sinfo)

    for fld_name in parts[1:]:
        next_structs: list[dict[str, Any]] = []
        for sinfo in cur_structs:
            for fld in sinfo.get("fields", []):
                if fld["name"] == fld_name:
                    raw_t = re.sub(r"\[[^\]]*\]", "", fld["type"]).replace("*", "").strip()
                    for tok in reversed(raw_t.split()):
                        if tok in structs_map:
                            next_structs.append(structs_map[tok])
                            break
        cur_structs = next_structs
    return cur_structs


def complete_document(
    rel_path: str,
    content: str | None = None,
    line: int = 1,
    col: int = 1,
    prefix: str | None = None,
) -> dict[str, Any]:
    """Provide real clangd textDocument/completion or deterministic C11/ACSL/TLA+/POSIX/JANA fallback."""
    target = resolve_repo_path(rel_path)
    norm_rel = str(target.relative_to(REPO_ROOT)).replace("\\", "/")
    if content is None:
        content = target.read_text(encoding="utf-8", errors="replace")

    auto_prefix, _, left_ctx = _extract_word_at(content, line, col)
    eff_prefix = prefix if prefix is not None else auto_prefix
    eff_low = eff_prefix.lower()
    is_tla = norm_rel.endswith((".tla", ".cfg"))
    in_acsl = (not is_tla) and _is_inside_acsl(content, line, col)

    # Detect struct member access early (e.g. "hm->", "st.", "g_mc_sched.core_states[0].", "hm->trace.")
    m_mem = (
        re.search(
            r"([a-zA-Z_][a-zA-Z0-9_]*(?:\s*(?:\[[^\]]*\]|\.\s*[a-zA-Z_][a-zA-Z0-9_]*|->\s*[a-zA-Z_][a-zA-Z0-9_]*))*)\s*(?:->|\.)\s*([a-zA-Z0-9_]*)$",
            left_ctx,
        )
        if not is_tla
        else None
    )

    # Try real clangd completion first for C/H outside ACSL comments
    if norm_rel.endswith((".c", ".h")) and not in_acsl and shutil.which("clangd"):
        res = _query_clangd_lsp_action("textDocument/completion", norm_rel, content, line, col)
        raw_items = res.get("items", []) if isinstance(res, dict) else (res if isinstance(res, list) else [])
        if raw_items:
            items = []
            for it in raw_items[:50]:
                if m_mem and it.get("kind") not in (5, 10, "5", "10", "Field", "Property"):
                    continue
                lbl = str(it.get("label", "")).strip()
                if eff_low and not lbl.lower().startswith(eff_low):
                    continue
                items.append(
                    {
                        "label": lbl,
                        "kind": str(it.get("kind", "Symbol")),
                        "detail": str(it.get("detail", "")),
                        "insertText": str(it.get("insertText") or lbl),
                        "documentation": str(it.get("documentation", "")),
                    }
                )
            if items:
                return {"file": norm_rel, "provider": "clangd-lsp", "prefix": eff_prefix, "items": items[:50]}

    idx = build_project_symbol_index()
    items: list[dict[str, Any]] = []
    seen: set[str] = set()

    def add_item(label: str, kind: str, detail: str, doc: str = "", insert_text: str | None = None) -> None:
        if label in seen:
            return
        if eff_low and not label.lower().startswith(eff_low) and eff_low not in label.lower():
            return
        seen.add(label)
        items.append(
            {
                "label": label,
                "kind": kind,
                "detail": detail,
                "insertText": insert_text or label,
                "documentation": doc,
            }
        )

    # Struct member access fallback (reuses m_mem detected above)
    if m_mem and not is_tla:
        chain_expr = m_mem.group(1)
        mem_prefix = m_mem.group(2).lower()
        candidate_structs = _resolve_member_chain_structs(content, chain_expr, idx)
        for sinfo in candidate_structs:
            for fld in sinfo.get("fields", []):
                if mem_prefix and not fld["name"].lower().startswith(mem_prefix):
                    continue
                if fld["name"] in seen:
                    continue
                seen.add(fld["name"])
                items.append(
                    {
                        "label": fld["name"],
                        "kind": "Field",
                        "detail": f"{sinfo['name']}.{fld['name']} : {fld['type']}",
                        "insertText": fld["name"],
                        "documentation": f"Struct member in {sinfo['file']}:{sinfo['line']}",
                    }
                )
        return {"file": norm_rel, "provider": "fallback-c11-sdd", "prefix": m_mem.group(2), "context": "member", "items": items[:50]}

    if is_tla:
        for kw, kind, detail in TLAPLUS_COMPLETIONS:
            add_item(kw, kind, detail)
        for m in re.finditer(r"^([A-Za-z][A-Za-z0-9_]*)\s*==", content, re.MULTILINE):
            add_item(m.group(1), "Operator", f"Local TLA+ definition in {norm_rel}")
    elif in_acsl:
        for kw, kind, detail in ACSL_COMPLETIONS:
            add_item(kw, kind, detail)
        for pname, pinfo in idx["predicates"].items():
            add_item(pname, "Predicate", f"{pinfo['file']}:{pinfo['line']}")
    else:
        # Local file functions
        for m in re.finditer(r"\b(jana_[a-zA-Z0-9_]+)\s*\(", content):
            fn = m.group(1)
            finfo = idx["functions"].get(fn)
            add_item(fn, "Function", finfo["signature"] if finfo else f"Local function in {norm_rel}")
        # Project functions
        for fname, finfo in idx["functions"].items():
            add_item(fname, "Function", finfo["signature"], f"{finfo['file']}:{finfo['line']}")
        # Project structs / types
        for sname, sinfo in idx["structs"].items():
            add_item(sname, "Struct", f"struct ({len(sinfo['fields'])} fields)", f"{sinfo['file']}:{sinfo['line']}")
        # POSIX PSE51/PSE52
        for pname, pkind, pdetail in POSIX_PSE51_PSE52_ITEMS:
            add_item(pname, pkind, pdetail, "POSIX.1-2017 / IEEE 1003.13 PSE51-PSE52")
        # Project macros
        for mname, minfo in idx["macros"].items():
            add_item(mname, "Macro", f"#define {mname} {minfo['value']}", f"{minfo['file']}:{minfo['line']}")
        # C11 keywords & fixed-width types
        for kw, kind, detail in C11_KEYWORDS_TYPES:
            add_item(kw, kind, detail)

    # Sort exact prefix matches first
    items.sort(key=lambda it: (0 if it["label"].lower().startswith(eff_low) else 1, len(it["label"]), it["label"]))
    return {
        "file": norm_rel,
        "provider": "fallback-c11-sdd",
        "prefix": eff_prefix,
        "context": "tla+" if is_tla else ("acsl" if in_acsl else "c11"),
        "items": items[:50],
    }


def hover_document(rel_path: str, content: str | None = None, line: int = 1, col: int = 1) -> dict[str, Any]:
    target = resolve_repo_path(rel_path)
    norm_rel = str(target.relative_to(REPO_ROOT)).replace("\\", "/")
    if content is None:
        content = target.read_text(encoding="utf-8", errors="replace")

    _, word, _ = _extract_word_at(content, line, col)
    if not word:
        return {"found": False, "symbol": "", "provider": "fallback-c11-sdd"}

    if norm_rel.endswith((".c", ".h")) and shutil.which("clangd"):
        res = _query_clangd_lsp_action("textDocument/hover", norm_rel, content, line, col)
        if isinstance(res, dict) and res.get("contents"):
            c_val = res["contents"]
            txt = c_val.get("value", str(c_val)) if isinstance(c_val, dict) else str(c_val)
            return {"found": True, "symbol": word, "provider": "clangd-lsp", "detail": txt, "file": norm_rel, "line": line}

    idx = build_project_symbol_index()
    if word in idx["functions"]:
        fn = idx["functions"][word]
        return {
            "found": True,
            "symbol": word,
            "kind": "Function",
            "detail": fn["signature"],
            "documentation": f"Defined at {fn['file']}:{fn['line']} | Reqs: {', '.join(fn.get('reqs', []))}",
            "file": fn["file"],
            "line": fn["line"],
            "provider": "fallback-c11-sdd",
        }
    if word in idx["structs"]:
        st = idx["structs"][word]
        flds = ", ".join(f"{f['type']} {f['name']}" for f in st["fields"][:8])
        return {
            "found": True,
            "symbol": word,
            "kind": "Struct",
            "detail": f"typedef struct {{ {flds} }} {word}",
            "documentation": f"Declared at {st['file']}:{st['line']}",
            "file": st["file"],
            "line": st["line"],
            "provider": "fallback-c11-sdd",
        }
    if word in idx["macros"]:
        mc = idx["macros"][word]
        return {
            "found": True,
            "symbol": word,
            "kind": "Macro",
            "detail": f"#define {word} {mc['value']}",
            "documentation": f"Defined at {mc['file']}:{mc['line']}",
            "file": mc["file"],
            "line": mc["line"],
            "provider": "fallback-c11-sdd",
        }
    if word in idx["predicates"]:
        pr = idx["predicates"][word]
        return {
            "found": True,
            "symbol": word,
            "kind": "ACSL Predicate",
            "detail": f"ACSL predicate {word}",
            "documentation": f"Specified at {pr['file']}:{pr['line']}",
            "file": pr["file"],
            "line": pr["line"],
            "provider": "fallback-c11-sdd",
        }
    for pname, pkind, pdetail in POSIX_PSE51_PSE52_ITEMS + C11_KEYWORDS_TYPES + ACSL_COMPLETIONS + TLAPLUS_COMPLETIONS:
        if pname == word:
            return {"found": True, "symbol": word, "kind": pkind, "detail": pdetail, "documentation": "", "provider": "fallback-c11-sdd"}

    return {"found": False, "symbol": word, "provider": "fallback-c11-sdd"}


def goto_definition(rel_path: str, content: str | None = None, line: int = 1, col: int = 1) -> dict[str, Any]:
    target = resolve_repo_path(rel_path)
    norm_rel = str(target.relative_to(REPO_ROOT)).replace("\\", "/")
    if content is None:
        content = target.read_text(encoding="utf-8", errors="replace")

    _, word, _ = _extract_word_at(content, line, col)
    if not word:
        return {"found": False, "symbol": "", "provider": "fallback-c11-sdd"}

    if norm_rel.endswith((".c", ".h")) and shutil.which("clangd"):
        res = _query_clangd_lsp_action("textDocument/definition", norm_rel, content, line, col)
        locs = res if isinstance(res, list) else ([res] if isinstance(res, dict) else [])
        for loc in locs:
            uri = loc.get("uri") or loc.get("targetUri") or ""
            rng = loc.get("range") or loc.get("targetSelectionRange") or {}
            start = rng.get("start", {})
            if uri.startswith("file://"):
                from urllib.parse import unquote, urlparse

                p = pathlib.Path(unquote(urlparse(uri).path))
                try:
                    t_rel = str(p.resolve().relative_to(REPO_ROOT.resolve())).replace("\\", "/")
                    t_line = int(start.get("line", 0)) + 1
                    # Skip self-location returns from clangd on unresolved snippets without #include
                    if t_rel == norm_rel and t_line == line:
                        continue
                    return {
                        "found": True,
                        "symbol": word,
                        "target_file": t_rel,
                        "target_line": t_line,
                        "target_col": int(start.get("character", 0)) + 1,
                        "provider": "clangd-lsp",
                    }
                except Exception:
                    pass

    idx = build_project_symbol_index()
    for bucket in ("functions", "structs", "enums", "macros", "predicates", "typedefs"):
        if word in idx.get(bucket, {}):
            entry = idx[bucket][word]
            return {
                "found": True,
                "symbol": word,
                "target_file": entry["file"],
                "target_line": int(entry["line"]),
                "target_col": 1,
                "provider": "fallback-c11-sdd",
            }

    # Check local file definitions
    for pat in (
        rf"^\s*(?:static\s+)?(?:inline\s+)?[a-zA-Z_][a-zA-Z0-9_\s\*]*\b{re.escape(word)}\s*\(",
        rf"^\s*{re.escape(word)}\s*==",
    ):
        m = re.search(pat, content, re.MULTILINE)
        if m:
            return {
                "found": True,
                "symbol": word,
                "target_file": norm_rel,
                "target_line": content[: m.start()].count("\n") + 1,
                "target_col": 1,
                "provider": "fallback-c11-sdd",
            }

    return {"found": False, "symbol": word, "provider": "fallback-c11-sdd"}


def find_implementation(
    rel_path: str = "",
    content: str | None = None,
    line: int = 1,
    col: int = 1,
    symbol: str | None = None,
) -> dict[str, Any]:
    """Find concrete C implementation (.c / inline) or struct/enum/macro definition for a symbol."""
    norm_rel = ""
    if rel_path:
        target = resolve_repo_path(rel_path)
        norm_rel = str(target.relative_to(REPO_ROOT)).replace("\\", "/")
        if content is None and target.is_file():
            content = target.read_text(encoding="utf-8", errors="replace")

    word = (symbol or "").strip()
    if not word and content is not None:
        _, word, _ = _extract_word_at(content, line, col)
    if not word:
        return {"found": False, "symbol": "", "implementations": [], "declarations": [], "provider": "fallback-c11-sdd"}

    if not symbol and norm_rel.endswith((".c", ".h")) and content is not None and shutil.which("clangd"):
        res = _query_clangd_lsp_action("textDocument/implementation", norm_rel, content, line, col)
        locs = res if isinstance(res, list) else ([res] if isinstance(res, dict) else [])
        clangd_impls: list[dict[str, Any]] = []
        for loc in locs:
            uri = loc.get("uri") or loc.get("targetUri") or ""
            rng = loc.get("range") or loc.get("targetSelectionRange") or {}
            start = rng.get("start", {})
            if uri.startswith("file://"):
                from urllib.parse import unquote, urlparse

                p = pathlib.Path(unquote(urlparse(uri).path))
                try:
                    t_rel = str(p.resolve().relative_to(REPO_ROOT.resolve())).replace("\\", "/")
                    clangd_impls.append(
                        {"file": t_rel, "line": int(start.get("line", 0)) + 1, "col": int(start.get("character", 0)) + 1}
                    )
                except Exception:
                    pass
        if clangd_impls:
            return {
                "found": True,
                "symbol": word,
                "kind": "Function",
                "target_file": clangd_impls[0]["file"],
                "target_line": clangd_impls[0]["line"],
                "target_col": clangd_impls[0]["col"],
                "implementations": clangd_impls,
                "declarations": [],
                "provider": "clangd-lsp",
            }

    idx = build_project_symbol_index()
    if word in idx["functions"]:
        fn = idx["functions"][word]
        impls = fn.get("implementations", [])
        decls = fn.get("declarations", [])
        primary = impls[0] if impls else (decls[0] if decls else {"file": fn["file"], "line": fn["line"]})
        return {
            "found": True,
            "symbol": word,
            "kind": "Function",
            "signature": fn["signature"],
            "has_c_implementation": len(impls) > 0,
            "target_file": primary["file"],
            "target_line": int(primary["line"]),
            "target_col": 1,
            "implementations": impls,
            "declarations": decls,
            "reqs": fn.get("reqs", []),
            "provider": "fallback-c11-sdd",
        }

    if word in idx["structs"]:
        st = idx["structs"][word]
        return {
            "found": True,
            "symbol": word,
            "kind": "Struct",
            "target_file": st["file"],
            "target_line": int(st["line"]),
            "target_col": 1,
            "implementations": [{"file": st["file"], "line": int(st["line"]), "signature": f"typedef struct {{ ... }} {word}"}],
            "declarations": [],
            "struct_info": st,
            "provider": "fallback-c11-sdd",
        }

    for bucket, kind_label in (("enums", "Enum"), ("macros", "Macro"), ("predicates", "ACSL Predicate"), ("typedefs", "Typedef")):
        if word in idx.get(bucket, {}):
            item = idx[bucket][word]
            return {
                "found": True,
                "symbol": word,
                "kind": kind_label,
                "target_file": item["file"],
                "target_line": int(item["line"]),
                "target_col": 1,
                "implementations": [{"file": item["file"], "line": int(item["line"])}],
                "declarations": [],
                "detail": item,
                "provider": "fallback-c11-sdd",
            }

    return {"found": False, "symbol": word, "implementations": [], "declarations": [], "provider": "fallback-c11-sdd"}


def find_references(
    rel_path: str = "",
    content: str | None = None,
    line: int = 1,
    col: int = 1,
    symbol: str | None = None,
    limit: int = 200,
) -> dict[str, Any]:
    """Find all references (implementations, declarations, calls, type uses) across the JANA codebase."""
    norm_rel = ""
    if rel_path:
        target = resolve_repo_path(rel_path)
        norm_rel = str(target.relative_to(REPO_ROOT)).replace("\\", "/")
        if content is None and target.is_file():
            content = target.read_text(encoding="utf-8", errors="replace")

    word = (symbol or "").strip()
    if not word and content is not None:
        _, word, _ = _extract_word_at(content, line, col)
    if not word:
        return {"found": False, "symbol": "", "total_count": 0, "references": [], "provider": "fallback-c11-sdd"}

    idx = build_project_symbol_index()
    fn_info = idx["functions"].get(word, {})
    impl_locs = {(x["file"], int(x["line"])) for x in fn_info.get("implementations", [])}
    decl_locs = {(x["file"], int(x["line"])) for x in fn_info.get("declarations", [])}
    st_info = idx["structs"].get(word)
    st_locs = (
        {(st_info["file"], int(st_info["line"])), (st_info["file"], int(st_info.get("end_line", st_info["line"])))}
        if st_info
        else set()
    )
    en_info = idx.get("enums", {}).get(word)
    en_locs = (
        {(en_info["file"], int(en_info["line"])), (en_info["file"], int(en_info.get("end_line", en_info["line"])))}
        if en_info
        else set()
    )
    td_info = idx.get("typedefs", {}).get(word)
    td_loc = (td_info["file"], int(td_info["line"])) if td_info else None

    word_re = re.compile(rf"\b{re.escape(word)}\b")
    scan_dirs = ["include", "kernel", "posix", "shell", "drivers", "arch", "tests", "ide"]
    refs: list[dict[str, Any]] = []
    scan_cap = max(2000, limit * 10)

    for folder in scan_dirs:
        base = REPO_ROOT / folder
        if not base.exists():
            continue
        for p in sorted(base.rglob("*")):
            if not p.is_file() or p.suffix not in {".c", ".h", ".S"} or "__pycache__" in p.parts:
                continue
            rel = str(p.relative_to(REPO_ROOT)).replace("\\", "/")
            text = p.read_text(encoding="utf-8", errors="replace")
            if word not in text:
                continue
            for lno, ltxt in enumerate(text.splitlines(), start=1):
                m = word_re.search(ltxt)
                if not m:
                    continue
                role = "reference"
                if (rel, lno) in impl_locs:
                    role = "implementation"
                elif (rel, lno) in decl_locs:
                    role = "declaration"
                elif (rel, lno) in st_locs:
                    role = "struct_def"
                elif (rel, lno) in en_locs:
                    role = "enum_def"
                elif (td_loc and (rel, lno) == td_loc) or ("typedef" in ltxt and word in ltxt):
                    role = "type_def"
                elif f"#define {word}" in ltxt:
                    role = "macro_def"
                refs.append(
                    {
                        "file": rel,
                        "line": lno,
                        "col": m.start() + 1,
                        "role": role,
                        "snippet": ltxt.strip()[:140],
                    }
                )
                if len(refs) >= scan_cap:
                    break
            if len(refs) >= scan_cap:
                break
        if len(refs) >= scan_cap:
            break

    role_order = {
        "implementation": 0,
        "struct_def": 1,
        "enum_def": 1,
        "declaration": 2,
        "macro_def": 3,
        "type_def": 4,
        "reference": 5,
    }
    refs.sort(key=lambda r: (role_order.get(r["role"], 9), r["file"], r["line"]))
    total_found = len(refs)
    return {
        "found": total_found > 0,
        "symbol": word,
        "total_count": total_found,
        "references": refs[:limit],
        "provider": "fallback-c11-sdd",
    }


def search_symbols(query: str = "", kind: str = "all", limit: int = 120) -> dict[str, Any]:
    """Global workspace symbol & struct browser across functions, structs, fields, enums, macros, predicates."""
    idx = build_project_symbol_index()
    q = query.strip().lower()
    kfilter = (kind or "all").strip().lower()
    results: list[dict[str, Any]] = []

    if kfilter in {"all", "function", "functions"}:
        for fname, fn in idx["functions"].items():
            if q and q not in fname.lower() and q not in fn["signature"].lower() and q not in fn["file"].lower():
                continue
            impls = fn.get("implementations", [])
            decls = fn.get("declarations", [])
            results.append(
                {
                    "name": fname,
                    "kind": "Function",
                    "file": fn["file"],
                    "line": fn["line"],
                    "impl_file": impls[0]["file"] if impls else "",
                    "impl_line": impls[0]["line"] if impls else 0,
                    "decl_file": decls[0]["file"] if decls else "",
                    "decl_line": decls[0]["line"] if decls else 0,
                    "detail": fn["signature"],
                    "reqs": fn.get("reqs", []),
                }
            )

    if kfilter in {"all", "struct", "structs"}:
        for sname, st in idx["structs"].items():
            field_names = " ".join(f["name"] for f in st.get("fields", []))
            if q and q not in sname.lower() and q not in field_names.lower() and q not in st["file"].lower():
                continue
            results.append(
                {
                    "name": sname,
                    "kind": "Struct",
                    "file": st["file"],
                    "line": st["line"],
                    "impl_file": st["file"],
                    "impl_line": st["line"],
                    "decl_file": st["file"],
                    "decl_line": st["line"],
                    "detail": f"typedef struct ({len(st['fields'])} fields)",
                    "fields": st["fields"],
                    "reqs": st.get("reqs", []),
                }
            )

    if kfilter in {"all", "field", "fields"}:
        for sname, st in idx["structs"].items():
            for fld in st.get("fields", []):
                full_name = f"{sname}.{fld['name']}"
                if q and q not in fld["name"].lower() and q not in sname.lower():
                    continue
                results.append(
                    {
                        "name": full_name,
                        "kind": "Field",
                        "file": st["file"],
                        "line": st["line"],
                        "detail": f"{fld['type']} {fld['name']}",
                    }
                )

    if kfilter in {"all", "enum", "enums"}:
        for ename, en in idx.get("enums", {}).items():
            if q and q not in ename.lower() and not any(q in v.lower() for v in en.get("enumerators", [])):
                continue
            results.append(
                {
                    "name": ename,
                    "kind": "Enum",
                    "file": en["file"],
                    "line": en["line"],
                    "detail": f"enum ({', '.join(en['enumerators'][:4])})",
                    "enumerators": en["enumerators"],
                }
            )

    if kfilter in {"all", "typedef", "typedefs"}:
        for tname, td in idx.get("typedefs", {}).items():
            if q and q not in tname.lower() and q not in td["underlying"].lower():
                continue
            results.append(
                {
                    "name": tname,
                    "kind": "Typedef",
                    "file": td["file"],
                    "line": td["line"],
                    "detail": f"typedef {td['underlying']} {tname}",
                }
            )

    if kfilter in {"all", "macro", "macros"}:
        for mname, mc in idx["macros"].items():
            if q and q not in mname.lower() and q not in mc["value"].lower():
                continue
            results.append(
                {
                    "name": mname,
                    "kind": "Macro",
                    "file": mc["file"],
                    "line": mc["line"],
                    "detail": f"#define {mname} {mc['value']}",
                }
            )

    if kfilter in {"all", "predicate", "predicates"}:
        for pname, pr in idx["predicates"].items():
            if q and q not in pname.lower():
                continue
            results.append(
                {
                    "name": pname,
                    "kind": "ACSL Predicate",
                    "file": pr["file"],
                    "line": pr["line"],
                    "detail": f"ACSL {pname}",
                }
            )

    def rank_key(it: dict[str, Any]) -> tuple[int, int, str]:
        nl = it["name"].lower()
        if not q:
            return (0, {"Struct": 0, "Function": 1, "Enum": 2, "ACSL Predicate": 3, "Macro": 4, "Field": 5}.get(it["kind"], 6), nl)
        if nl == q:
            return (0, len(nl), nl)
        if nl.startswith(q):
            return (1, len(nl), nl)
        return (2, len(nl), nl)

    results.sort(key=rank_key)
    clamped = max(1, min(500, int(limit)))
    return {
        "query": query,
        "kind": kind,
        "total_count": len(results),
        "counts": {
            "functions": len(idx["functions"]),
            "structs": len(idx["structs"]),
            "enums": len(idx.get("enums", {})),
            "typedefs": len(idx.get("typedefs", {})),
            "macros": len(idx["macros"]),
            "predicates": len(idx["predicates"]),
        },
        "items": results[:clamped],
    }


def save_document(rel_path: str, content: str, run_compiler: bool = False) -> dict[str, Any]:
    """Safely save edited source inside REPO_ROOT, rejecting protected dirs & binary content."""
    if not isinstance(content, str):
        raise ValueError("Document content must be a UTF-8 string")
    if "\x00" in content:
        raise ValueError("Null bytes are rejected in source files")

    target = resolve_repo_path(rel_path)
    rel_obj = target.relative_to(REPO_ROOT.resolve())
    norm_rel = str(rel_obj).replace("\\", "/")
    if norm_rel in {"", "."} or target.is_dir():
        raise ValueError(f"Saving to directory path is rejected: {rel_path}")
    if any(part in SAFE_SAVE_REJECT_PARTS for part in rel_obj.parts) or any(norm_rel.startswith(pfx) for pfx in SAFE_SAVE_REJECT_PREFIXES):
        raise ValueError(f"Saving to protected directory is rejected: {norm_rel}")
    if target.suffix and target.suffix not in SAFE_SAVE_ALLOWED_EXTS:
        raise ValueError(f"Unsupported file extension for IDE save: {target.suffix}")

    target.parent.mkdir(parents=True, exist_ok=True)
    raw_bytes = content.encode("utf-8")
    target.write_bytes(raw_bytes)
    invalidate_symbol_index()

    is_tcb = norm_rel.startswith(("kernel/", "posix/", "shell/", "drivers/", "arch/", "include/"))
    analysis = analyze_document(norm_rel, content=content, run_compiler=run_compiler)
    return {
        "saved": True,
        "path": norm_rel,
        "bytes": len(raw_bytes),
        "tcb_warning": "Modified Ring 0 / verified module: re-run Frama-C WP/EVA/CBMC gates." if is_tcb else None,
        "analysis": analysis,
    }
