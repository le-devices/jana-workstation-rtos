#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""
JANA RTOS Workstation — Deterministic Public Open-Source Release Manifest Builder & Verifier (M7/M15).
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
DEFAULT_VERSION = "1.7.0"
DEFAULT_OUT = REPO_ROOT / "build" / "release" / f"jana-workstation-rtos-v{DEFAULT_VERSION}-manifest.json"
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


def default_out_for_version(version: str) -> pathlib.Path:
    return REPO_ROOT / "build" / "release" / f"jana-workstation-rtos-v{version}-manifest.json"


def build_manifest(version: str = DEFAULT_VERSION) -> dict[str, Any]:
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


def verify_manifest(manifest_path: pathlib.Path) -> tuple[bool, list[str]]:
    errors: list[str] = []
    if not manifest_path.exists():
        return False, [f"Manifest file not found: {manifest_path}"]

    try:
        doc = json.loads(manifest_path.read_text(encoding="utf-8"))
    except json.JSONDecodeError as exc:
        return False, [f"Invalid JSON in manifest: {exc}"]

    if doc.get("product") != "JANA RTOS Workstation":
        errors.append(f"Unexpected product: {doc.get('product')!r}")
    if doc.get("license") != "Apache-2.0":
        errors.append(f"Unexpected license: {doc.get('license')!r}")
    if doc.get("boundary_clean") is not True:
        errors.append(f"boundary_clean is not true: {doc.get('boundary_clean')!r}")
    if not isinstance(doc.get("version"), str) or not doc["version"].strip():
        errors.append(f"Invalid version: {doc.get('version')!r}")

    checks = doc.get("checks") or {}
    for key in ("missing_spdx", "brand_leaks", "certification_leaks", "dump_files"):
        vals = checks.get(key)
        if not isinstance(vals, list) or vals:
            errors.append(f"Check '{key}' non-empty or invalid: {vals!r}")

    files = doc.get("files")
    if not isinstance(files, list) or not files:
        errors.append("Manifest files list must be non-empty")
        return False, errors

    if doc.get("file_count") != len(files):
        errors.append(f"file_count mismatch: {doc.get('file_count')} != {len(files)}")

    repo_resolved = REPO_ROOT.resolve()
    seen_paths: set[str] = set()
    for entry in files:
        rel = str(entry.get("path") or "")
        if not rel or rel.startswith("/") or ".." in pathlib.PurePosixPath(rel).parts:
            errors.append(f"Invalid relative path in manifest: {rel!r}")
            continue
        if rel in seen_paths:
            errors.append(f"Duplicate path in manifest: {rel}")
            continue
        seen_paths.add(rel)
        if rel.startswith("certification/"):
            errors.append(f"Proprietary certification path leaked in manifest: {rel}")
            continue
        if rel.endswith(".dump"):
            errors.append(f"Stray dump file listed in manifest: {rel}")
            continue
        if entry.get("license") != "Apache-2.0":
            errors.append(f"Unexpected license on {rel}: {entry.get('license')!r}")

        target = (REPO_ROOT / rel).resolve()
        try:
            target.relative_to(repo_resolved)
        except ValueError:
            errors.append(f"Path escapes repository root: {rel}")
            continue
        if not target.is_file():
            errors.append(f"File missing on disk: {rel}")
            continue
        actual_sha = _sha256_file(target)
        if actual_sha != entry.get("sha256"):
            errors.append(f"SHA-256 mismatch on {rel}: expected {entry.get('sha256')}, got {actual_sha}")
        if target.stat().st_size != entry.get("size_bytes"):
            errors.append(f"Size mismatch on {rel}: expected {entry.get('size_bytes')}, got {target.stat().st_size}")

    elf_info = doc.get("kernel_elf")
    if isinstance(elf_info, dict):
        elf_path = REPO_ROOT / "build" / "jana-rtos.elf"
        if elf_path.is_file():
            actual_elf_sha = _sha256_file(elf_path)
            if actual_elf_sha != elf_info.get("sha256"):
                errors.append(
                    f"Kernel ELF SHA-256 mismatch: expected {elf_info.get('sha256')}, got {actual_elf_sha}"
                )

    return len(errors) == 0, errors


def main() -> int:
    parser = argparse.ArgumentParser(description="Build or verify public Apache-2.0 release manifest")
    parser.add_argument("--version", default=DEFAULT_VERSION, help="Release version string")
    parser.add_argument("--out", default=None, help="Output JSON manifest path (defaults to versioned path)")
    parser.add_argument("--verify", metavar="PATH", help="Verify an existing public Apache-2.0 manifest JSON file")
    args = parser.parse_args()

    if args.verify:
        ok, errs = verify_manifest(pathlib.Path(args.verify))
        if ok:
            print(f"[RELEASE-MANIFEST] VERIFY PASS: {args.verify}")
            return 0
        for e in errs:
            print(f"[RELEASE-MANIFEST ERROR] {e}", file=sys.stderr)
        return 1

    manifest = build_manifest(version=args.version)
    out_path = pathlib.Path(args.out) if args.out else default_out_for_version(args.version)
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
