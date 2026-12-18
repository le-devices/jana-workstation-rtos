#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""
JANA Studio — Live Interactive RTOS Debugger (Native Engine + GDB/MI v2 + RIP Symbol Decoder + Live HM Trace).
@req HLR-IDE-003, HLR-SAFE-005, HLR-IO-003
@llr LLR-IDE-005, LLR-IDE-006
"""

from __future__ import annotations

import atexit
import json
import pathlib
import queue
import re
import shutil
import subprocess
import threading
import time
from typing import Any

from ide import BUILD_DIR, REPO_ROOT
from ide.deploy_flow import DEBUG_ENGINE_BIN, ensure_native_tools_built
from ide.sdd_lsp import build_project_symbol_index, resolve_repo_path

FAULT_CLASS_MAP = {
    "#DE": 0,
    "#UD": 1,
    "#DF": 2,
    "#GP": 3,
    "#PF": 4,
    "TSP_OVERRUN": 5,
    "LINUX_HB_LOSS": 6,
}

_NM_CACHE: dict[str, tuple[float, list[tuple[int, str, str]]]] = {}
_RIP_CACHE: dict[tuple[str, float, int], dict[str, Any]] = {}


def _norm_rel(path_str: str) -> str:
    p = pathlib.Path(path_str)
    try:
        return str(p.resolve().relative_to(REPO_ROOT.resolve())).replace("\\", "/")
    except Exception:
        return path_str.replace("\\", "/")


def _load_nm_symbols(elf_path: pathlib.Path) -> list[tuple[int, str, str]]:
    if not elf_path.exists() or not shutil.which("nm"):
        return []
    key = str(elf_path.resolve())
    mtime = elf_path.stat().st_mtime
    cached = _NM_CACHE.get(key)
    if cached and cached[0] == mtime:
        return cached[1]
    proc = subprocess.run(["nm", "-n", "--defined-only", str(elf_path)], text=True, capture_output=True, timeout=15)
    syms: list[tuple[int, str, str]] = []
    if proc.returncode == 0:
        for ln in proc.stdout.splitlines():
            m = re.match(r"^\s*([0-9a-fA-F]+)\s+([TtDdBbRrWw])\s+(\S+)", ln)
            if m:
                syms.append((int(m.group(1), 16), m.group(2), m.group(3)))
    _NM_CACHE[key] = (mtime, syms)
    return syms


def _find_nearest_nm_symbol(syms: list[tuple[int, str, str]], addr: int) -> tuple[str, int] | None:
    best: tuple[int, str] | None = None
    for s_addr, s_type, s_name in syms:
        if s_type.upper() not in {"T", "W"}:
            continue
        if s_addr <= addr:
            best = (s_addr, s_name)
        else:
            break
    if best is None:
        return None
    offset = addr - best[0]
    if offset > 0x10000:
        return None
    return best[1], offset


def list_elf_symbols(elf_path: pathlib.Path | None = None, limit: int = 24) -> list[dict[str, Any]]:
    candidates = [elf_path] if elf_path else [BUILD_DIR / "jana-rtos.elf", DEBUG_ENGINE_BIN]
    chosen: pathlib.Path | None = None
    for c in candidates:
        if c and c.exists():
            chosen = c
            break
    if not chosen:
        return []

    syms = _load_nm_symbols(chosen)
    idx = build_project_symbol_index()
    fn_map = idx.get("functions", {})
    preferred = [
        "jana_kmain",
        "jana_mc_sched_tick_core",
        "jana_sched_tick",
        "jana_space_switch_partition",
        "jana_spsc_enqueue",
        "jana_hm_report_fault",
        "jana_hm_hb_tick",
        "jana_pwr_select_cstate",
        "jana_idt_dispatch",
        "jana_shell_dispatch",
        "jana_slot_install",
    ]
    out: list[dict[str, Any]] = []
    seen: set[str] = set()
    by_name = {name: addr for addr, stype, name in syms if stype.upper() in {"T", "W"}}
    for pname in preferred:
        if pname in by_name:
            info = fn_map.get(pname, {})
            out.append(
                {
                    "symbol": pname,
                    "addr": f"0x{by_name[pname]:016x}",
                    "file": info.get("file", ""),
                    "line": info.get("line", 1),
                    "elf": _norm_rel(str(chosen)),
                }
            )
            seen.add(pname)
    for addr, stype, name in syms:
        if len(out) >= limit:
            break
        if stype.upper() in {"T", "W"} and name.startswith("jana_") and name not in seen:
            info = fn_map.get(name, {})
            out.append(
                {
                    "symbol": name,
                    "addr": f"0x{addr:016x}",
                    "file": info.get("file", ""),
                    "line": info.get("line", 1),
                    "elf": _norm_rel(str(chosen)),
                }
            )
            seen.add(name)
    return out


def resolve_rip_symbol(rip_val: str | int, elf_path: pathlib.Path | None = None) -> dict[str, Any]:
    """Decode RIP address to symbol + file:line using addr2line, nm, and SDD index."""
    if isinstance(rip_val, int):
        addr = rip_val
    else:
        cleaned = str(rip_val).strip()
        if not cleaned:
            addr = 0
        else:
            addr = int(cleaned, 16) if cleaned.lower().startswith("0x") else int(cleaned, 0)

    rip_hex = f"0x{addr:016x}"
    if addr == 0:
        return {
            "rip": rip_hex,
            "symbol": "service_vm_heartbeat_timeout",
            "offset": 0,
            "file": "kernel/hm.c",
            "line": 556,
            "decoder": "hm-context",
            "clickable": True,
        }

    candidates: list[tuple[pathlib.Path, int]] = []
    if elf_path is not None and elf_path.exists():
        candidates.append((elf_path, addr))
    else:
        kernel_elf = BUILD_DIR / "jana-rtos.elf"
        pie_base = _NATIVE_CLIENT.get_image_base()
        # Handle PIE ASLR addresses if native debug engine was built as PIE
        if pie_base >= 0x00400000 and pie_base <= addr < pie_base + 0x02000000 and DEBUG_ENGINE_BIN.exists():
            syms_dbg = _load_nm_symbols(DEBUG_ENGINE_BIN)
            is_pie_elf = any(0 < s_addr < 0x00200000 for s_addr, _, _ in syms_dbg)
            adj = (addr - pie_base) if is_pie_elf else addr
            candidates.append((DEBUG_ENGINE_BIN, adj))
        if addr < 0x00200000:
            if kernel_elf.exists():
                candidates.append((kernel_elf, addr))
            if DEBUG_ENGINE_BIN.exists():
                candidates.append((DEBUG_ENGINE_BIN, addr))
        else:
            if DEBUG_ENGINE_BIN.exists() and not any(c[0] == DEBUG_ENGINE_BIN for c in candidates):
                candidates.append((DEBUG_ENGINE_BIN, addr))
            if kernel_elf.exists():
                candidates.append((kernel_elf, addr))

    idx = build_project_symbol_index()
    fn_map = idx.get("functions", {})

    for cand, cand_addr in candidates:
        cand_hex = f"0x{cand_addr:016x}"
        cand_key = str(cand.resolve())
        cand_mtime = cand.stat().st_mtime if cand.exists() else 0.0
        cached_rip = _RIP_CACHE.get((cand_key, cand_mtime, cand_addr))
        if cached_rip is not None:
            res_copy = dict(cached_rip)
            res_copy["rip"] = rip_hex
            return res_copy

        symbol = ""
        file_rel = ""
        line_no = 0
        decoder = ""

        if shutil.which("addr2line"):
            proc = subprocess.run(
                ["addr2line", "-e", str(cand), "-f", "-C", cand_hex],
                cwd=str(REPO_ROOT),
                text=True,
                capture_output=True,
                timeout=10,
            )
            if proc.returncode == 0:
                lines = [ln.strip() for ln in proc.stdout.splitlines() if ln.strip()]
                if len(lines) >= 2:
                    fn_raw, loc_raw = lines[0], lines[1]
                    if fn_raw != "??":
                        symbol = fn_raw
                    if ":" in loc_raw and not loc_raw.startswith("??"):
                        fpart, lpart = loc_raw.rsplit(":", 1)
                        lpart = lpart.split(" ")[0]
                        if lpart.isdigit() and int(lpart) > 0:
                            file_rel = _norm_rel(fpart)
                            line_no = int(lpart)
                            decoder = "addr2line"

        syms = _load_nm_symbols(cand)
        nm_hit = _find_nearest_nm_symbol(syms, cand_addr)
        offset = 0
        if nm_hit:
            if not symbol:
                symbol = nm_hit[0]
                decoder = decoder or "nm"
            offset = nm_hit[1]

        if symbol and (not file_rel or line_no <= 0):
            s_info = fn_map.get(symbol)
            if s_info:
                file_rel = s_info.get("file", "")
                line_no = int(s_info.get("line", 1))
                decoder = decoder or "nm+sdd-index"

        if symbol or (file_rel and line_no > 0):
            resolved = {
                "rip": rip_hex,
                "symbol": symbol or "<unknown>",
                "offset": offset,
                "file": file_rel,
                "line": line_no if line_no > 0 else 1,
                "elf": _norm_rel(str(cand)),
                "decoder": decoder or "nm",
                "clickable": bool(file_rel and (REPO_ROOT / file_rel).exists()),
            }
            _RIP_CACHE[(cand_key, cand_mtime, cand_addr)] = dict(resolved)
            return resolved

    return {
        "rip": rip_hex,
        "symbol": "partition_user_rip",
        "offset": 0,
        "file": "",
        "line": 0,
        "decoder": "unresolved",
        "clickable": False,
    }


class GdbMiParser:
    """Deterministic GDB/MI v2 record & expression parser."""

    def __init__(self, text: str) -> None:
        self.text = text
        self.pos = 0
        self.n = len(text)

    def _skip_ws(self) -> None:
        while self.pos < self.n and self.text[self.pos] in " \t":
            self.pos += 1

    def parse_c_string(self) -> str:
        assert self.text[self.pos] == '"'
        self.pos += 1
        out: list[str] = []
        while self.pos < self.n:
            ch = self.text[self.pos]
            self.pos += 1
            if ch == '"':
                break
            if ch == "\\" and self.pos < self.n:
                esc = self.text[self.pos]
                self.pos += 1
                mapping = {"n": "\n", "r": "\r", "t": "\t", "\\": "\\", '"': '"'}
                out.append(mapping.get(esc, esc))
            else:
                out.append(ch)
        return "".join(out)

    def parse_value(self) -> Any:
        self._skip_ws()
        if self.pos >= self.n:
            return None
        ch = self.text[self.pos]
        if ch == '"':
            return self.parse_c_string()
        if ch == "{":
            self.pos += 1
            obj: dict[str, Any] = {}
            while self.pos < self.n:
                self._skip_ws()
                if self.pos < self.n and self.text[self.pos] == "}":
                    self.pos += 1
                    break
                k, v = self.parse_result()
                obj[k] = v
                self._skip_ws()
                if self.pos < self.n and self.text[self.pos] == ",":
                    self.pos += 1
            return obj
        if ch == "[":
            self.pos += 1
            arr: list[Any] = []
            while self.pos < self.n:
                self._skip_ws()
                if self.pos < self.n and self.text[self.pos] == "]":
                    self.pos += 1
                    break
                # GDB/MI lists can contain bare values or key=value pairs (e.g. [frame={...},frame={...}])
                save = self.pos
                m = re.match(r"([A-Za-z0-9_-]+)=", self.text[self.pos :])
                if m:
                    k, v = self.parse_result()
                    arr.append({k: v})
                else:
                    self.pos = save
                    arr.append(self.parse_value())
                self._skip_ws()
                if self.pos < self.n and self.text[self.pos] == ",":
                    self.pos += 1
            return arr
        # Fallback bare token
        start = self.pos
        while self.pos < self.n and self.text[self.pos] not in ",}]":
            self.pos += 1
        return self.text[start : self.pos].strip()

    def parse_result(self) -> tuple[str, Any]:
        self._skip_ws()
        m = re.match(r"([A-Za-z0-9_-]+)=", self.text[self.pos :])
        if not m:
            raise ValueError(f"Expected key=value in GDB/MI at pos {self.pos}: {self.text[self.pos : self.pos + 20]!r}")
        key = m.group(1)
        self.pos += len(m.group(0))
        val = self.parse_value()
        return key, val

    @classmethod
    def parse_line(cls, raw_line: str) -> dict[str, Any]:
        line = raw_line.strip()
        if not line:
            return {"kind": "empty"}
        if line == "(gdb)":
            return {"kind": "prompt"}
        if line[0] in "~@&":
            p = cls(line[1:])
            msg = p.parse_c_string() if line[1:2] == '"' else line[1:]
            return {"kind": "stream", "stream": line[0], "text": msg}

        m_tok = re.match(r"^(\d*)([\^*+=])([a-z-]+)(.*)$", line)
        if not m_tok:
            return {"kind": "raw", "text": line}

        token = int(m_tok.group(1)) if m_tok.group(1) else None
        rec_type = m_tok.group(2)
        cls_name = m_tok.group(3)
        rest = m_tok.group(4).lstrip(",")
        data: dict[str, Any] = {}
        if rest:
            p = cls(rest)
            while p.pos < p.n:
                p._skip_ws()
                if p.pos >= p.n:
                    break
                k, v = p.parse_result()
                data[k] = v
                p._skip_ws()
                if p.pos < p.n and p.text[p.pos] == ",":
                    p.pos += 1
        return {
            "kind": {"^": "result", "*": "exec", "+": "status", "=": "notify"}.get(rec_type, "other"),
            "token": token,
            "class": cls_name,
            "data": data,
        }


def _mi_escape(text: str) -> str:
    if "\n" in text or "\r" in text or "\x00" in text:
        raise ValueError("GDB/MI argument cannot contain newlines or null bytes")
    return text.replace("\\", "\\\\").replace('"', '\\"')


class GdbMiSession:
    """GDB/MI v2 controller for QEMU -s -S or native ELF targets when gdb is installed."""

    def __init__(self, gdb_cmd: list[str] | None = None) -> None:
        self._lock = threading.Lock()
        self._gdb_cmd = gdb_cmd
        self._proc: subprocess.Popen[str] | None = None
        self._token = 100
        self._target = ""
        self._elf_rel = ""
        self._inferior_started = False
        self._session_state = "DISCONNECTED"
        self._reg_names: list[str] = []

    def _resolve_gdb_cmd(self) -> list[str] | None:
        if self._gdb_cmd is not None:
            return list(self._gdb_cmd)
        gdb_bin = shutil.which("gdb")
        return [gdb_bin] if gdb_bin else None

    def is_available(self) -> bool:
        return self._resolve_gdb_cmd() is not None

    def is_active(self) -> bool:
        return self._proc is not None and self._proc.poll() is None

    def start(self, elf_path: str = "build/jana-rtos.elf", remote: str = "127.0.0.1:1234") -> dict[str, Any]:
        base_cmd = self._resolve_gdb_cmd()
        if not base_cmd:
            return {
                "ok": False,
                "gdb_available": False,
                "backend": "gdb-mi2",
                "error": "gdb is not installed in this environment; use backend='native-rtos' for live zero-GDB debugging.",
            }
        resolved = resolve_repo_path(elf_path)
        if not resolved.exists() or not resolved.is_file():
            return {
                "ok": False,
                "gdb_available": True,
                "backend": "gdb-mi2",
                "error": f"ELF target does not exist: {elf_path}",
            }
        clean_remote = str(remote or "").strip()
        if "\n" in clean_remote or "\r" in clean_remote or "\x00" in clean_remote:
            raise ValueError("Invalid GDB remote target")

        with self._lock:
            self.stop()
            self._proc = subprocess.Popen(
                [*base_cmd, "--interpreter=mi2", "-q", str(resolved)],
                cwd=str(REPO_ROOT),
                stdin=subprocess.PIPE,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                text=True,
                bufsize=1,
            )
            self._target = clean_remote
            self._elf_rel = _norm_rel(str(resolved))
            self._inferior_started = bool(clean_remote)
            self._session_state = "PAUSED" if clean_remote else "READY"
            self._reg_names = []
            self._read_until_prompt()
            if clean_remote:
                res = self._exec_mi(f"-target-select remote {clean_remote}")
                if res.get("class") == "error":
                    self.stop()
                    return {
                        "ok": False,
                        "gdb_available": True,
                        "backend": "gdb-mi2",
                        "error": res.get("data", {}).get("msg", "target-select failed"),
                    }
            return self._collect_state_locked()

    def stop(self) -> None:
        if self._proc is not None:
            try:
                if self._proc.stdin and self._proc.poll() is None:
                    self._proc.stdin.write("-gdb-exit\n")
                    self._proc.stdin.flush()
                self._proc.wait(timeout=2)
            except Exception:
                self._proc.kill()
                try:
                    self._proc.wait(timeout=2)
                except Exception:
                    pass
            finally:
                for stream in (self._proc.stdin, self._proc.stdout, self._proc.stderr):
                    if stream is not None:
                        try:
                            stream.close()
                        except Exception:
                            pass
                self._proc = None
                self._inferior_started = False
                self._session_state = "DISCONNECTED"

    def _read_until_prompt(self, token: int | None = None) -> dict[str, Any]:
        assert self._proc is not None and self._proc.stdout is not None
        last_result: dict[str, Any] = {"class": "done", "data": {}}
        events: list[dict[str, Any]] = []
        seen_result = token is None
        while True:
            ln = self._proc.stdout.readline()
            if not ln:
                break
            rec = GdbMiParser.parse_line(ln)
            if rec["kind"] == "prompt":
                if seen_result:
                    break
            elif rec["kind"] == "result":
                last_result = rec
                if token is None or rec.get("token") == token:
                    seen_result = True
            else:
                events.append(rec)
                if rec.get("kind") == "exec":
                    if rec.get("class") == "stopped":
                        reason = rec.get("data", {}).get("reason", "")
                        self._session_state = "BREAKPOINT" if "breakpoint" in str(reason) else "PAUSED"
                    elif rec.get("class") == "running":
                        self._session_state = "RUNNING"
        last_result["events"] = events
        return last_result

    def _exec_mi(self, mi_cmd: str) -> dict[str, Any]:
        if self._proc is None or self._proc.stdin is None or self._proc.poll() is not None:
            raise RuntimeError("GDB/MI session is not active")
        self._token += 1
        tok = self._token
        self._proc.stdin.write(f"{tok}{mi_cmd}\n")
        self._proc.stdin.flush()
        return self._read_until_prompt(token=tok)

    def _list_breakpoints_locked(self) -> list[dict[str, Any]]:
        res = self._exec_mi("-break-list")
        if res.get("class") != "done":
            return []
        body = res.get("data", {}).get("BreakpointTable", {}).get("body", [])
        out: list[dict[str, Any]] = []
        for entry in body:
            bk = entry.get("bkpt", entry) if isinstance(entry, dict) else {}
            if not isinstance(bk, dict) or "number" not in bk:
                continue
            loc = bk.get("func") or ""
            if bk.get("file") and bk.get("line"):
                loc = f"{_norm_rel(str(bk['file']))}:{bk['line']}"
            elif not loc:
                loc = str(bk.get("addr", ""))
            out.append(
                {
                    "id": int(bk["number"]),
                    "location": loc,
                    "enabled": bk.get("enabled", "y") == "y",
                    "hit_count": int(bk.get("times", "0") or "0"),
                }
            )
        return out

    def _collect_state_locked(self, mem_target: str = "", mem_len: int = 64) -> dict[str, Any]:
        regs: dict[str, str] = {}
        call_stack: list[dict[str, Any]] = []
        breakpoints = self._list_breakpoints_locked()

        if self._inferior_started:
            if not self._reg_names:
                rn = self._exec_mi("-data-list-register-names")
                if rn.get("class") == "done":
                    self._reg_names = [str(x) for x in rn.get("data", {}).get("register-names", [])]
            rv = self._exec_mi("-data-list-register-values x")
            if rv.get("class") == "done":
                for pair in rv.get("data", {}).get("register-values", []):
                    if not isinstance(pair, dict):
                        continue
                    num = int(pair.get("number", -1))
                    rname = self._reg_names[num] if 0 <= num < len(self._reg_names) and self._reg_names[num] else f"r{num}"
                    if rname in {"rip", "rsp", "rbp", "rax", "rdi", "rsi", "rdx", "rcx", "eflags", "rflags", "cr0", "cr3", "cr4"}:
                        key = "rflags" if rname == "eflags" else rname
                        regs[key] = str(pair.get("value", "0x0"))

            st_res = self._exec_mi("-stack-list-frames")
            if st_res.get("class") == "done":
                for fr_wrap in st_res.get("data", {}).get("stack", []):
                    fr = fr_wrap.get("frame", fr_wrap) if isinstance(fr_wrap, dict) else {}
                    if isinstance(fr, dict):
                        call_stack.append(
                            {
                                "level": int(fr.get("level", len(call_stack))),
                                "func": str(fr.get("func", "<unknown>")),
                                "file": _norm_rel(str(fr.get("file", ""))),
                                "line": int(fr.get("line", 1) or 1),
                                "addr": str(fr.get("addr", "0x0")),
                            }
                        )

        rip_addr = regs.get("rip", call_stack[0]["addr"] if call_stack else "0x0")
        elf_p = (REPO_ROOT / self._elf_rel) if self._elf_rel else None
        rip_sym = resolve_rip_symbol(rip_addr, elf_path=elf_p)
        mem_data = self._read_memory_locked(mem_target, mem_len).get("memory") if (self._inferior_started and mem_target) else None

        return {
            "ok": True,
            "backend": "gdb-mi2",
            "gdb_available": self.is_available(),
            "session_active": True,
            "session_state": self._session_state,
            "target": self._target or "native",
            "elf": self._elf_rel,
            "tick": 0,
            "phase": 0,
            "active_core": 0,
            "active_partition": 0,
            "registers": regs,
            "rip_symbol": rip_sym,
            "call_stack": call_stack,
            "breakpoints": breakpoints,
            "variables": [],
            "arrays": [],
            "memory": mem_data,
            "addr2line_available": shutil.which("addr2line") is not None,
            "nm_available": shutil.which("nm") is not None,
        }

    def get_state(self, mem_target: str = "", mem_len: int = 64) -> dict[str, Any]:
        with self._lock:
            if not self.is_active():
                return {
                    "ok": self.is_available(),
                    "backend": "gdb-mi2",
                    "gdb_available": self.is_available(),
                    "session_active": False,
                    "session_state": "DISCONNECTED",
                    "message": (
                        "GDB/MI v2 ready; click Connect/Start with ELF and optional remote (e.g. 127.0.0.1:1234)"
                        if self.is_available()
                        else "gdb not installed; native-rtos active"
                    ),
                }
            return self._collect_state_locked(mem_target=mem_target, mem_len=mem_len)

    def control(self, action: str) -> dict[str, Any]:
        with self._lock:
            if not self.is_active():
                return {"ok": False, "backend": "gdb-mi2", "gdb_available": self.is_available(), "error": "GDB/MI session is not started"}
            if action in {"step", "step_into"}:
                cmd = "-exec-step" if self._inferior_started else "-exec-start"
                self._inferior_started = True
            elif action == "step_over":
                cmd = "-exec-next" if self._inferior_started else "-exec-start"
                self._inferior_started = True
            elif action == "step_out":
                cmd = "-exec-finish" if self._inferior_started else "-exec-start"
                self._inferior_started = True
            elif action in {"continue", "run"}:
                cmd = "-exec-continue" if self._inferior_started else "-exec-run"
                self._inferior_started = True
            elif action in {"stop", "pause"}:
                cmd = "-exec-interrupt"
            elif action == "status":
                return self._collect_state_locked()
            else:
                raise ValueError(f"Unsupported GDB/MI control action: {action}")

            res = self._exec_mi(cmd)
            if res.get("class") == "error":
                return {"ok": False, "backend": "gdb-mi2", "error": res.get("data", {}).get("msg", f"{cmd} failed")}
            return self._collect_state_locked()

    def manage_breakpoint(self, action: str, location: str = "", bp_id: int | None = None) -> dict[str, Any]:
        with self._lock:
            if not self.is_active():
                return {"ok": False, "backend": "gdb-mi2", "error": "GDB/MI session is not started"}
            if action == "add":
                loc = _mi_escape(location.strip())
                if not loc:
                    raise ValueError("Breakpoint location cannot be empty")
                res = self._exec_mi(f"-break-insert {loc}")
            elif action == "remove":
                if bp_id is None:
                    raise ValueError("bp_id is required")
                res = self._exec_mi(f"-break-delete {int(bp_id)}")
            elif action == "toggle":
                if bp_id is None:
                    raise ValueError("bp_id is required")
                bps = self._list_breakpoints_locked()
                cur = next((b for b in bps if b["id"] == int(bp_id)), None)
                if cur is None:
                    return {"ok": False, "backend": "gdb-mi2", "error": "Breakpoint ID not found"}
                cmd = "-break-disable" if cur["enabled"] else "-break-enable"
                res = self._exec_mi(f"{cmd} {int(bp_id)}")
            elif action == "clear":
                bps = self._list_breakpoints_locked()
                if bps:
                    ids = " ".join(str(b["id"]) for b in bps)
                    res = self._exec_mi(f"-break-delete {ids}")
                else:
                    res = {"class": "done"}
            else:
                raise ValueError(f"Unsupported breakpoint action: {action}")

            if res.get("class") == "error":
                return {"ok": False, "backend": "gdb-mi2", "error": res.get("data", {}).get("msg", "breakpoint command failed")}
            return {"ok": True, "backend": "gdb-mi2", "breakpoints": self._list_breakpoints_locked()}

    def _inspect_expr_locked(self, expr: str) -> dict[str, Any]:
        safe_expr = _mi_escape(expr.strip())
        if not safe_expr:
            return {"ok": False, "error": "Expression cannot be empty"}
        val_r = self._exec_mi(f'-data-evaluate-expression "{safe_expr}"')
        if val_r.get("class") != "done":
            return {"ok": False, "name": expr, "error": val_r.get("data", {}).get("msg", "evaluation failed")}
        sz_r = self._exec_mi(f'-data-evaluate-expression "sizeof({safe_expr})"')
        addr_r = self._exec_mi(f'-data-evaluate-expression "&({safe_expr})"')
        type_r = self._exec_mi(f'-var-create - * "{safe_expr}"')
        c_type = type_r.get("data", {}).get("type", "unknown")
        if type_r.get("class") == "done" and "name" in type_r.get("data", {}):
            self._exec_mi(f'-var-delete "{type_r["data"]["name"]}"')
        val_dec = str(val_r.get("data", {}).get("value", ""))
        val_hex = ""
        try:
            ival = int(val_dec, 0)
            val_hex = f"0x{ival & 0xFFFFFFFFFFFFFFFF:x}"
        except Exception:
            val_hex = val_dec
        return {
            "ok": True,
            "name": expr,
            "c_type": c_type,
            "kind": "gdb-expr",
            "category": "gdb-mi2",
            "size_bytes": int(sz_r.get("data", {}).get("value", "0") or "0"),
            "addr": str(addr_r.get("data", {}).get("value", "0x0")).split()[0],
            "value_dec": val_dec,
            "value_hex": val_hex,
            "mutable": True,
        }

    def inspect_expr(self, expr: str) -> dict[str, Any]:
        with self._lock:
            return self._inspect_expr_locked(expr)

    def inspect_variables(self, name: str | None = None) -> dict[str, Any]:
        with self._lock:
            if not self.is_active():
                return {"ok": False, "backend": "gdb-mi2", "error": "GDB/MI session is not started", "variables": [], "arrays": []}
            targets = [name.strip()] if (name and name.strip()) else ["g_mc_sched", "g_hm_state", "g_space_state", "g_spsc_ring"]
            vars_out: list[dict[str, Any]] = []
            for t in targets:
                res = self._inspect_expr_locked(t)
                if res.get("ok"):
                    vars_out.append(res)
            return {"ok": True, "backend": "gdb-mi2", "tick": 0, "variables": vars_out, "arrays": []}

    def write_expr(self, expr: str, value: str) -> dict[str, Any]:
        safe_expr = _mi_escape(expr.strip())
        safe_val = _mi_escape(value.strip())
        if not safe_expr or not safe_val:
            return {"ok": False, "error": "Invalid variable or value"}
        with self._lock:
            before = self._inspect_expr_locked(expr)
            vc = self._exec_mi(f'-var-create - * "{safe_expr}"')
            if vc.get("class") != "done":
                return {"ok": False, "error": vc.get("data", {}).get("msg", "var-create failed")}
            vname = vc["data"]["name"]
            c_type = vc.get("data", {}).get("type", before.get("c_type", "unknown"))
            try:
                va = self._exec_mi(f'-var-assign "{vname}" "{safe_val}"')
                if va.get("class") != "done":
                    return {"ok": False, "error": va.get("data", {}).get("msg", "var-assign failed")}
                after = self._inspect_expr_locked(expr)
                return {
                    "ok": True,
                    "backend": "gdb-mi2",
                    "expr": expr,
                    "c_type": c_type,
                    "size_bytes": after.get("size_bytes", before.get("size_bytes", 0)),
                    "addr": after.get("addr", before.get("addr", "0x0")),
                    "old_value_dec": before.get("value_dec", ""),
                    "new_value_dec": after.get("value_dec", va.get("data", {}).get("value", value)),
                    "new_value_hex": after.get("value_hex", ""),
                    "verified_readback": True,
                }
            finally:
                self._exec_mi(f'-var-delete "{vname}"')

    def _read_memory_locked(self, target: str = "0x0", length: int = 64) -> dict[str, Any]:
        if not self.is_active():
            return {"ok": False, "backend": "gdb-mi2", "error": "GDB/MI session is not started"}
        clean = _mi_escape(target.strip())
        clamped = max(1, min(256, int(length)))
        if re.match(r"^0x[0-9a-fA-F]+$", clean) or clean.isdigit():
            addr_expr = clean
        else:
            ev = self._exec_mi(f'-data-evaluate-expression "&({clean})"')
            if ev.get("class") != "done":
                return {"ok": False, "backend": "gdb-mi2", "error": ev.get("data", {}).get("msg", "Cannot resolve address")}
            addr_expr = str(ev.get("data", {}).get("value", "0x0")).split()[0]

        mr = self._exec_mi(f"-data-read-memory-bytes {addr_expr} {clamped}")
        if mr.get("class") != "done":
            return {"ok": False, "backend": "gdb-mi2", "error": mr.get("data", {}).get("msg", "memory read failed")}
        mem_list = mr.get("data", {}).get("memory", [])
        if not mem_list:
            return {"ok": False, "backend": "gdb-mi2", "error": "Empty memory response"}
        chunk = mem_list[0]
        base_int = int(str(chunk.get("begin", addr_expr)), 16)
        raw_bytes = bytes.fromhex(str(chunk.get("contents", "")))
        rows: list[dict[str, Any]] = []
        for off in range(0, len(raw_bytes), 16):
            sl = raw_bytes[off : off + 16]
            ascii_str = "".join(chr(b) if 0x20 <= b <= 0x7E else "." for b in sl)
            rows.append(
                {
                    "addr": f"0x{base_int + off:016x}",
                    "offset": off,
                    "bytes": list(sl),
                    "ascii": ascii_str,
                }
            )
        return {
            "ok": True,
            "backend": "gdb-mi2",
            "memory": {
                "base_addr": f"0x{base_int:016x}",
                "size_bytes": len(raw_bytes),
                "rows": rows,
            },
        }

    def read_memory(self, target: str = "0x0", length: int = 64) -> dict[str, Any]:
        with self._lock:
            return self._read_memory_locked(target=target, length=length)


class NativeDebugClient:
    """Thread-safe controller for the compiled C11 native live RTOS debug engine."""

    def __init__(self) -> None:
        self._lock = threading.Lock()
        self._proc: subprocess.Popen[str] | None = None

    def _ensure_started(self) -> None:
        ensure_native_tools_built()
        if self._proc is None or self._proc.poll() is not None:
            self._proc = subprocess.Popen(
                [str(DEBUG_ENGINE_BIN)],
                cwd=str(REPO_ROOT),
                stdin=subprocess.PIPE,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                text=True,
                bufsize=1,
            )

    def get_image_base(self) -> int:
        proc = self._proc
        if proc is None or proc.poll() is not None:
            return 0
        maps_p = pathlib.Path(f"/proc/{proc.pid}/maps")
        if not maps_p.exists():
            return 0
        try:
            for ln in maps_p.read_text(encoding="utf-8", errors="replace").splitlines():
                if "jana_debug_engine" in ln:
                    addr_part = ln.split("-", 1)[0]
                    return int(addr_part, 16)
        except Exception:
            return 0
        return 0

    def command(self, cmd_line: str) -> dict[str, Any]:
        if "\n" in cmd_line or "\r" in cmd_line:
            raise ValueError("Debug command must be single-line")
        with self._lock:
            self._ensure_started()
            assert self._proc is not None and self._proc.stdin is not None and self._proc.stdout is not None
            self._proc.stdin.write(cmd_line + "\n")
            self._proc.stdin.flush()
            out_line = self._proc.stdout.readline()
            if not out_line:
                stderr = self._proc.stderr.read() if self._proc.stderr else ""
                self.close()
                raise RuntimeError(f"jana_debug_engine terminated unexpectedly: {stderr}")
            return json.loads(out_line)

    def close(self) -> None:
        if self._proc is not None:
            try:
                if self._proc.stdin and self._proc.poll() is None:
                    self._proc.stdin.write("QUIT\n")
                    self._proc.stdin.flush()
                self._proc.wait(timeout=2)
            except Exception:
                self._proc.kill()
                try:
                    self._proc.wait(timeout=2)
                except Exception:
                    pass
            finally:
                for stream in (self._proc.stdin, self._proc.stdout, self._proc.stderr):
                    if stream is not None:
                        try:
                            stream.close()
                        except Exception:
                            pass
                self._proc = None


_NATIVE_CLIENT = NativeDebugClient()
_GDB_SESSION = GdbMiSession()

_SUB_LOCK = threading.Lock()
_SUBSCRIBERS: dict[int, queue.Queue[tuple[str, dict[str, Any]]]] = {}
_NEXT_SUB_ID = 1

_STATE_LOCK = threading.RLock()
_RUN_LOCK = threading.Lock()
_RUN_THREAD: threading.Thread | None = None
_RUN_STOP = threading.Event()
_RUN_ACTIVE = False
_RUN_INTERVAL_MS = 250
_RUN_MEM_TARGET = "g_telemetry_samples"
_RUN_MEM_LEN = 64


def subscribe_events() -> tuple[int, queue.Queue[tuple[str, dict[str, Any]]]]:
    global _NEXT_SUB_ID
    q: queue.Queue[tuple[str, dict[str, Any]]] = queue.Queue(maxsize=32)
    with _SUB_LOCK:
        sid = _NEXT_SUB_ID
        _NEXT_SUB_ID += 1
        _SUBSCRIBERS[sid] = q
    return sid, q


def unsubscribe_events(sub_id: int) -> None:
    with _SUB_LOCK:
        _SUBSCRIBERS.pop(sub_id, None)


def publish_event(event_type: str, payload: dict[str, Any]) -> None:
    with _SUB_LOCK:
        subs = list(_SUBSCRIBERS.values())
    for q in subs:
        try:
            q.put_nowait((event_type, payload))
        except queue.Full:
            try:
                q.get_nowait()
                q.put_nowait((event_type, payload))
            except Exception:
                pass


def _stop_runner() -> None:
    global _RUN_ACTIVE, _RUN_THREAD
    with _RUN_LOCK:
        _RUN_ACTIVE = False
        _RUN_STOP.set()
        th = _RUN_THREAD
        _RUN_THREAD = None
    if th is not None and th.is_alive() and th is not threading.current_thread():
        th.join(timeout=1.5)


def _shutdown_all() -> None:
    _stop_runner()
    _NATIVE_CLIENT.close()
    _GDB_SESSION.stop()


atexit.register(_shutdown_all)


def _collect_native_state(mem_target: str = "g_telemetry_samples", mem_len: int = 64) -> dict[str, Any]:
    clean_mem = (mem_target or "g_telemetry_samples").strip()
    if any(c.isspace() for c in clean_mem):
        clean_mem = "g_telemetry_samples"
    clamped_len = max(1, min(256, int(mem_len)))

    with _STATE_LOCK:
        status = _NATIVE_CLIENT.command("STATUS")
        inspect_data = _NATIVE_CLIENT.command("INSPECT")
        mem_data = _NATIVE_CLIENT.command(f"MEM {clean_mem} {clamped_len}")
        if not mem_data.get("ok") and clean_mem != "g_telemetry_samples":
            mem_data = _NATIVE_CLIENT.command("MEM g_telemetry_samples 64")
    # Enrich RIP in registers & call stack with symbolic decoder
    rip_info = resolve_rip_symbol(status["registers"]["rip"])
    status["rip_symbol"] = rip_info
    for frame in status.get("call_stack", []):
        dec = resolve_rip_symbol(frame.get("addr", "0x0"))
        if dec.get("symbol") and dec["symbol"] != "partition_user_rip":
            frame["decoded_symbol"] = dec["symbol"]
    status["variables"] = inspect_data.get("variables", [])
    status["arrays"] = inspect_data.get("arrays", [])
    status["threads"] = inspect_data.get("threads", {})
    status["queues"] = inspect_data.get("queues", {})
    status["memory"] = mem_data.get("memory")
    status["running"] = _RUN_ACTIVE
    status["run_interval_ms"] = _RUN_INTERVAL_MS
    if _RUN_ACTIVE and status.get("session_state") == "PAUSED":
        status["session_state"] = "RUNNING"
    status["gdb_available"] = _GDB_SESSION.is_available()
    status["addr2line_available"] = shutil.which("addr2line") is not None
    status["nm_available"] = shutil.which("nm") is not None
    return status


def _runner_loop(stop_ev: threading.Event) -> None:
    global _RUN_ACTIVE
    while not stop_ev.is_set():
        try:
            with _STATE_LOCK:
                if stop_ev.is_set():
                    break
                _NATIVE_CLIENT.command("STEP")
                st = _collect_native_state(mem_target=_RUN_MEM_TARGET, mem_len=_RUN_MEM_LEN)
            if st.get("session_state") in {"BREAKPOINT", "WATCHPOINT", "STOPPED"}:
                with _RUN_LOCK:
                    _RUN_ACTIVE = False
                    stop_ev.set()
                st["running"] = False
                publish_event("debug_state", st)
                break
            publish_event("debug_state", st)
        except Exception as exc:
            with _RUN_LOCK:
                _RUN_ACTIVE = False
                stop_ev.set()
            publish_event("debug_error", {"error": str(exc)})
            break
        with _RUN_LOCK:
            delay_s = max(0.05, _RUN_INTERVAL_MS / 1000.0)
        if stop_ev.wait(timeout=delay_s):
            break


def get_debug_state(
    backend: str = "native-rtos",
    mem_target: str = "g_telemetry_samples",
    mem_len: int = 64,
) -> dict[str, Any]:
    clean_mem = (mem_target or "g_telemetry_samples").strip()
    if any(c.isspace() for c in clean_mem):
        clean_mem = "g_telemetry_samples"
    clamped_len = max(1, min(256, int(mem_len)))

    if backend == "gdb-mi2":
        return _GDB_SESSION.get_state(mem_target=clean_mem if mem_target else "", mem_len=clamped_len)

    return _collect_native_state(mem_target=clean_mem, mem_len=clamped_len)


def start_debug_session(
    backend: str = "native-rtos",
    elf_path: str = "build/jana-rtos.elf",
    remote: str = "127.0.0.1:1234",
) -> dict[str, Any]:
    _stop_runner()
    if backend == "gdb-mi2":
        return _GDB_SESSION.start(elf_path=elf_path, remote=remote)
    with _STATE_LOCK:
        _NATIVE_CLIENT.command("RESET")
        st = _collect_native_state()
    publish_event("debug_state", st)
    return st


def control_debug(
    action: str,
    backend: str = "native-rtos",
    mem_target: str = "g_telemetry_samples",
    mem_len: int = 64,
    interval_ms: int | None = None,
) -> dict[str, Any]:
    global _RUN_ACTIVE, _RUN_THREAD, _RUN_STOP, _RUN_INTERVAL_MS, _RUN_MEM_TARGET, _RUN_MEM_LEN
    if backend == "gdb-mi2":
        return _GDB_SESSION.control(action)

    if action == "run":
        with _RUN_LOCK:
            if interval_ms is not None:
                _RUN_INTERVAL_MS = max(50, min(2000, int(interval_ms)))
            _RUN_MEM_TARGET = (mem_target or "g_telemetry_samples").strip() or "g_telemetry_samples"
            _RUN_MEM_LEN = max(1, min(256, int(mem_len)))
            if not _RUN_ACTIVE:
                _RUN_ACTIVE = True
                stop_ev = threading.Event()
                _RUN_STOP = stop_ev
                _RUN_THREAD = threading.Thread(target=_runner_loop, args=(stop_ev,), name="jana-dbg-runner", daemon=True)
                _RUN_THREAD.start()
        st = _collect_native_state(mem_target=_RUN_MEM_TARGET, mem_len=_RUN_MEM_LEN)
        with _RUN_LOCK:
            is_still_running = _RUN_ACTIVE
        if is_still_running and st.get("session_state") not in {"BREAKPOINT", "WATCHPOINT", "STOPPED"}:
            st["running"] = True
            st["session_state"] = "RUNNING"
        publish_event("debug_state", st)
        return st

    _stop_runner()

    cmd_map = {
        "pause": "PAUSE",
        "step": "STEP",
        "step_over": "STEP_OVER",
        "step_into": "STEP_INTO",
        "step_out": "STEP_OUT",
        "continue": "CONTINUE",
        "stop": "STOP",
        "reset": "RESET",
        "status": "STATUS",
    }
    if action not in cmd_map:
        raise ValueError(f"Unsupported debug action: {action}")
    with _STATE_LOCK:
        _NATIVE_CLIENT.command(cmd_map[action])
        st = _collect_native_state(mem_target=mem_target, mem_len=mem_len)
    publish_event("debug_state", st)
    return st


def manage_breakpoint(
    action: str,
    location: str = "",
    bp_id: int | None = None,
    backend: str = "native-rtos",
) -> dict[str, Any]:
    if backend == "gdb-mi2":
        return _GDB_SESSION.manage_breakpoint(action=action, location=location, bp_id=bp_id)
    if action == "add":
        if not location.strip():
            raise ValueError("Breakpoint location cannot be empty")
        res = _NATIVE_CLIENT.command(f"BP_ADD {location.strip()}")
    elif action == "remove":
        if bp_id is None:
            raise ValueError("bp_id is required")
        res = _NATIVE_CLIENT.command(f"BP_DEL {int(bp_id)}")
    elif action == "toggle":
        if bp_id is None:
            raise ValueError("bp_id is required")
        res = _NATIVE_CLIENT.command(f"BP_TOGGLE {int(bp_id)}")
    elif action == "clear":
        res = _NATIVE_CLIENT.command("BP_CLEAR")
    else:
        raise ValueError(f"Unsupported breakpoint action: {action}")
    publish_event("debug_state", _collect_native_state())
    return res


def manage_watchpoint(
    action: str,
    expr: str = "",
    wp_id: int | None = None,
    backend: str = "native-rtos",
) -> dict[str, Any]:
    if backend == "gdb-mi2":
        if action == "add":
            return _GDB_SESSION.manage_breakpoint(action="add", location=expr)
        if action == "remove":
            return _GDB_SESSION.manage_breakpoint(action="remove", bp_id=wp_id)
        return {"ok": True, "backend": "gdb-mi2", "watchpoints": []}
    if action == "add":
        clean = expr.strip()
        if not clean or any(c.isspace() for c in clean):
            return {"ok": False, "error": "Invalid watchpoint expression"}
        res = _NATIVE_CLIENT.command(f"WP_ADD {clean}")
    elif action == "remove":
        if wp_id is None:
            raise ValueError("wp_id is required")
        res = _NATIVE_CLIENT.command(f"WP_DEL {int(wp_id)}")
    elif action == "toggle":
        if wp_id is None:
            raise ValueError("wp_id is required")
        res = _NATIVE_CLIENT.command(f"WP_TOGGLE {int(wp_id)}")
    elif action == "clear":
        res = _NATIVE_CLIENT.command("WP_CLEAR")
    elif action == "list":
        st = _NATIVE_CLIENT.command("STATUS")
        return {"ok": True, "watchpoints": st.get("watchpoints", [])}
    else:
        raise ValueError(f"Unsupported watchpoint action: {action}")
    publish_event("debug_state", _collect_native_state())
    return res


def get_threads_view(backend: str = "native-rtos") -> dict[str, Any]:
    if backend == "gdb-mi2":
        return {"ok": True, "backend": "gdb-mi2", "threads": {"threads": [], "mutexes": [], "semaphores": []}}
    return _NATIVE_CLIENT.command("THREADS")


def get_queues_view(backend: str = "native-rtos") -> dict[str, Any]:
    if backend == "gdb-mi2":
        return {"ok": True, "backend": "gdb-mi2", "queues": {"mq": [], "shm": [], "spsc": {}, "ivshmem": {}, "ipc_caps": []}}
    return _NATIVE_CLIENT.command("QUEUES")


def thread_sync_op(action: str, target_id: int = 0, tid: int = 0, backend: str = "native-rtos") -> dict[str, Any]:
    if backend == "gdb-mi2":
        return {"ok": False, "error": "Thread sync ops are only available on native-rtos"}
    clean = action.strip()
    if clean not in {"lock_mutex", "unlock_mutex", "sem_post", "sem_trywait"}:
        raise ValueError(f"Unsupported thread sync op: {action}")
    res = _NATIVE_CLIENT.command(f"THREAD_OP {clean} {int(target_id)} {int(tid)}")
    publish_event("debug_state", _collect_native_state())
    return res


def queue_op(
    action: str,
    index: int = 0,
    payload: str = "IDE_MSG",
    prio: int = 1,
    backend: str = "native-rtos",
) -> dict[str, Any]:
    if backend == "gdb-mi2":
        return {"ok": False, "error": "Queue ops are only available on native-rtos"}
    clean = action.strip()
    if clean not in {"mq_send", "mq_recv", "spsc_enqueue", "spsc_dequeue", "ivshmem_send", "ivshmem_recv"}:
        raise ValueError(f"Unsupported queue op: {action}")
    safe_payload = re.sub(r"\s+", "_", (payload or "IDE_MSG").strip())[:48] or "IDE_MSG"
    res = _NATIVE_CLIENT.command(f"QUEUE_OP {clean} {int(index)} {safe_payload} {int(prio)}")
    publish_event("debug_state", _collect_native_state())
    return res


def inspect_variables(name: str | None = None, backend: str = "native-rtos") -> dict[str, Any]:
    if backend == "gdb-mi2":
        return _GDB_SESSION.inspect_variables(name=name)
    data = _NATIVE_CLIENT.command("INSPECT")
    if name:
        q = name.strip()
        vars_match = [v for v in data.get("variables", []) if v["name"] == q or q in v["name"]]
        arrs_match = [a for a in data.get("arrays", []) if a["name"] == q or q in a["name"]]
        return {"ok": True, "backend": "native-rtos", "tick": data.get("tick", 0), "variables": vars_match, "arrays": arrs_match}
    return data


def write_live_variable(expr: str, value: Any, backend: str = "native-rtos") -> dict[str, Any]:
    if backend == "gdb-mi2":
        return _GDB_SESSION.write_expr(str(expr).strip(), str(value).strip())
    clean_expr = str(expr).strip()
    clean_val = str(value).strip()
    if not clean_expr or any(c.isspace() for c in clean_expr):
        return {"ok": False, "error": "Invalid variable/element expression"}
    if not clean_val or any(c.isspace() for c in clean_val):
        return {"ok": False, "error": "Value must be a single non-empty token"}
    res = _NATIVE_CLIENT.command(f"WRITE {clean_expr} {clean_val}")
    if res.get("ok"):
        publish_event("debug_state", _collect_native_state())
    return res


def read_live_memory(
    target: str = "g_telemetry_samples",
    length: int = 64,
    backend: str = "native-rtos",
) -> dict[str, Any]:
    if backend == "gdb-mi2":
        return _GDB_SESSION.read_memory(target=target, length=length)
    clean_target = str(target).strip() or "g_telemetry_samples"
    if any(c.isspace() for c in clean_target):
        return {"ok": False, "error": "Invalid memory target"}
    clamped = max(1, min(256, int(length)))
    return _NATIVE_CLIENT.command(f"MEM {clean_target} {clamped}")


def _enrich_hm_view(raw_hm: dict[str, Any]) -> dict[str, Any]:
    decoded_trace: list[dict[str, Any]] = []
    for entry in raw_hm.get("trace", []):
        dec = resolve_rip_symbol(entry.get("rip", "0x0"))
        enriched = dict(entry)
        enriched["rip_decoded"] = dec
        decoded_trace.append(enriched)
    return {
        "ok": raw_hm.get("ok", True),
        "status_code": raw_hm.get("status_code", 0),
        "status_message": raw_hm.get("status_message", "OK"),
        "last_action": raw_hm.get("last_action", "IGNORE"),
        "source": raw_hm.get("source", "kernel/hm.c (live)"),
        "fault_classes": ["#DE", "#UD", "#DF", "#GP", "#PF", "TSP_OVERRUN", "LINUX_HB_LOSS"],
        "actions": ["IGNORE", "RESTART_PART", "STOP_PART", "SAFE_MODE"],
        "heartbeat_states": ["ONLINE", "LOST", "SAFE_DEGRADED"],
        "default_policies": [
            {"partition_id": 0, "#DE": "RESTART_PART", "#UD": "RESTART_PART", "#DF": "SAFE_MODE", "#GP": "STOP_PART", "#PF": "STOP_PART", "TSP_OVERRUN": "IGNORE", "LINUX_HB_LOSS": "IGNORE"},
            {"partition_id": 1, "#DE": "RESTART_PART", "#UD": "STOP_PART", "#DF": "SAFE_MODE", "#GP": "STOP_PART", "#PF": "STOP_PART", "TSP_OVERRUN": "IGNORE", "LINUX_HB_LOSS": "SAFE_MODE"},
            {"partition_id": 2, "#DE": "IGNORE", "#UD": "STOP_PART", "#DF": "SAFE_MODE", "#GP": "STOP_PART", "#PF": "STOP_PART", "TSP_OVERRUN": "IGNORE", "LINUX_HB_LOSS": "IGNORE"},
        ],
        "num_partitions": raw_hm.get("num_partitions", 3),
        "safe_mode": raw_hm.get("safe_mode", False),
        "trace_capacity": raw_hm.get("trace_capacity", 16),
        "trace_count": raw_hm.get("trace_count", len(decoded_trace)),
        "trace_total": raw_hm.get("trace_total", len(decoded_trace)),
        "parts": raw_hm.get("parts", []),
        "heartbeat": raw_hm.get("heartbeat", {}),
        "trace": decoded_trace,
        "elf_symbols": list_elf_symbols(limit=12),
    }


def get_live_hm_view() -> dict[str, Any]:
    raw = _NATIVE_CLIENT.command("HM_STATUS")
    return _enrich_hm_view(raw)


def reset_hm_state() -> dict[str, Any]:
    raw = _NATIVE_CLIENT.command("HM_RESET")
    return _enrich_hm_view(raw)


def inject_hm_fault(
    part_id: int,
    fault_class: str | int,
    rip: str | int = "0x0",
    err_code: str | int = "0x0",
    tick: int | None = None,
) -> dict[str, Any]:
    pid = int(part_id)
    if isinstance(fault_class, str):
        fc_clean = fault_class.strip().upper()
        if fc_clean in FAULT_CLASS_MAP:
            fc = FAULT_CLASS_MAP[fc_clean]
        else:
            fc = int(fc_clean)
    else:
        fc = int(fault_class)

    if isinstance(rip, int):
        rip_int = rip
    else:
        r_str = str(rip).strip()
        rip_int = int(r_str, 16) if r_str.lower().startswith("0x") else int(r_str, 0)

    if isinstance(err_code, int):
        err_int = err_code
    else:
        e_str = str(err_code).strip() or "0"
        err_int = int(e_str, 16) if e_str.lower().startswith("0x") else int(e_str, 0)

    if tick is None:
        st = _NATIVE_CLIENT.command("STATUS")
        tick_val = int(st.get("tick", 0)) + 1
    else:
        tick_val = max(0, int(tick))

    raw = _NATIVE_CLIENT.command(f"HM_FAULT {pid} {fc} {rip_int:x} {err_int:x} {tick_val}")
    return _enrich_hm_view(raw)


def recover_hm_partition(part_id: int) -> dict[str, Any]:
    raw = _NATIVE_CLIENT.command(f"HM_RECOVER {int(part_id)}")
    return _enrich_hm_view(raw)


def hm_heartbeat_op(action: str, seq: int | None = None, linux_part_id: int = 1, tick: int | None = None) -> dict[str, Any]:
    if action == "feed":
        if seq is None:
            cur = _NATIVE_CLIENT.command("HM_STATUS")
            seq_val = int(cur.get("heartbeat", {}).get("last_seq", 0)) + 1
        else:
            seq_val = int(seq)
        raw = _NATIVE_CLIENT.command(f"HM_HB_FEED {seq_val}")
        return _enrich_hm_view(raw)
    if action == "tick":
        if tick is None:
            st = _NATIVE_CLIENT.command("STATUS")
            tick_val = int(st.get("tick", 0)) + 1
        else:
            tick_val = max(0, int(tick))
        raw = _NATIVE_CLIENT.command(f"HM_HB_TICK {int(linux_part_id)} {tick_val}")
        return _enrich_hm_view(raw)
    raise ValueError(f"Unsupported heartbeat action: {action}")
