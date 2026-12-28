#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""
JANA RTOS Workstation — Deterministic CycloneDX 1.5 SBOM Generator & Verifier (Milestone 11).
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
import shutil
import subprocess
import sys
import uuid
from typing import Any

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
DEFAULT_VERSION = "1.7.0"
DEFAULT_OUT = REPO_ROOT / "build" / "release" / f"jana-workstation-rtos-v{DEFAULT_VERSION}-sbom.cdx.json"
TOP_LEVEL_EXCLUDED_DIRS = {".git", ".frama-c", "build", "tools", "certification", "states"}
ANY_DEPTH_EXCLUDED_DIRS = {"__pycache__"}
EXCLUDED_DIRS = TOP_LEVEL_EXCLUDED_DIRS | ANY_DEPTH_EXCLUDED_DIRS
UUID_URN_RE = re.compile(r"^urn:uuid:[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$")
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


def _cmd_version(cmd: list[str]) -> str:
    exe = shutil.which(cmd[0])
    if not exe and cmd[0] == "frama-c":
        local_fc = pathlib.Path.home() / ".local" / "bin" / "frama-c"
        if local_fc.exists():
            exe = str(local_fc)
    if not exe:
        return "not-installed"
    try:
        proc = subprocess.run([exe, *cmd[1:]], text=True, capture_output=True, timeout=15)
        lines = (proc.stdout or proc.stderr).strip().splitlines()
        return lines[0][:120] if lines else "unknown"
    except Exception:
        return "unknown"


def _tool_components() -> list[dict[str, Any]]:
    tool_cmds = [
        ("gcc", ["gcc", "--version"]),
        ("frama-c", ["frama-c", "-version"]),
        ("z3", ["z3", "--version"]),
        ("cbmc", ["cbmc", "--version"]),
        ("cppcheck", ["cppcheck", "--version"]),
        ("clang-tidy", ["clang-tidy", "--version"]),
        ("qemu-system-x86_64", ["qemu-system-x86_64", "--version"]),
        ("java", ["java", "-version"]),
        ("python3", ["python3", "--version"]),
    ]
    items: list[dict[str, Any]] = []
    for name, cmd in tool_cmds:
        ver = _cmd_version(cmd)
        items.append(
            {
                "type": "application",
                "bom-ref": f"tool:{name}",
                "name": name,
                "version": ver,
            }
        )
    return items


def validate_version(version: str) -> str:
    if not isinstance(version, str) or not VERSION_RE.match(version) or ".." in version:
        raise ValueError(f"Unsafe or invalid release version: {version!r}")
    return version


def default_out_for_version(version: str) -> pathlib.Path:
    ver = validate_version(version)
    return REPO_ROOT / "build" / "release" / f"jana-workstation-rtos-v{ver}-sbom.cdx.json"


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


def build_sbom(version: str = DEFAULT_VERSION) -> dict[str, Any]:
    git_head = _git_head(REPO_ROOT)
    serial = "urn:uuid:" + str(
        uuid.uuid5(uuid.NAMESPACE_URL, f"https://github.com/le-devices/jana-workstation-rtos/{version}/{git_head}")
    )

    disk_files, dump_files, symlink_entries = _collect_public_disk_files(REPO_ROOT)
    cert_leaks = [rel for rel in disk_files if "certification" in pathlib.PurePosixPath(rel).parts]
    elf_path = REPO_ROOT / "build" / "jana-rtos.elf"
    if elf_path.is_symlink():
        symlink_entries.append("build/jana-rtos.elf")

    if symlink_entries:
        raise ValueError(f"Symlink entries not permitted on disk: {symlink_entries}")
    if dump_files:
        raise ValueError(f"Stray dump files not permitted on disk: {dump_files}")
    if cert_leaks:
        raise ValueError(f"Proprietary certification path leaked in public tree: {cert_leaks}")

    components: list[dict[str, Any]] = []
    for rel in disk_files:
        fpath = REPO_ROOT / rel
        components.append(
            {
                "type": "file",
                "bom-ref": f"file:{rel}",
                "name": rel,
                "version": version,
                "purl": f"pkg:generic/le-devices/jana-workstation-rtos@{version}?file={rel}",
                "licenses": [{"license": {"id": "Apache-2.0"}}],
                "hashes": [{"alg": "SHA-256", "content": _sha256_file(fpath)}],
                "properties": [{"name": "jana:size_bytes", "value": str(fpath.stat().st_size)}],
            }
        )

    if elf_path.is_file():
        components.append(
            {
                "type": "firmware",
                "bom-ref": "firmware:build/jana-rtos.elf",
                "name": "build/jana-rtos.elf",
                "version": version,
                "purl": f"pkg:generic/le-devices/jana-workstation-rtos-elf@{version}",
                "licenses": [{"license": {"id": "Apache-2.0"}}],
                "hashes": [{"alg": "SHA-256", "content": _sha256_file(elf_path)}],
                "properties": [{"name": "jana:size_bytes", "value": str(elf_path.stat().st_size)}],
            }
        )

    return {
        "bomFormat": "CycloneDX",
        "specVersion": "1.5",
        "serialNumber": serial,
        "version": 1,
        "metadata": {
            "component": {
                "type": "operating-system",
                "bom-ref": "jana-workstation-rtos",
                "name": "jana-workstation-rtos",
                "version": version,
                "description": "JANA RTOS Workstation — Safety-Critical POSIX Time-and-Space Partitioned Microkernel (x86_64)",
                "licenses": [{"license": {"id": "Apache-2.0"}}],
                "purl": f"pkg:generic/le-devices/jana-workstation-rtos@{version}",
                "externalReferences": [
                    {
                        "type": "vcs",
                        "url": "https://github.com/le-devices/jana-workstation-rtos",
                    }
                ],
            },
            "tools": {"components": _tool_components()},
            "properties": [
                {"name": "jana:git_head", "value": git_head},
                {"name": "jana:certification_excluded", "value": "true"},
                {"name": "jana:dynamic_memory", "value": "prohibited"},
            ],
        },
        "components": components,
    }


