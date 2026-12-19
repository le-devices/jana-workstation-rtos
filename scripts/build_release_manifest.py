#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""
JANA RTOS Workstation — Deterministic Public Open-Source Release Manifest Builder (Milestone 7).
@req HLR-SAFE-004, HLR-IDE-002
@llr LLR-IDE-004
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import pathlib
import subprocess
import sys
from typing import Any

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
DEFAULT_OUT = REPO_ROOT / "build" / "release" / "jana-workstation-rtos-v1.0.0-manifest.json"
EXCLUDED_DIRS = {".git", ".frama-c", "build", "tools", "certification", "__pycache__", "states"}
SPDX_EXTS = {".c", ".h", ".S", ".ld", ".py", ".js", ".css", ".html", ".sh", ".md"}
SPDX_EXEMPT_NAMES = {"LICENSE", "NOTICE", "Makefile", "Dockerfile", ".gitignore", ".clang-tidy", ".gitattributes"}
LEGACY_BRAND = "AE" + "GIS"
LEGACY_BRAND_EXEMPT = {"AGENTS.md", "verification_panel.py", "build_release_manifest.py"}


def _sha256_file(path: pathlib.Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as fp:
        for chunk in iter(lambda: fp.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def _git_head(cwd: pathlib.Path) -> str:
    try:
        proc = subprocess.run(["git", "rev-parse", "HEAD"], cwd=str(cwd), text=True, capture_output=True, timeout=10)
        return proc.stdout.strip() if proc.returncode == 0 else "unknown"
    except Exception:
        return "unknown"


def build_manifest(version: str = "1.0.0") -> dict[str, Any]:
    files_out: list[dict[str, Any]] = []
    missing_spdx: list[str] = []
    brand_leaks: list[str] = []
    cert_leaks: list[str] = []
    dump_files: list[str] = []

    for root, dirs, files in os.walk(REPO_ROOT):
        dirs[:] = sorted(d for d in dirs if d not in EXCLUDED_DIRS)
        root_p = pathlib.Path(root)
        for fname in sorted(files):
            fpath = root_p / fname
            rel = str(fpath.relative_to(REPO_ROOT)).replace("\\", "/")
            if fname.endswith(".dump"):
                dump_files.append(rel)
                continue
            if rel.startswith("certification/"):
                cert_leaks.append(rel)
                continue

            if fpath.suffix in SPDX_EXTS and fname not in SPDX_EXEMPT_NAMES:
                text = fpath.read_text(encoding="utf-8", errors="ignore")
                if "SPDX-License-Identifier: Apache-2.0" not in text:
                    missing_spdx.append(rel)
                if LEGACY_BRAND in text and fname not in LEGACY_BRAND_EXEMPT:
                    brand_leaks.append(rel)

            files_out.append(
                {
                    "path": rel,
                    "size_bytes": fpath.stat().st_size,
                    "sha256": _sha256_file(fpath),
                    "license": "Apache-2.0",
                }
            )

    elf_path = REPO_ROOT / "build" / "jana-rtos.elf"
    elf_info: dict[str, Any] | None = None
    if elf_path.exists():
        elf_info = {
            "path": "build/jana-rtos.elf",
            "size_bytes": elf_path.stat().st_size,
            "sha256": _sha256_file(elf_path),
        }

    ok = not (missing_spdx or brand_leaks or cert_leaks or dump_files)
    return {
        "product": "JANA RTOS Workstation",
        "version": version,
        "license": "Apache-2.0",
        "repository": "le-devices/jana-workstation-rtos",
        "git_head": _git_head(REPO_ROOT),
        "boundary_clean": ok,
        "file_count": len(files_out),
        "kernel_elf": elf_info,
        "checks": {
            "missing_spdx": missing_spdx,
            "brand_leaks": brand_leaks,
            "certification_leaks": cert_leaks,
            "dump_files": dump_files,
        },
        "files": files_out,
    }


def main() -> int:
    parser = argparse.ArgumentParser(description="Build public Apache-2.0 release manifest")
    parser.add_argument("--version", default="1.0.0", help="Release version string")
    parser.add_argument("--out", default=str(DEFAULT_OUT), help="Output JSON manifest path")
    args = parser.parse_args()

    manifest = build_manifest(version=args.version)
    out_path = pathlib.Path(args.out)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")

    print(
        f"[RELEASE-MANIFEST] v{manifest['version']} | files={manifest['file_count']} | "
        f"clean={manifest['boundary_clean']} | out={out_path}"
    )
    if not manifest["boundary_clean"]:
        print(f"[RELEASE-MANIFEST ERROR] {json.dumps(manifest['checks'])}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
