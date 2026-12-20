#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""
JANA RTOS Workstation — Ring 3 SDK Builder (libjana-posix.a + Per-Slot W^X ELF64 + Signing, M9).
@req HLR-POSIX-001, HLR-SHELL-005, HLR-IDE-004
@llr LLR-SLOT-001, LLR-IDE-007
"""

from __future__ import annotations

import argparse
import json
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile
from typing import Any

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from ide import deploy_flow  # noqa: E402
from ide.sdd_lsp import FREESTANDING_CFLAGS  # noqa: E402

SDK_ROOT = REPO_ROOT / "sdk"
SDK_INC = SDK_ROOT / "include"
SDK_LIB = SDK_ROOT / "lib"
SDK_EXAMPLES = SDK_ROOT / "examples"
SDK_LD_TEMPLATE = SDK_ROOT / "jana_slot.ld.in"
SDK_BUILD_DIR = REPO_ROOT / "build" / "sdk"
LIBJANA_POSIX = SDK_BUILD_DIR / "libjana-posix.a"
SLOT_PHYS_START = 0x04000000
SLOT_PHYS_WINDOW = 0x00100000
MAX_LIVE_ELF_BYTES = 16384


def list_examples() -> list[str]:
    if not SDK_EXAMPLES.exists():
        return []
    return sorted(p.parent.name for p in SDK_EXAMPLES.glob("*/main.c"))


def build_libjana_posix(force: bool = False) -> pathlib.Path:
    SDK_BUILD_DIR.mkdir(parents=True, exist_ok=True)
    if not shutil.which("gcc") or not shutil.which("ar"):
        raise RuntimeError("gcc and ar are required to build libjana-posix.a")

    deps = [
        SDK_INC / "jana_sdk.h",
        SDK_LIB / "jana_rt_crt0.c",
        SDK_LIB / "jana_sdk_posix.c",
    ]
    if not force and LIBJANA_POSIX.exists():
        lib_mtime = LIBJANA_POSIX.stat().st_mtime
        if all(d.exists() and d.stat().st_mtime <= lib_mtime for d in deps):
            return LIBJANA_POSIX

    objs: list[str] = []
    for src in (SDK_LIB / "jana_rt_crt0.c", SDK_LIB / "jana_sdk_posix.c"):
        obj = SDK_BUILD_DIR / (src.stem + ".o")
        cmd = [
            "gcc",
            *FREESTANDING_CFLAGS,
            f"-I{SDK_INC}",
            "-c",
            str(src),
            "-o",
            str(obj),
        ]
        proc = subprocess.run(cmd, cwd=str(REPO_ROOT), text=True, capture_output=True, timeout=30)
        if proc.returncode != 0:
            raise RuntimeError(f"Failed compiling {src.name}:\n{proc.stderr}")
        objs.append(str(obj))

    ar_proc = subprocess.run(["ar", "rcs", str(LIBJANA_POSIX), *objs], cwd=str(REPO_ROOT), text=True, capture_output=True, timeout=30)
    if ar_proc.returncode != 0:
        raise RuntimeError(f"Failed archiving libjana-posix.a:\n{ar_proc.stderr}")
    return LIBJANA_POSIX


def build_and_sign_app(
    app_name: str,
    slot_id: int = 0,
    src_path: pathlib.Path | None = None,
    force_lib: bool = False,
) -> dict[str, Any]:
    if not (0 <= slot_id < 4):
        raise ValueError("slot_id must be in 0..3 for live Ring 3 slots")
    if not shutil.which("ld"):
        raise RuntimeError("ld is required to link Ring 3 ELF64 apps")

    deploy_flow.ensure_native_tools_built()
    lib_path = build_libjana_posix(force=force_lib)
    app_src = src_path if src_path is not None else (SDK_EXAMPLES / app_name / "main.c")
    if not app_src.exists():
        raise FileNotFoundError(f"App source not found: {app_src}")

    slot_base = SLOT_PHYS_START + (slot_id * SLOT_PHYS_WINDOW)
    text_vaddr = f"0x{slot_base + 0x1000:08x}"
    data_vaddr = f"0x{slot_base + 0x4000:08x}"

    ld_text = SDK_LD_TEMPLATE.read_text(encoding="utf-8")
    ld_text = ld_text.replace("__JANA_TEXT_VADDR__", text_vaddr).replace("__JANA_DATA_VADDR__", data_vaddr)

    out_dir = SDK_BUILD_DIR / "apps"
    out_dir.mkdir(parents=True, exist_ok=True)
    elf_out = out_dir / f"{app_name}_slot{slot_id}.elf"

    with tempfile.TemporaryDirectory(prefix="jana_sdk_build_") as tmpdir:
        tmp = pathlib.Path(tmpdir)
        ld_path = tmp / "slot.ld"
        ld_path.write_text(ld_text, encoding="utf-8")
        app_obj = tmp / "main.o"

        c_proc = subprocess.run(
            ["gcc", *FREESTANDING_CFLAGS, f"-I{SDK_INC}", "-c", str(app_src), "-o", str(app_obj)],
            cwd=str(REPO_ROOT),
            text=True,
            capture_output=True,
            timeout=30,
        )
        if c_proc.returncode != 0:
            raise RuntimeError(f"Failed compiling {app_src}:\n{c_proc.stderr}")

        ld_proc = subprocess.run(
            [
                "ld",
                "-m",
                "elf_x86_64",
                "-T",
                str(ld_path),
                "-nostdlib",
                "-n",
                "-o",
                str(elf_out),
                str(app_obj),
                "--start-group",
                str(lib_path),
                "--end-group",
            ],
            cwd=str(REPO_ROOT),
            text=True,
            capture_output=True,
            timeout=30,
        )
        if ld_proc.returncode != 0:
            raise RuntimeError(f"Failed linking {elf_out.name}:\n{ld_proc.stderr}")

    elf_bytes = elf_out.read_bytes()
    if len(elf_bytes) > MAX_LIVE_ELF_BYTES:
        raise RuntimeError(f"ELF64 exceeds live mailbox capacity ({len(elf_bytes)} > {MAX_LIVE_ELF_BYTES})")

    if shutil.which("nm"):
        nm_proc = subprocess.run(["nm", "-u", str(elf_out)], text=True, capture_output=True, timeout=15)
        if nm_proc.returncode != 0 or nm_proc.stdout.strip():
            raise RuntimeError(f"ELF64 has undefined symbols:\n{nm_proc.stdout}{nm_proc.stderr}")

    simd_count = 0
    if shutil.which("objdump"):
        od_proc = subprocess.run(["objdump", "-d", str(elf_out)], text=True, capture_output=True, timeout=15)
        simd_matches = re.findall(r"%[xyz]mm\d+|%mm[0-7]\b", od_proc.stdout)
        simd_count = len(simd_matches)
        if od_proc.returncode != 0 or simd_count > 0:
            raise RuntimeError(f"ELF64 contains forbidden SIMD/FPU instructions: {simd_matches[:5]}")

    py_sig = deploy_flow.compute_elf64_integrity_tag(elf_bytes)
    sign_proc = subprocess.run(
        [str(deploy_flow.SHELL_BRIDGE_BIN), "--sign-elf", str(elf_out), "--slot", str(slot_id)],
        cwd=str(REPO_ROOT),
        text=True,
        capture_output=True,
        timeout=15,
    )
    if sign_proc.returncode != 0:
        raise RuntimeError(f"jana_shell_bridge --sign-elf failed:\n{sign_proc.stderr}")
    c_sig = json.loads(sign_proc.stdout)
    if py_sig["integrity_tag_hex"] != c_sig["integrity_tag_hex"]:
        raise RuntimeError(f"Integrity tag mismatch Python={py_sig['integrity_tag_hex']} vs C={c_sig['integrity_tag_hex']}")
    if not c_sig["slot_fit_ok"]:
        raise RuntimeError(f"ELF64 failed W^X slot {slot_id} fit check")

    sig_meta: dict[str, Any] = {
        "app_name": app_name,
        "slot_id": slot_id,
        "lib_path": str(lib_path),
        "elf_path": str(elf_out),
        "elf_size": len(elf_bytes),
        "integrity_tag_hex": c_sig["integrity_tag_hex"],
        "integrity_tag_u64": c_sig["integrity_tag_u64"],
        "entry_vaddr": c_sig["entry_vaddr"],
        "phnum": c_sig["phnum"],
        "slot_fit_ok": c_sig["slot_fit_ok"],
        "undefined_symbols": 0,
        "simd_instructions": simd_count,
        "wx_verified": True,
    }
    elf_out.with_suffix(".sig.json").write_text(json.dumps(sig_meta, indent=2) + "\n", encoding="utf-8")
    return sig_meta


def main() -> int:
    parser = argparse.ArgumentParser(description="Build libjana-posix.a and Ring 3 ELF64 SDK apps")
    parser.add_argument("--app", default=None, help="Sample app name (pid_controller, ivshmem_telemetry, mq_worker, wcet_jitter_bench)")
    parser.add_argument("--src", default=None, help="Custom app C source file")
    parser.add_argument("--slot", type=int, default=0, help="Target static slot (0..3)")
    parser.add_argument("--all", action="store_true", help="Build libjana-posix.a and all SDK sample apps")
    parser.add_argument("--force", action="store_true", help="Force rebuild of libjana-posix.a")
    args = parser.parse_args()

    if args.all:
        lib = build_libjana_posix(force=args.force)
        results = [build_and_sign_app(name, slot_id=args.slot, force_lib=False) for name in list_examples()]
        print(json.dumps({"ok": True, "lib": str(lib), "apps": results}, indent=2))
        return 0

    if not args.app and not args.src:
        parser.error("Provide --app <name>, --src <path>, or --all")
    app_name = args.app or pathlib.Path(args.src).stem
    src_p = pathlib.Path(args.src) if args.src else None
    res = build_and_sign_app(app_name=app_name, slot_id=args.slot, src_path=src_p, force_lib=args.force)
    print(json.dumps({"ok": True, "app": res}, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