def _extract_size_prop(comp: dict[str, Any]) -> int | None:
    props = comp.get("properties")
    if not isinstance(props, list):
        return None
    for p in props:
        if isinstance(p, dict) and p.get("name") == "jana:size_bytes":
            val = p.get("value")
            if isinstance(val, str) and val.isdigit():
                return int(val)
            return -1
    return None


def verify_sbom(sbom_path: pathlib.Path, repo_root: pathlib.Path = REPO_ROOT) -> tuple[bool, list[str]]:
    errors: list[str] = []
    if not sbom_path.is_file():
        return False, [f"SBOM file not found: {sbom_path}"]

    try:
        doc = json.loads(sbom_path.read_text(encoding="utf-8"))
    except (json.JSONDecodeError, UnicodeDecodeError, OSError) as exc:
        return False, [f"Invalid or unreadable SBOM JSON: {exc}"]

    if not isinstance(doc, dict):
        return False, [f"SBOM root must be a JSON object, got {type(doc).__name__}"]

    if doc.get("bomFormat") != "CycloneDX":
        errors.append(f"Invalid bomFormat: {doc.get('bomFormat')!r}")
    if doc.get("specVersion") != "1.5":
        errors.append(f"Invalid specVersion: {doc.get('specVersion')!r}")
    serial = str(doc.get("serialNumber") or "")
    if not UUID_URN_RE.match(serial):
        errors.append(f"Invalid serialNumber: {serial!r}")

    metadata = doc.get("metadata")
    meta_comp = metadata.get("component") if isinstance(metadata, dict) else None
    if not isinstance(meta_comp, dict):
        errors.append("Missing metadata.component")
    else:
        meta_lics = [
            entry.get("license", {}).get("id")
            for entry in (meta_comp.get("licenses") or [])
            if isinstance(entry, dict) and isinstance(entry.get("license"), dict)
        ]
        if meta_lics != ["Apache-2.0"]:
            errors.append(f"Unexpected metadata.component license: {meta_lics}")

    comps = doc.get("components")
    if not isinstance(comps, list) or len(comps) == 0:
        errors.append("components list must be non-empty")
        return False, errors

    repo_resolved = repo_root.resolve()
    seen_names: set[str] = set()
    checked_files = 0
    for idx, c in enumerate(comps):
        if not isinstance(c, dict):
            errors.append(f"Component #{idx} must be a JSON object")
            continue
        name = c.get("name")
        ctype = c.get("type")
        if not isinstance(name, str) or not isinstance(ctype, str):
            errors.append(f"Component #{idx} missing string name/type")
            continue

        lic_ids = [
            entry.get("license", {}).get("id")
            for entry in (c.get("licenses") or [])
            if isinstance(entry, dict) and isinstance(entry.get("license"), dict)
        ]
        if lic_ids != ["Apache-2.0"]:
            errors.append(f"Unexpected license on {name}: {lic_ids}")

        hashes = c.get("hashes")
        if not isinstance(hashes, list) or not hashes or not isinstance(hashes[0], dict) or hashes[0].get("alg") != "SHA-256":
            errors.append(f"Missing SHA-256 hash on {name}")
            continue
        expected_sha = hashes[0].get("content")
        if not isinstance(expected_sha, str) or not SHA256_RE.match(expected_sha):
            errors.append(f"Invalid SHA-256 hash format on {name}: {expected_sha!r}")
            continue

        if ctype == "file":
            if not _is_canonical_rel_path(name):
                errors.append(f"Invalid or non-canonical file path in SBOM: {name!r}")
                continue
            if _has_symlink_component(repo_root, name):
                errors.append(f"Symlink path not permitted in SBOM: {name}")
                continue
            target = (repo_root / name).resolve()
            try:
                canon = target.relative_to(repo_resolved).as_posix()
            except ValueError:
                errors.append(f"Path escapes repository root: {name}")
                continue
            if canon != name:
                errors.append(f"Non-canonical file path in SBOM: {name!r} (resolved to {canon!r})")
                continue
            if canon in seen_names:
                errors.append(f"Duplicate component in SBOM: {canon}")
                continue
            seen_names.add(canon)

            canon_parts = pathlib.PurePosixPath(canon).parts
            if "certification" in canon_parts:
                errors.append(f"Proprietary certification path leaked in SBOM: {canon}")
                continue
            if canon_parts[0] in TOP_LEVEL_EXCLUDED_DIRS or any(part in ANY_DEPTH_EXCLUDED_DIRS for part in canon_parts):
                errors.append(f"Excluded directory path listed in SBOM: {canon}")
                continue
            if canon.endswith(".dump"):
                errors.append(f"Stray dump file listed in SBOM: {canon}")
                continue
            if not target.is_file():
                errors.append(f"File missing on disk: {canon}")
                continue
            actual_sha = _sha256_file(target)
            if actual_sha != expected_sha:
                errors.append(f"SHA-256 mismatch on {canon}: expected {expected_sha}, got {actual_sha}")
            expected_size = _extract_size_prop(c)
            if expected_size is not None and target.stat().st_size != expected_size:
                errors.append(f"Size mismatch on {canon}: expected {expected_size}, got {target.stat().st_size}")
            checked_files += 1
        elif ctype == "firmware" and name == "build/jana-rtos.elf":
            if name in seen_names:
                errors.append(f"Duplicate component in SBOM: {name}")
                continue
            seen_names.add(name)
            elf_target = repo_root / "build" / "jana-rtos.elf"
            if elf_target.is_symlink():
                errors.append("Symlink not permitted for kernel ELF: build/jana-rtos.elf")
            elif elf_target.is_file():
                actual_sha = _sha256_file(elf_target)
                if actual_sha != expected_sha:
                    errors.append(f"SHA-256 mismatch on {name}: expected {expected_sha}, got {actual_sha}")
                expected_size = _extract_size_prop(c)
                if expected_size is not None and elf_target.stat().st_size != expected_size:
                    errors.append(f"Size mismatch on {name}: expected {expected_size}, got {elf_target.stat().st_size}")
        else:
            errors.append(f"Unsupported or unverified SBOM component: type={ctype!r}, name={name!r}")

    if checked_files == 0:
        errors.append("No type='file' components verified")

    disk_files, dump_files, symlink_entries = _collect_public_disk_files(repo_root)
    for srel in symlink_entries:
        errors.append(f"Symlink entry not permitted on disk: {srel}")
    for drel in dump_files:
        errors.append(f"Stray dump file on disk: {drel}")
    for urel in sorted(set(disk_files) - seen_names):
        errors.append(f"Unlisted public file on disk not in SBOM: {urel}")

    return len(errors) == 0, errors


