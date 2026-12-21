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
EXCLUDED_DIRS = {".git", ".frama-c", "build", "tools", "certification", "__pycache__", "states"}
UUID_URN_RE = re.compile(r"^urn:uuid:[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$")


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


def default_out_for_version(version: str) -> pathlib.Path:
    return REPO_ROOT / "build" / "release" / f"jana-workstation-rtos-v{version}-sbom.cdx.json"


def build_sbom(version: str = DEFAULT_VERSION) -> dict[str, Any]:
    git_head = _git_head(REPO_ROOT)
    serial = "urn:uuid:" + str(
        uuid.uuid5(uuid.NAMESPACE_URL, f"https://github.com/le-devices/jana-workstation-rtos/{version}/{git_head}")
    )

    components: list[dict[str, Any]] = []
    for root, dirs, files in os.walk(REPO_ROOT):
        dirs[:] = sorted(d for d in dirs if d not in EXCLUDED_DIRS)
        root_p = pathlib.Path(root)
        for fname in sorted(files):
            if fname.endswith(".dump"):
                continue
            fpath = root_p / fname
            rel = str(fpath.relative_to(REPO_ROOT)).replace("\\", "/")
            if rel.startswith("certification/"):
                continue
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

    elf_path = REPO_ROOT / "build" / "jana-rtos.elf"
    if elf_path.exists():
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


def verify_sbom(sbom_path: pathlib.Path) -> tuple[bool, list[str]]:
    errors: list[str] = []
    if not sbom_path.exists():
        return False, [f"SBOM file not found: {sbom_path}"]

    try:
        doc = json.loads(sbom_path.read_text(encoding="utf-8"))
    except json.JSONDecodeError as exc:
        return False, [f"Invalid JSON in SBOM: {exc}"]

    if doc.get("bomFormat") != "CycloneDX":
        errors.append(f"Invalid bomFormat: {doc.get('bomFormat')!r}")
    if doc.get("specVersion") != "1.5":
        errors.append(f"Invalid specVersion: {doc.get('specVersion')!r}")
    serial = str(doc.get("serialNumber") or "")
    if not UUID_URN_RE.match(serial):
        errors.append(f"Invalid serialNumber: {serial!r}")
    if not isinstance(doc.get("metadata", {}).get("component"), dict):
        errors.append("Missing metadata.component")

    comps = doc.get("components")
    if not isinstance(comps, list) or len(comps) == 0:
        errors.append("components list must be non-empty")
        return False, errors

    checked_files = 0
    for c in comps:
        name = str(c.get("name") or "")
        ctype = str(c.get("type") or "")
        if name.startswith("certification/"):
            errors.append(f"Proprietary certification path leaked in SBOM: {name}")
        if name.endswith(".dump"):
            errors.append(f"Stray dump file listed in SBOM: {name}")

        lic_ids = [
            entry.get("license", {}).get("id")
            for entry in (c.get("licenses") or [])
            if isinstance(entry, dict)
        ]
        if lic_ids != ["Apache-2.0"]:
            errors.append(f"Unexpected license on {name}: {lic_ids}")

        hashes = c.get("hashes") or []
        if not hashes or hashes[0].get("alg") != "SHA-256":
            errors.append(f"Missing SHA-256 hash on {name}")
            continue
        expected_sha = str(hashes[0].get("content") or "")

        if ctype == "file":
            if not name or name.startswith("/") or ".." in pathlib.PurePosixPath(name).parts:
                errors.append(f"Invalid file path in SBOM: {name!r}")
                continue
            target = (REPO_ROOT / name).resolve()
            try:
                target.relative_to(REPO_ROOT.resolve())
            except ValueError:
                errors.append(f"Path escapes repository root: {name}")
                continue
            if not target.is_file():
                errors.append(f"File missing on disk: {name}")
                continue
            actual_sha = _sha256_file(target)
            if actual_sha != expected_sha:
                errors.append(f"SHA-256 mismatch on {name}: expected {expected_sha}, got {actual_sha}")
            checked_files += 1
        elif ctype == "firmware" and name == "build/jana-rtos.elf":
            elf_target = REPO_ROOT / "build" / "jana-rtos.elf"
            if elf_target.is_file():
                actual_sha = _sha256_file(elf_target)
                if actual_sha != expected_sha:
                    errors.append(f"SHA-256 mismatch on {name}: expected {expected_sha}, got {actual_sha}")

    if checked_files == 0:
        errors.append("No type='file' components verified")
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

    sbom = build_sbom(version=args.version)
    out_path = pathlib.Path(args.out) if args.out else default_out_for_version(args.version)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(json.dumps(sbom, indent=2) + "\n", encoding="utf-8")
    print(
        f"[SBOM] CycloneDX {sbom['specVersion']} v{args.version} | "
        f"components={len(sbom['components'])} | out={out_path}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
