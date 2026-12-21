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
import tarfile
import tempfile
import unittest

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
CERT_ROOT = REPO_ROOT / "certification"
LEGACY_BRAND = "AE" + "GIS"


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

    def test_05_v170_manifest_and_sbom_verify_and_tamper_detect(self) -> None:
        with tempfile.TemporaryDirectory(prefix="jana_v170_pub_") as tmp:
            tmp_p = pathlib.Path(tmp)
            manifest_out = tmp_p / "jana-workstation-rtos-v1.7.0-manifest.json"
            proc_m = subprocess.run(
                ["python3", str(REPO_ROOT / "scripts" / "build_release_manifest.py"), "--out", str(manifest_out)],
                cwd=str(REPO_ROOT),
                text=True,
                capture_output=True,
                timeout=60,
            )
            self.assertEqual(proc_m.returncode, 0, msg=proc_m.stderr or proc_m.stdout)
            mdoc = json.loads(manifest_out.read_text(encoding="utf-8"))
            self.assertEqual(mdoc["version"], "1.7.0")
            self.assertTrue(mdoc["boundary_clean"])

            ver_m = subprocess.run(
                ["python3", str(REPO_ROOT / "scripts" / "build_release_manifest.py"), "--verify", str(manifest_out)],
                cwd=str(REPO_ROOT),
                text=True,
                capture_output=True,
                timeout=60,
            )
            self.assertEqual(ver_m.returncode, 0, msg=ver_m.stderr or ver_m.stdout)

            # Negative tamper test on manifest SHA-256
            orig_sha = mdoc["files"][0]["sha256"]
            mdoc["files"][0]["sha256"] = ("0" if orig_sha[0] != "0" else "1") + orig_sha[1:]
            manifest_out.write_text(json.dumps(mdoc, indent=2) + "\n", encoding="utf-8")
            bad_m = subprocess.run(
                ["python3", str(REPO_ROOT / "scripts" / "build_release_manifest.py"), "--verify", str(manifest_out)],
                cwd=str(REPO_ROOT),
                text=True,
                capture_output=True,
                timeout=60,
            )
            self.assertNotEqual(bad_m.returncode, 0)

            # CycloneDX 1.5 SBOM default version 1.7.0 + --verify
            sbom_out = tmp_p / "jana-workstation-rtos-v1.7.0-sbom.cdx.json"
            proc_s = subprocess.run(
                ["python3", str(REPO_ROOT / "scripts" / "build_sbom.py"), "--out", str(sbom_out)],
                cwd=str(REPO_ROOT),
                text=True,
                capture_output=True,
                timeout=60,
            )
            self.assertEqual(proc_s.returncode, 0, msg=proc_s.stderr or proc_s.stdout)
            sdoc = json.loads(sbom_out.read_text(encoding="utf-8"))
            self.assertEqual(sdoc["metadata"]["component"]["version"], "1.7.0")
            ver_s = subprocess.run(
                ["python3", str(REPO_ROOT / "scripts" / "build_sbom.py"), "--verify", str(sbom_out)],
                cwd=str(REPO_ROOT),
                text=True,
                capture_output=True,
                timeout=60,
            )
            self.assertEqual(ver_s.returncode, 0, msg=ver_s.stderr or ver_s.stdout)

    def test_06_v170_certification_tarball_unlisted_tamper_and_sas_audit(self) -> None:
        gen_script = CERT_ROOT / "scripts" / "generate_evidence_bundle.py"
        if not gen_script.exists():
            self.skipTest("certification/ absent (open-source-only mode)")
        with tempfile.TemporaryDirectory(prefix="jana_v170_cert_") as tmp:
            bundle_dir = pathlib.Path(tmp) / "jana-certification-evidence-v1.7.0"
            tarball_path = pathlib.Path(tmp) / "jana-certification-evidence-v1.7.0.tar.gz"
            proc = subprocess.run(
                ["python3", str(gen_script), "--out-dir", str(bundle_dir), "--tarball"],
                cwd=str(REPO_ROOT),
                text=True,
                capture_output=True,
                timeout=90,
            )
            self.assertEqual(proc.returncode, 0, msg=proc.stderr or proc.stdout)
            self.assertTrue(tarball_path.is_file())
            summary = json.loads((bundle_dir / "evidence_summary.json").read_text(encoding="utf-8"))
            self.assertEqual(summary["version"], "1.7.0")

            # Verify tarball directly via --verify
            ver_tb = subprocess.run(
                ["python3", str(gen_script), "--verify", str(tarball_path)],
                cwd=str(REPO_ROOT),
                text=True,
                capture_output=True,
                timeout=60,
            )
            self.assertEqual(ver_tb.returncode, 0, msg=ver_tb.stderr or ver_tb.stdout)

            # Negative test 1: injecting an unlisted file into bundle_dir must fail verification
            injected = bundle_dir / "injected_unlisted.txt"
            injected.write_text("tamper\n", encoding="utf-8")
            bad_inj = subprocess.run(
                ["python3", str(gen_script), "--verify", str(bundle_dir)],
                cwd=str(REPO_ROOT),
                text=True,
                capture_output=True,
                timeout=30,
            )
            self.assertNotEqual(bad_inj.returncode, 0)
            injected.unlink()

            # Negative test 2: tampering a file inside a repacked tarball must fail --verify
            bad_tb = pathlib.Path(tmp) / "tampered.tar.gz"
            readme_copy = bundle_dir / "README.md"
            readme_copy.write_text(readme_copy.read_text(encoding="utf-8") + "\ntamper\n", encoding="utf-8")
            with tarfile.open(bad_tb, mode="w:gz") as tf:
                tf.add(bundle_dir, arcname=bundle_dir.name)
            bad_tb_ver = subprocess.run(
                ["python3", str(gen_script), "--verify", str(bad_tb)],
                cwd=str(REPO_ROOT),
                text=True,
                capture_output=True,
                timeout=30,
            )
            self.assertNotEqual(bad_tb_ver.returncode, 0)

        # SAS v1.7.0 audit (strict proprietary boundary, zero legacy brand leaks)
        sas_path = CERT_ROOT / "docs" / "08-sas-accomplishment-summary.md"
        sas_text = sas_path.read_text(encoding="utf-8")
        self.assertIn("v1.7.0", sas_text)
        self.assertIn("LICENSE-PROPRIETARY.txt", sas_text)
        self.assertNotIn("SPDX-License-Identifier: Apache-2.0", sas_text)
        self.assertNotIn(LEGACY_BRAND, sas_text)
        for stage_marker in ("[1/6]", "[6g/6]", "[6k/6]", "[6l/6]", "[6m/6]", "[6n/6]"):
            self.assertIn(stage_marker, sas_text, msg=f"Missing stage {stage_marker} in SAS")


if __name__ == "__main__":
    unittest.main(verbosity=2)