def main() -> int:
    parser = argparse.ArgumentParser(description="Generate or verify CycloneDX 1.5 SBOM for JANA RTOS Workstation")
    parser.add_argument("--version", default=DEFAULT_VERSION, help="Release version string")
    parser.add_argument("--out", default=None, help="Output CycloneDX JSON path (defaults to versioned path)")
    parser.add_argument("--verify", metavar="PATH", help="Verify an existing CycloneDX 1.5 SBOM JSON file")
    args = parser.parse_args()

    if args.verify:
        ok, errs = verify_sbom(pathlib.Path(args.verify))
        if ok:
            print(f"[SBOM] VERIFY PASS: {args.verify}")
            return 0
        for e in errs:
            print(f"[SBOM ERROR] {e}", file=sys.stderr)
        return 1

    try:
        version = validate_version(args.version)
        out_path = pathlib.Path(args.out) if args.out else default_out_for_version(version)
        sbom = build_sbom(version=version)
    except ValueError as exc:
        print(f"[SBOM ERROR] {exc}", file=sys.stderr)
        return 1

    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(json.dumps(sbom, indent=2) + "\n", encoding="utf-8")
    print(
        f"[SBOM] CycloneDX {sbom['specVersion']} v{version} | "
        f"components={len(sbom['components'])} | out={out_path}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
