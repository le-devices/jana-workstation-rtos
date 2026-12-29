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
import re
import subprocess
import sys
from typing import Any

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
DEFAULT_VERSION = "1.7.0"
DEFAULT_OUT = REPO_ROOT / "build" / "release" / f"jana-workstation-rtos-v{DEFAULT_VERSION}-manifest.json"
TOP_LEVEL_EXCLUDED_DIRS = {".git", ".frama-c", "build", "tools", "certification", "states"}
ANY_DEPTH_EXCLUDED_DIRS = {"__pycache__"}
EXCLUDED_DIRS = TOP_LEVEL_EXCLUDED_DIRS | ANY_DEPTH_EXCLUDED_DIRS
SPDX_EXTS = {".c", ".h", ".S", ".ld", ".py", ".js", ".css", ".html", ".sh", ".md", ".yml", ".yaml"}
SPDX_EXEMPT_NAMES = {"LICENSE", "NOTICE", "Makefile", "Dockerfile", ".gitignore", ".clang-tidy", ".gitattributes"}
LEGACY_BRAND = "AE" + "GIS"
LEGACY_BRAND_EXEMPT = {"AGENTS.md", "verification_panel.py", "build_release_manifest.py"}
SHA256_RE = re.compile(r"^[0-9a-f]{64}$")
VERSION_RE = re.compile(r"^[A-Za-z0-9][A-Za-z0-9._-]{0,63}$")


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


def validate_version(version: str) -> str:
    if not isinstance(version, str) or not VERSION_RE.match(version) or ".." in version:
        raise ValueError(f"Unsafe or invalid release version: {version!r}")
    return version


def default_out_for_version(version: str) -> pathlib.Path:
    ver = validate_version(version)
    return REPO_ROOT / "build" / "release" / f"jana-workstation-rtos-v{ver}-manifest.json"


def _is_canonical_rel_path(rel: str) -> bool:
    if not rel or "\x00" in rel or "\\" in rel or rel.startswith("/") or rel.endswith("/") or "//" in rel:
        return False
    parts = rel.split("/")
    if any(p in ("", ".", "..") for p in parts):
        return False
    if ":" in parts[0] or pathlib.PureWindowsPath(rel).is_absolute():
        return False
    return True


def _has_symlink_component(root: pathlib.Path, rel: str) -> bool:
    cur = root
    for part in rel.split("/"):
        cur = cur / part
        if cur.is_symlink():
            return True
    return False


def _collect_public_disk_files(repo_root: pathlib.Path) -> tuple[list[str], list[str], list[str]]:
    disk_files: list[str] = []
    dump_files: list[str] = []
    symlink_entries: list[str] = []
    for root, dirs, files in os.walk(repo_root):
        root_p = pathlib.Path(root)
        is_root = root_p == repo_root
        kept_dirs: list[str] = []
        for d in sorted(dirs):
            if d in ANY_DEPTH_EXCLUDED_DIRS or (is_root and d in TOP_LEVEL_EXCLUDED_DIRS):
                continue
            dpath = root_p / d
            if dpath.is_symlink():
                symlink_entries.append(str(dpath.relative_to(repo_root)).replace("\\", "/"))
                continue
            kept_dirs.append(d)
        dirs[:] = kept_dirs
        for fname in sorted(files):
            fpath = root_p / fname
            rel = str(fpath.relative_to(repo_root)).replace("\\", "/")
            if fpath.is_symlink():
                symlink_entries.append(rel)
                continue
            if fname.endswith(".dump"):
                dump_files.append(rel)
                continue
            disk_files.append(rel)
    disk_files.sort()
    dump_files.sort()
    symlink_entries.sort()
    return disk_files, dump_files, symlink_entries


