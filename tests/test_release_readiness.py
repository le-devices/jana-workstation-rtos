#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""
JANA RTOS Workstation — Release Readiness, ACRN Pre-Flight & Certification Bundle Tests (Milestone 7).
@req HLR-SYS-001, HLR-SYS-002, HLR-SYS-005, HLR-PWR-002, HLR-SAFE-004, HLR-IDE-002
@llr LLR-BOOT-002, LLR-BOOT-003, LLR-ARCH-003, LLR-IDE-004
"""

from __future__ import annotations

import hashlib
import io
import json
import pathlib
import subprocess
import sys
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

    def test_07_manifest_and_sbom_adversarial_boundary_and_malformed_inputs(self) -> None:
        manifest_script = REPO_ROOT / "scripts" / "build_release_manifest.py"
        sbom_script = REPO_ROOT / "scripts" / "build_sbom.py"
        readme_path = REPO_ROOT / "README.md"
        readme_sha = hashlib.sha256(readme_path.read_bytes()).hexdigest()

        with tempfile.TemporaryDirectory(prefix="jana_adv_pub_") as tmp:
            tmp_p = pathlib.Path(tmp)
            manifest_out = tmp_p / "manifest.json"
            sbom_out = tmp_p / "sbom.cdx.json"

            self.assertEqual(
                subprocess.run(
                    [sys.executable, str(manifest_script), "--out", str(manifest_out)],
                    cwd=str(REPO_ROOT),
                    capture_output=True,
                    text=True,
                    timeout=60,
                ).returncode,
                0,
            )
            self.assertEqual(
                subprocess.run(
                    [sys.executable, str(sbom_script), "--out", str(sbom_out)],
                    cwd=str(REPO_ROOT),
                    capture_output=True,
                    text=True,
                    timeout=60,
                ).returncode,
                0,
            )

            base_manifest = json.loads(manifest_out.read_text(encoding="utf-8"))
            base_sbom = json.loads(sbom_out.read_text(encoding="utf-8"))

            def _verify_fail(script: pathlib.Path, target: pathlib.Path, label: str) -> None:
                res = subprocess.run(
                    [sys.executable, str(script), "--verify", str(target)],
                    cwd=str(REPO_ROOT),
                    capture_output=True,
                    text=True,
                    timeout=60,
                )
                self.assertEqual(res.returncode, 1, msg=f"{label}: expected rc=1, got {res.returncode} ({res.stderr})")
                self.assertNotIn("Traceback", res.stderr, msg=f"{label}: crashed with traceback")

            # 1. Non-canonical ./certification/ bypass (with real disk SHA if certification/ exists)
            cert_lic = CERT_ROOT / "LICENSE-PROPRIETARY.txt"
            cert_sha = hashlib.sha256(cert_lic.read_bytes()).hexdigest() if cert_lic.is_file() else "a" * 64
            cert_size = cert_lic.stat().st_size if cert_lic.is_file() else 10

            m_cert = json.loads(json.dumps(base_manifest))
            m_cert["files"].append(
                {
                    "path": "./certification/LICENSE-PROPRIETARY.txt",
                    "size_bytes": cert_size,
                    "sha256": cert_sha,
                    "license": "Apache-2.0",
                }
            )
            m_cert["file_count"] = len(m_cert["files"])
            p_m_cert = tmp_p / "m_cert_bypass.json"
            p_m_cert.write_text(json.dumps(m_cert), encoding="utf-8")
            _verify_fail(manifest_script, p_m_cert, "manifest ./certification/ bypass")

            s_cert = json.loads(json.dumps(base_sbom))
            s_cert["components"].append(
                {
                    "type": "file",
                    "bom-ref": "file:./certification/LICENSE-PROPRIETARY.txt",
                    "name": "./certification/LICENSE-PROPRIETARY.txt",
                    "version": "1.7.0",
                    "licenses": [{"license": {"id": "Apache-2.0"}}],
                    "hashes": [{"alg": "SHA-256", "content": cert_sha}],
                }
            )
            p_s_cert = tmp_p / "s_cert_bypass.json"
            p_s_cert.write_text(json.dumps(s_cert), encoding="utf-8")
            _verify_fail(sbom_script, p_s_cert, "sbom ./certification/ bypass")

            # 2. Duplicate path via ./README.md in manifest & excluded .git/HEAD
            m_dup = json.loads(json.dumps(base_manifest))
            m_dup["files"].append(
                {
                    "path": "./README.md",
                    "size_bytes": readme_path.stat().st_size,
                    "sha256": readme_sha,
                    "license": "Apache-2.0",
                }
            )
            m_dup["file_count"] = len(m_dup["files"])
            p_m_dup = tmp_p / "m_dup.json"
            p_m_dup.write_text(json.dumps(m_dup), encoding="utf-8")
            _verify_fail(manifest_script, p_m_dup, "manifest duplicate ./README.md")

            # 3. Tampered kernel_elf size_bytes in manifest
            if base_manifest.get("kernel_elf"):
                m_elf = json.loads(json.dumps(base_manifest))
                m_elf["kernel_elf"]["size_bytes"] = 999999999
                p_m_elf = tmp_p / "m_elf_size.json"
                p_m_elf.write_text(json.dumps(m_elf), encoding="utf-8")
                _verify_fail(manifest_script, p_m_elf, "manifest kernel_elf size tamper")

            # 4. Unverified arbitrary firmware component in SBOM
            s_fw = json.loads(json.dumps(base_sbom))
            s_fw["components"].append(
                {
                    "type": "firmware",
                    "bom-ref": "firmware:build/fake.elf",
                    "name": "build/fake.elf",
                    "version": "1.7.0",
                    "licenses": [{"license": {"id": "Apache-2.0"}}],
                    "hashes": [{"alg": "SHA-256", "content": "0" * 64}],
                }
            )
            p_s_fw = tmp_p / "s_fake_fw.json"
            p_s_fw.write_text(json.dumps(s_fw), encoding="utf-8")
            _verify_fail(sbom_script, p_s_fw, "sbom arbitrary firmware component")

            # 5. Malformed JSON array & non-UTF8 must fail cleanly without Traceback
            arr_file = tmp_p / "arr.json"
            arr_file.write_text("[]", encoding="utf-8")
            bin_file = tmp_p / "bin.json"
            bin_file.write_bytes(b"\xff\xfe\x00")
            for target_f, lbl in ((arr_file, "json-array"), (bin_file, "non-utf8")):
                _verify_fail(manifest_script, target_f, f"manifest {lbl}")
                _verify_fail(sbom_script, target_f, f"sbom {lbl}")

            # 6. Unsafe --version traversal rejected cleanly
            for script in (manifest_script, sbom_script):
                bad_ver = subprocess.run(
                    [sys.executable, str(script), "--version", "../../evil"],
                    cwd=str(REPO_ROOT),
                    capture_output=True,
                    text=True,
                    timeout=30,
                )
                self.assertEqual(bad_ver.returncode, 1)
                self.assertNotIn("Traceback", bad_ver.stderr)

    def test_08_certification_bundle_adversarial_tar_and_symlink_hardening(self) -> None:
        gen_script = CERT_ROOT / "scripts" / "generate_evidence_bundle.py"
        if not gen_script.exists():
            self.skipTest("certification/ absent (open-source-only mode)")

        with tempfile.TemporaryDirectory(prefix="jana_adv_cert_") as tmp:
            tmp_p = pathlib.Path(tmp)
            bundle_dir = tmp_p / "jana-certification-evidence-v1.7.0"
            tarball_path = tmp_p / "jana-certification-evidence-v1.7.0.tar.gz"

            proc = subprocess.run(
                [sys.executable, str(gen_script), "--out-dir", str(bundle_dir), "--tarball"],
                cwd=str(REPO_ROOT),
                capture_output=True,
                text=True,
                timeout=90,
            )
            self.assertEqual(proc.returncode, 0, msg=proc.stderr or proc.stdout)

            # Verify deterministic normalized tarball file modes (no 0777 world-writable entries)
            with tarfile.open(tarball_path, mode="r:gz") as tf:
                members = tf.getmembers()
                self.assertGreater(len(members), 10)
                for m in members:
                    expected_mode = 0o755 if m.name.endswith((".py", ".sh")) else 0o644
                    self.assertEqual(m.mode & 0o777, expected_mode, msg=f"Bad mode {oct(m.mode)} on {m.name}")
                    self.assertEqual(m.uid, 0)
                    self.assertEqual(m.gid, 0)
                    self.assertEqual(m.mtime, 0)

            def _verify_fail(target: pathlib.Path, label: str) -> None:
                res = subprocess.run(
                    [sys.executable, str(gen_script), "--verify", str(target)],
                    cwd=str(REPO_ROOT),
                    capture_output=True,
                    text=True,
                    timeout=60,
                )
                self.assertEqual(res.returncode, 1, msg=f"{label}: expected rc=1, got {res.returncode} ({res.stderr})")
                self.assertNotIn("Traceback", res.stderr, msg=f"{label}: crashed with traceback")

            # 1. Duplicate tar member shadowing attack
            dup_tb = tmp_p / "dup.tar.gz"
            with tarfile.open(tarball_path, mode="r:gz") as src, tarfile.open(dup_tb, mode="w:gz") as dst:
                for m in src.getmembers():
                    src_f = src.extractfile(m)
                    payload = src_f.read() if src_f else b""
                    if m.name.endswith("/README.md"):
                        evil = tarfile.TarInfo(m.name)
                        evil_data = b"shadowed evil content\n"
                        evil.size = len(evil_data)
                        dst.addfile(evil, io.BytesIO(evil_data))
                    dst.addfile(m, io.BytesIO(payload))
            _verify_fail(dup_tb, "duplicate tar member shadowing")

            # 2. Malicious tarballs: symlink, hardlink, .. traversal, backslash traversal, empty, multi-root
            sym_tb = tmp_p / "sym.tar.gz"
            with tarfile.open(sym_tb, mode="w:gz") as tf:
                ti = tarfile.TarInfo("bundle/link")
                ti.type = tarfile.SYMTYPE
                ti.linkname = "/etc/passwd"
                tf.addfile(ti)
            _verify_fail(sym_tb, "tar symlink member")

            lnk_tb = tmp_p / "hardlink.tar.gz"
            with tarfile.open(lnk_tb, mode="w:gz") as tf:
                ti = tarfile.TarInfo("bundle/hlink")
                ti.type = tarfile.LNKTYPE
                ti.linkname = "bundle/README.md"
                tf.addfile(ti)
            _verify_fail(lnk_tb, "tar hardlink member")

            trav_tb = tmp_p / "trav.tar.gz"
            with tarfile.open(trav_tb, mode="w:gz") as tf:
                ti = tarfile.TarInfo("../escape.txt")
                ti.size = 4
                tf.addfile(ti, io.BytesIO(b"evil"))
            _verify_fail(trav_tb, "tar .. traversal")

            bs_tb = tmp_p / "backslash.tar.gz"
            with tarfile.open(bs_tb, mode="w:gz") as tf:
                ti = tarfile.TarInfo("bundle/..\\escape.txt")
                ti.size = 4
                tf.addfile(ti, io.BytesIO(b"evil"))
            _verify_fail(bs_tb, "tar backslash path")

            empty_tb = tmp_p / "empty.tar.gz"
            with tarfile.open(empty_tb, mode="w:gz"):
                pass
            _verify_fail(empty_tb, "empty tar.gz")

            multi_tb = tmp_p / "multi.tar.gz"
            with tarfile.open(multi_tb, mode="w:gz") as tf:
                for name in ("rootA/a.txt", "rootB/b.txt"):
                    ti = tarfile.TarInfo(name)
                    ti.size = 1
                    tf.addfile(ti, io.BytesIO(b"x"))
            _verify_fail(multi_tb, "multi-root tar.gz")

            # 3. Broken symlink inside bundle_dir must be rejected
            broken_sym = bundle_dir / "broken_symlink"
            broken_sym.symlink_to("/nonexistent_jana_target_xyz")
            _verify_fail(bundle_dir, "dir broken symlink")
            broken_sym.unlink()

            # 4. Non-UTF8 MANIFEST.sha256 must fail cleanly without Traceback
            bad_utf8_dir = tmp_p / "bad_utf8"
            bad_utf8_dir.mkdir()
            (bad_utf8_dir / "MANIFEST.sha256").write_bytes(b"\xff\xfe\x00invalid")
            _verify_fail(bad_utf8_dir, "non-UTF8 MANIFEST.sha256")

            # 5. Unsafe --version traversal rejected cleanly
            bad_ver = subprocess.run(
                [sys.executable, str(gen_script), "--version", "../../evil"],
                cwd=str(REPO_ROOT),
                capture_output=True,
                text=True,
                timeout=30,
            )
            self.assertEqual(bad_ver.returncode, 1)
            self.assertNotIn("Traceback", bad_ver.stderr)


if __name__ == "__main__":
    unittest.main(verbosity=2)
