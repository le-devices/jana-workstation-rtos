#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""
JANA RTOS Workstation — Release Readiness, ACRN Pre-Flight & Certification Bundle Tests (Milestone 7).
@req HLR-SYS-001, HLR-SYS-002, HLR-SYS-005, HLR-PWR-002, HLR-SAFE-004, HLR-IDE-002
@llr LLR-BOOT-002, LLR-BOOT-003, LLR-ARCH-003, LLR-IDE-004
"""

from __future__ import annotations

import json
import pathlib
import subprocess
import tempfile
import unittest

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
CERT_ROOT = REPO_ROOT / "certification"


class TestReleaseReadiness(unittest.TestCase):
    def test_01_acrn_deploy_preflight_check(self) -> None:
        proc = subprocess.run(
            ["python3", str(REPO_ROOT / "scripts" / "acrn_deploy_check.py"), "--json", "--hardware-probe"],
            cwd=str(REPO_ROOT),
            text=True,
            capture_output=True,
            timeout=90,
        )
        self.assertEqual(proc.returncode, 0, msg=proc.stderr or proc.stdout)
        data = json.loads(proc.stdout)
        self.assertTrue(data["ok"])
        elf = data["elf"]
        self.assertTrue(elf["multiboot1"])
        self.assertTrue(elf["multiboot2"])
        self.assertTrue(elf["pvh_note"])
        self.assertTrue(elf["wx_valid"])
        self.assertEqual(elf["undefined_symbols"], 0)
        self.assertEqual(elf["simd_instructions"], 0)
        self.assertTrue(data["acrn"]["reference_valid"])
        self.assertTrue(data["acrn"]["vtd_optional_valid"])
        self.assertIn("hardware_probe", data)

    def test_02_public_release_manifest_boundary(self) -> None:
        with tempfile.TemporaryDirectory(prefix="jana_rel_manifest_") as tmp:
            out_file = pathlib.Path(tmp) / "manifest.json"
            proc = subprocess.run(
                ["python3", str(REPO_ROOT / "scripts" / "build_release_manifest.py"), "--out", str(out_file)],
                cwd=str(REPO_ROOT),
                text=True,
                capture_output=True,
                timeout=60,
            )
            self.assertEqual(proc.returncode, 0, msg=proc.stderr or proc.stdout)
            manifest = json.loads(out_file.read_text(encoding="utf-8"))
            self.assertTrue(manifest["boundary_clean"])
            self.assertEqual(manifest["license"], "Apache-2.0")
            self.assertGreater(manifest["file_count"], 50)
            self.assertFalse(any(f["path"].startswith("certification/") for f in manifest["files"]))
            self.assertEqual(manifest["checks"]["missing_spdx"], [])
            self.assertEqual(manifest["checks"]["brand_leaks"], [])
            self.assertEqual(manifest["checks"]["dump_files"], [])

    def test_03_traceability_100_percent_53_hlrs(self) -> None:
        trace_script = CERT_ROOT / "scripts" / "check_traceability.py"
        if not trace_script.exists():
            self.skipTest("certification/ absent (open-source-only mode)")
        proc = subprocess.run(
            ["python3", str(trace_script)],
            cwd=str(REPO_ROOT),
            text=True,
            capture_output=True,
            timeout=30,
        )
        self.assertEqual(proc.returncode, 0, msg=proc.stderr or proc.stdout)
        self.assertIn("HLRs totais: 53 (Implementados (M1..M7): 53)", proc.stdout)
        self.assertIn("0 erros", proc.stdout)

    def test_04_certification_evidence_bundle_and_sha256_verify(self) -> None:
        gen_script = CERT_ROOT / "scripts" / "generate_evidence_bundle.py"
        if not gen_script.exists():
            self.skipTest("certification/ absent (open-source-only mode)")
        with tempfile.TemporaryDirectory(prefix="jana_cert_bundle_") as tmp:
            bundle_dir = pathlib.Path(tmp) / "bundle"
            proc = subprocess.run(
                ["python3", str(gen_script), "--out-dir", str(bundle_dir)],
                cwd=str(REPO_ROOT),
                text=True,
                capture_output=True,
                timeout=90,
            )
            self.assertEqual(proc.returncode, 0, msg=proc.stderr or proc.stdout)
            self.assertTrue((bundle_dir / "docs" / "08-sas-accomplishment-summary.md").exists())
            self.assertTrue((bundle_dir / "MANIFEST.sha256").exists())
            self.assertTrue((bundle_dir / "evidence_summary.json").exists())

            ver = subprocess.run(
                ["python3", str(gen_script), "--verify", str(bundle_dir)],
                cwd=str(REPO_ROOT),
                text=True,
                capture_output=True,
                timeout=30,
            )
            self.assertEqual(ver.returncode, 0, msg=ver.stderr or ver.stdout)

            # Negative tamper test: modifying one byte must break SHA-256 verification
            readme_copy = bundle_dir / "README.md"
            readme_copy.write_text(readme_copy.read_text(encoding="utf-8") + "\ntamper\n", encoding="utf-8")
            bad_ver = subprocess.run(
                ["python3", str(gen_script), "--verify", str(bundle_dir)],
                cwd=str(REPO_ROOT),
                text=True,
                capture_output=True,
                timeout=30,
            )
            self.assertNotEqual(bad_ver.returncode, 0)


if __name__ == "__main__":
    unittest.main(verbosity=2)
