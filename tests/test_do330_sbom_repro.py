#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""
JANA RTOS Workstation — DO-330 TQL-5 Tool Qualification, SOI-1..4 Docs, CycloneDX 1.5 SBOM & Dockerfile Tests (M11).
@req HLR-SAFE-004, HLR-IDE-002
@llr LLR-IDE-004
"""

from __future__ import annotations

import json
import pathlib
import subprocess
import tempfile
import unittest

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
CERT_ROOT = REPO_ROOT / "certification"
LEGACY_BRAND = "AE" + "GIS"


class TestDo330SbomRepro(unittest.TestCase):
    def test_01_cyclonedx_15_sbom_generate_verify_and_tamper_detect(self) -> None:
        sbom_script = REPO_ROOT / "scripts" / "build_sbom.py"
        with tempfile.TemporaryDirectory(prefix="jana_sbom_test_") as tmp:
            out_file = pathlib.Path(tmp) / "sbom.cdx.json"
            proc = subprocess.run(
                ["python3", str(sbom_script), "--version", "1.4.0", "--out", str(out_file)],
                cwd=str(REPO_ROOT),
                text=True,
                capture_output=True,
                timeout=60,
            )
            self.assertEqual(proc.returncode, 0, msg=proc.stderr or proc.stdout)
            doc = json.loads(out_file.read_text(encoding="utf-8"))
            self.assertEqual(doc["bomFormat"], "CycloneDX")
            self.assertEqual(doc["specVersion"], "1.5")
            self.assertTrue(doc["serialNumber"].startswith("urn:uuid:"))
            comps = doc["components"]
            self.assertGreater(len(comps), 50)
            self.assertFalse(any(c["name"].startswith("certification/") for c in comps))
            self.assertFalse(any(c["name"].endswith(".dump") for c in comps))
            for c in comps:
                lic_ids = [x["license"]["id"] for x in c["licenses"]]
                self.assertEqual(lic_ids, ["Apache-2.0"], msg=f"bad license on {c['name']}")

            ver = subprocess.run(
                ["python3", str(sbom_script), "--verify", str(out_file)],
                cwd=str(REPO_ROOT),
                text=True,
                capture_output=True,
                timeout=60,
            )
            self.assertEqual(ver.returncode, 0, msg=ver.stderr or ver.stdout)

            # Negative tamper test: flipping one hex character must fail SHA-256 verification
            target_idx = next(i for i, c in enumerate(comps) if c["type"] == "file")
            orig_hash = comps[target_idx]["hashes"][0]["content"]
            flipped = ("0" if orig_hash[0] != "0" else "1") + orig_hash[1:]
            doc["components"][target_idx]["hashes"][0]["content"] = flipped
            out_file.write_text(json.dumps(doc, indent=2) + "\n", encoding="utf-8")

            bad = subprocess.run(
                ["python3", str(sbom_script), "--verify", str(out_file)],
                cwd=str(REPO_ROOT),
                text=True,
                capture_output=True,
                timeout=60,
            )
            self.assertNotEqual(bad.returncode, 0)

    def test_02_reproducible_dockerfile_audit(self) -> None:
        df = (REPO_ROOT / "Dockerfile").read_text(encoding="utf-8")
        required_tokens = [
            "SPDX-License-Identifier: Apache-2.0",
            "FROM ubuntu:24.04",
            "SOURCE_DATE_EPOCH=",
            "TZ=UTC",
            "LC_ALL=C.UTF-8",
            "--sequential",
            "binutils",
            "build-essential",
            "cbmc",
            "clang-tidy",
            "clangd",
            "cppcheck",
            "default-jre-headless",
            "frama-c",
            "gdb",
            "grub-pc-bin",
            "mtools",
            "qemu-system-x86",
            "xorriso",
            "z3",
        ]
        for tok in required_tokens:
            self.assertIn(tok, df, msg=f"Missing token in Dockerfile: {tok}")

    def test_03_do330_tql5_mutation_qualification(self) -> None:
        qual_script = CERT_ROOT / "scripts" / "run_tool_qualification.py"
        if not qual_script.exists():
            self.skipTest("certification/ absent (open-source-only mode)")
        with tempfile.TemporaryDirectory(prefix="jana_tql5_test_") as tmp:
            out_file = pathlib.Path(tmp) / "tql5_report.json"
            proc = subprocess.run(
                ["python3", str(qual_script), "--json", "--out", str(out_file)],
                cwd=str(REPO_ROOT),
                text=True,
                capture_output=True,
                timeout=180,
            )
            self.assertEqual(proc.returncode, 0, msg=proc.stderr or proc.stdout)
            report = json.loads(out_file.read_text(encoding="utf-8"))
            self.assertTrue(report["overall_pass"], msg=json.dumps(report, indent=2))
            self.assertEqual(report["total_cases"], 14)
            self.assertEqual(report["passed_cases"], 14)
            self.assertEqual(report["mutants_total"], 7)
            self.assertEqual(report["mutants_killed"], 7)
            self.assertEqual(report["mutation_kill_rate"], 1.0)

    def test_04_do330_and_soi_docs_present_and_clean(self) -> None:
        docs_dir = CERT_ROOT / "docs"
        if not docs_dir.exists():
            self.skipTest("certification/ absent (open-source-only mode)")
        expected = [
            "09-do330-tqp-tool-qualification-plan.md",
            "10-do330-tas-tool-accomplishment-summary.md",
            "11-soi-audit-checklist.md",
        ]
        combined = ""
        for name in expected:
            fpath = docs_dir / name
            self.assertTrue(fpath.exists(), msg=f"Missing doc: {fpath}")
            text = fpath.read_text(encoding="utf-8")
            self.assertIn("LICENSE-PROPRIETARY.txt", text, msg=f"Missing proprietary notice in {name}")
            self.assertNotIn("SPDX-License-Identifier: Apache-2.0", text, msg=f"Unexpected Apache SPDX in {name}")
            self.assertNotIn(LEGACY_BRAND, text, msg=f"Legacy brand leak in {name}")
            combined += "\n" + text

        for marker in ("TQL-5", "SOI-1", "SOI-2", "SOI-3", "SOI-4"):
            self.assertIn(marker, combined, msg=f"Missing marker {marker} in M11 certification docs")


if __name__ == "__main__":
    unittest.main(verbosity=2)