def build_manifest(version: str = DEFAULT_VERSION) -> dict[str, Any]:
    files_out: list[dict[str, Any]] = []
    missing_spdx: list[str] = []
    brand_leaks: list[str] = []
    cert_leaks: list[str] = []

    disk_files, dump_files, symlink_entries = _collect_public_disk_files(REPO_ROOT)
    for rel in disk_files:
        fpath = REPO_ROOT / rel
        fname = fpath.name
        if "certification" in pathlib.PurePosixPath(rel).parts:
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
    if elf_path.is_symlink():
        symlink_entries.append("build/jana-rtos.elf")
    elif elf_path.is_file():
        elf_info = {
            "path": "build/jana-rtos.elf",
            "size_bytes": elf_path.stat().st_size,
            "sha256": _sha256_file(elf_path),
        }

    ok = not (missing_spdx or brand_leaks or cert_leaks or dump_files or symlink_entries)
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
            "symlink_entries": symlink_entries,
        },
        "files": files_out,
    }


def verify_manifest(manifest_path: pathlib.Path, repo_root: pathlib.Path = REPO_ROOT) -> tuple[bool, list[str]]:
    errors: list[str] = []
    if not manifest_path.is_file():
        return False, [f"Manifest file not found: {manifest_path}"]

    try:
        doc = json.loads(manifest_path.read_text(encoding="utf-8"))
    except (json.JSONDecodeError, UnicodeDecodeError, OSError) as exc:
        return False, [f"Invalid or unreadable manifest JSON: {exc}"]

    if not isinstance(doc, dict):
        return False, [f"Manifest root must be a JSON object, got {type(doc).__name__}"]

    if doc.get("product") != "JANA RTOS Workstation":
        errors.append(f"Unexpected product: {doc.get('product')!r}")
    if doc.get("license") != "Apache-2.0":
        errors.append(f"Unexpected license: {doc.get('license')!r}")
    if doc.get("boundary_clean") is not True:
        errors.append(f"boundary_clean is not true: {doc.get('boundary_clean')!r}")
    ver = doc.get("version")
    if not isinstance(ver, str) or not VERSION_RE.match(ver) or ".." in ver:
        errors.append(f"Invalid version: {ver!r}")

    checks = doc.get("checks")
    if not isinstance(checks, dict):
        errors.append("Manifest 'checks' must be a JSON object")
    else:
        for key in ("missing_spdx", "brand_leaks", "certification_leaks", "dump_files"):
            vals = checks.get(key)
            if not isinstance(vals, list) or vals:
                errors.append(f"Check '{key}' non-empty or invalid: {vals!r}")
        if "symlink_entries" in checks:
            svals = checks.get("symlink_entries")
            if not isinstance(svals, list) or svals:
                errors.append(f"Check 'symlink_entries' non-empty or invalid: {svals!r}")

    files = doc.get("files")
    if not isinstance(files, list) or not files:
        errors.append("Manifest files list must be non-empty")
        return False, errors

    if doc.get("file_count") != len(files):
        errors.append(f"file_count mismatch: {doc.get('file_count')} != {len(files)}")

    repo_resolved = repo_root.resolve()
    seen_paths: set[str] = set()
    for idx, entry in enumerate(files):
        if not isinstance(entry, dict):
            errors.append(f"Manifest entry #{idx} must be a JSON object")
            continue
        rel = entry.get("path")
        if not isinstance(rel, str) or not _is_canonical_rel_path(rel):
            errors.append(f"Invalid or non-canonical relative path in manifest: {rel!r}")
            continue
        if _has_symlink_component(repo_root, rel):
            errors.append(f"Symlink path not permitted in manifest: {rel}")
            continue

        target = (repo_root / rel).resolve()
        try:
            canon = target.relative_to(repo_resolved).as_posix()
        except ValueError:
            errors.append(f"Path escapes repository root: {rel}")
            continue
        if canon != rel:
            errors.append(f"Non-canonical path in manifest: {rel!r} (resolved to {canon!r})")
            continue
        if canon in seen_paths:
            errors.append(f"Duplicate path in manifest: {canon}")
            continue
        seen_paths.add(canon)

        canon_parts = pathlib.PurePosixPath(canon).parts
        if "certification" in canon_parts:
            errors.append(f"Proprietary certification path leaked in manifest: {canon}")
            continue
        if canon_parts[0] in TOP_LEVEL_EXCLUDED_DIRS or any(part in ANY_DEPTH_EXCLUDED_DIRS for part in canon_parts):
            errors.append(f"Excluded directory path listed in manifest: {canon}")
            continue
        if canon.endswith(".dump"):
            errors.append(f"Stray dump file listed in manifest: {canon}")
            continue
        if entry.get("license") != "Apache-2.0":
            errors.append(f"Unexpected license on {canon}: {entry.get('license')!r}")

        expected_sha = entry.get("sha256")
        if not isinstance(expected_sha, str) or not SHA256_RE.match(expected_sha):
            errors.append(f"Invalid SHA-256 format on {canon}: {expected_sha!r}")
        expected_size = entry.get("size_bytes")
        if isinstance(expected_size, bool) or not isinstance(expected_size, int) or expected_size < 0:
            errors.append(f"Invalid size_bytes on {canon}: {expected_size!r}")

        if not target.is_file():
            errors.append(f"File missing on disk: {canon}")
            continue
        actual_sha = _sha256_file(target)
        if actual_sha != expected_sha:
            errors.append(f"SHA-256 mismatch on {canon}: expected {expected_sha}, got {actual_sha}")
        if target.stat().st_size != expected_size:
            errors.append(f"Size mismatch on {canon}: expected {expected_size}, got {target.stat().st_size}")

    elf_info = doc.get("kernel_elf")
    if elf_info is not None:
        if not isinstance(elf_info, dict):
            errors.append(f"kernel_elf must be an object or null, got {type(elf_info).__name__}")
        else:
            if elf_info.get("path") != "build/jana-rtos.elf":
                errors.append(f"Unexpected kernel_elf path: {elf_info.get('path')!r}")
            elf_sha = elf_info.get("sha256")
            if not isinstance(elf_sha, str) or not SHA256_RE.match(elf_sha):
                errors.append(f"Invalid kernel_elf sha256: {elf_sha!r}")
            elf_size = elf_info.get("size_bytes")
            if isinstance(elf_size, bool) or not isinstance(elf_size, int) or elf_size < 0:
                errors.append(f"Invalid kernel_elf size_bytes: {elf_size!r}")
            elf_path = repo_root / "build" / "jana-rtos.elf"
            if elf_path.is_symlink():
                errors.append("Symlink not permitted for kernel ELF: build/jana-rtos.elf")
            elif elf_path.is_file():
                actual_elf_sha = _sha256_file(elf_path)
                if actual_elf_sha != elf_sha:
                    errors.append(f"Kernel ELF SHA-256 mismatch: expected {elf_sha}, got {actual_elf_sha}")
                actual_elf_size = elf_path.stat().st_size
                if actual_elf_size != elf_size:
                    errors.append(f"Kernel ELF size mismatch: expected {elf_size}, got {actual_elf_size}")

    disk_files, dump_files, symlink_entries = _collect_public_disk_files(repo_root)
    for srel in symlink_entries:
        errors.append(f"Symlink entry not permitted on disk: {srel}")
    for drel in dump_files:
        errors.append(f"Stray dump file on disk: {drel}")
    for urel in sorted(set(disk_files) - seen_paths):
        errors.append(f"Unlisted public file on disk: {urel}")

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

    try:
        version = validate_version(args.version)
        out_path = pathlib.Path(args.out) if args.out else default_out_for_version(version)
    except ValueError as exc:
        print(f"[RELEASE-MANIFEST ERROR] {exc}", file=sys.stderr)
        return 1

    manifest = build_manifest(version=version)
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
