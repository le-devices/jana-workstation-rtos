#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""
JANA RTOS Workstation — Milestone 17 Tests: Unlisted-File Rejection, Open-Source-Only Clean Clone & --clean-wp Guards.
@req HLR-SAFE-004, HLR-IDE-002
@llr LLR-IDE-004
"""

from __future__ import annotations

import json
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile
import unittest

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
SCRIPTS_DIR = REPO_ROOT / "scripts"
if str(SCRIPTS_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPTS_DIR))

EXCLUDED_COPY_DIRS = {".git", ".frama-c", "build", "tools", "certification", "__pycache__", "states"}


def _copy_public_tree(src_root: pathlib.Path, dst_root: pathlib.Path) -> None:
    for root, dirs, files in os.walk(src_root):
        dirs[:] = sorted(d for d in dirs if d not in EXCLUDED_COPY_DIRS)
        rel_dir = pathlib.Path(root).relative_to(src_root)
        target_dir = dst_root / rel_dir
        target_dir.mkdir(parents=True, exist_ok=True)
        for fname in sorted(files):
            if fname.endswith(".dump"):
                continue
            shutil.copy2(pathlib.Path(root) / fname, target_dir / fname)


class TestM17OssCloneAndVerify(unittest.TestCase):
    def test_01_manifest_and_sbom_reject_unlisted_public_files_and_dumps(self) -> None:
        with tempfile.TemporaryDirectory(prefix="jana_m17_unlisted_") as tmp:
            tmp_p = pathlib.Path(tmp)
            tmp_repo = tmp_p / "repo"
            out_dir = tmp_p / "out"
            out_dir.mkdir(parents=True, exist_ok=True)
            _copy_public_tree(REPO_ROOT, tmp_repo)

            manifest_out = out_dir / "manifest.json"
            sbom_out = out_dir / "sbom.cdx.json"

            p_m = subprocess.run(
                ["python3", "scripts/build_release_manifest.py", "--version", "1.9.0", "--out", str(manifest_out)],
                cwd=str(tmp_repo),
                text=True,
                capture_output=True,
                timeout=60,
            )
            self.assertEqual(p_m.returncode, 0, msg=p_m.stderr or p_m.stdout)

            p_s = subprocess.run(
                ["python3", "scripts/build_sbom.py", "--version", "1.9.0", "--out", str(sbom_out)],
                cwd=str(tmp_repo),
                text=True,
                capture_output=True,
                timeout=60,
            )
            self.assertEqual(p_s.returncode, 0, msg=p_s.stderr or p_s.stdout)

            # Baseline verify must PASS on clean tree
            self.assertEqual(
                subprocess.run(
                    ["python3", "scripts/build_release_manifest.py", "--verify", str(manifest_out)],
                    cwd=str(tmp_repo),
                    text=True,
                    capture_output=True,
                    timeout=60,
                ).returncode,
                0,
            )
            self.assertEqual(
                subprocess.run(
                    ["python3", "scripts/build_sbom.py", "--verify", str(sbom_out)],
                    cwd=str(tmp_repo),
                    text=True,
                    capture_output=True,
                    timeout=60,
                ).returncode,
                0,
            )

            # Inject an unlisted public file -> BOTH verifiers must fail
            rogue = tmp_repo / "unlisted_rogue_file.c"
            rogue.write_text("/* SPDX-License-Identifier: Apache-2.0 */\nint rogue_fn(void) { return 0; }\n", encoding="utf-8")

            bad_m = subprocess.run(
                ["python3", "scripts/build_release_manifest.py", "--verify", str(manifest_out)],
                cwd=str(tmp_repo),
                text=True,
                capture_output=True,
                timeout=60,
            )
            self.assertNotEqual(bad_m.returncode, 0)
            self.assertIn("Unlisted public file", bad_m.stderr)

            bad_s = subprocess.run(
                ["python3", "scripts/build_sbom.py", "--verify", str(sbom_out)],
                cwd=str(tmp_repo),
                text=True,
                capture_output=True,
                timeout=60,
            )
            self.assertNotEqual(bad_s.returncode, 0)
            self.assertIn("Unlisted public file", bad_s.stderr)

            # Remove rogue file and inject a stray .dump file (root and nested) -> BOTH verifiers must fail
            rogue.unlink()
            for dump_rel in ("stray.c.dump", "sdk/nested_stray.c.dump"):
                stray_dump = tmp_repo / dump_rel
                stray_dump.write_text("<dump/>\n", encoding="utf-8")

                bad_md = subprocess.run(
                    ["python3", "scripts/build_release_manifest.py", "--verify", str(manifest_out)],
                    cwd=str(tmp_repo),
                    text=True,
                    capture_output=True,
                    timeout=60,
                )
                self.assertNotEqual(bad_md.returncode, 0)
                self.assertIn("dump", bad_md.stderr.lower())

                bad_sd = subprocess.run(
                    ["python3", "scripts/build_sbom.py", "--verify", str(sbom_out)],
                    cwd=str(tmp_repo),
                    text=True,
                    capture_output=True,
                    timeout=60,
                )
                self.assertNotEqual(bad_sd.returncode, 0)
                self.assertIn("dump", bad_sd.stderr.lower())
                stray_dump.unlink()

            # Tamper by omitting a legitimate file entry from manifest / SBOM -> BOTH verifiers must fail
            omitted_manifest = out_dir / "manifest_omitted.json"
            mdoc = json.loads(manifest_out.read_text(encoding="utf-8"))
            mdoc["files"] = mdoc["files"][1:]
            mdoc["file_count"] = len(mdoc["files"])
            omitted_manifest.write_text(json.dumps(mdoc, indent=2) + "\n", encoding="utf-8")
            bad_mo = subprocess.run(
                ["python3", "scripts/build_release_manifest.py", "--verify", str(omitted_manifest)],
                cwd=str(tmp_repo),
                text=True,
                capture_output=True,
                timeout=60,
            )
            self.assertNotEqual(bad_mo.returncode, 0)
            self.assertIn("Unlisted public file", bad_mo.stderr)

            omitted_sbom = out_dir / "sbom_omitted.cdx.json"
            sdoc = json.loads(sbom_out.read_text(encoding="utf-8"))
            first_file_idx = next(i for i, c in enumerate(sdoc["components"]) if c.get("type") == "file")
            sdoc["components"].pop(first_file_idx)
            omitted_sbom.write_text(json.dumps(sdoc, indent=2) + "\n", encoding="utf-8")
            bad_so = subprocess.run(
                ["python3", "scripts/build_sbom.py", "--verify", str(omitted_sbom)],
                cwd=str(tmp_repo),
                text=True,
                capture_output=True,
                timeout=60,
            )
            self.assertNotEqual(bad_so.returncode, 0)
            self.assertIn("Unlisted public file", bad_so.stderr)

            # Symlinked file, broken symlink, and symlinked directory on disk -> BOTH verifiers must fail
            for link_name, target_str in (
                ("evil_file_link", "README.md"),
                ("evil_broken_link", "/nonexistent_jana_m17_target"),
                ("evil_dir_link", "docs"),
            ):
                link_path = tmp_repo / link_name
                link_path.symlink_to(target_str)
                try:
                    bad_ms = subprocess.run(
                        ["python3", "scripts/build_release_manifest.py", "--verify", str(manifest_out)],
                        cwd=str(tmp_repo),
                        text=True,
                        capture_output=True,
                        timeout=60,
                    )
                    self.assertNotEqual(bad_ms.returncode, 0, msg=f"Manifest accepted symlink {link_name}")
                    self.assertIn("Symlink entry", bad_ms.stderr)

                    bad_ss = subprocess.run(
                        ["python3", "scripts/build_sbom.py", "--verify", str(sbom_out)],
                        cwd=str(tmp_repo),
                        text=True,
                        capture_output=True,
                        timeout=60,
                    )
                    self.assertNotEqual(bad_ss.returncode, 0, msg=f"SBOM accepted symlink {link_name}")
                    self.assertIn("Symlink entry", bad_ss.stderr)
                finally:
                    link_path.unlink()

    def test_02_open_source_only_clean_clone_end_to_end(self) -> None:
        with tempfile.TemporaryDirectory(prefix="jana_m17_oss_clone_") as tmp:
            tmp_p = pathlib.Path(tmp)
            oss_root = tmp_p / "jana-oss"
            out_dir = tmp_p / "out"
            out_dir.mkdir(parents=True, exist_ok=True)
            _copy_public_tree(REPO_ROOT, oss_root)
            self.assertFalse((oss_root / "certification").exists())

            # 1. Freestanding kernel ELF64 builds cleanly without certification/
            p_kern = subprocess.run(["make", "kernel"], cwd=str(oss_root), text=True, capture_output=True, timeout=120)
            self.assertEqual(p_kern.returncode, 0, msg=p_kern.stderr or p_kern.stdout)
            self.assertTrue((oss_root / "build" / "jana-rtos.elf").is_file())

            # 2. ACRN XML validator & pre-flight deploy check pass without certification/
            p_xml = subprocess.run(
                ["python3", "scripts/validate_acrn_xml.py"],
                cwd=str(oss_root),
                text=True,
                capture_output=True,
                timeout=30,
            )
            self.assertEqual(p_xml.returncode, 0, msg=p_xml.stderr or p_xml.stdout)

            p_pref = subprocess.run(
                ["python3", "scripts/acrn_deploy_check.py", "--json"],
                cwd=str(oss_root),
                text=True,
                capture_output=True,
                timeout=60,
            )
            self.assertEqual(p_pref.returncode, 0, msg=p_pref.stderr or p_pref.stdout)
            self.assertTrue(json.loads(p_pref.stdout)["ok"])

            # 3. Manifest & SBOM build + verify pass without certification/
            manifest_out = out_dir / "oss-manifest.json"
            sbom_out = out_dir / "oss-sbom.cdx.json"
            for cmd in (
                ["python3", "scripts/build_release_manifest.py", "--version", "1.9.0", "--out", str(manifest_out)],
                ["python3", "scripts/build_release_manifest.py", "--verify", str(manifest_out)],
                ["python3", "scripts/build_sbom.py", "--version", "1.9.0", "--out", str(sbom_out)],
                ["python3", "scripts/build_sbom.py", "--verify", str(sbom_out)],
            ):
                p = subprocess.run(cmd, cwd=str(oss_root), text=True, capture_output=True, timeout=60)
                self.assertEqual(p.returncode, 0, msg=f"{cmd} failed:\n{p.stdout}\n{p.stderr}")

            # 4. make sdk-lint and Studio v4 wizard lint pass without certification/ (when cppcheck & clang-tidy exist)
            if shutil.which("cppcheck") and shutil.which("clang-tidy"):
                p_lint = subprocess.run(["make", "sdk-lint"], cwd=str(oss_root), text=True, capture_output=True, timeout=90)
                self.assertEqual(p_lint.returncode, 0, msg=p_lint.stderr or p_lint.stdout)

                p_wiz = subprocess.run(
                    [
                        "python3",
                        "-c",
                        (
                            "from ide import studio_v4; "
                            "out = studio_v4.generate_ring3_app_template("
                            "app_name='oss_app', template='periodic_heartbeat', slot_id=0, run_lint=True); "
                            "res = out['lint']; "
                            "assert out['ok'] and res['ok'] and res['cppcheck_ok'] and res['clang_tidy_ok'] "
                            "and not res['cppcheck_misra_enabled'], out"
                        ),
                    ],
                    cwd=str(oss_root),
                    text=True,
                    capture_output=True,
                    timeout=90,
                )
                self.assertEqual(p_wiz.returncode, 0, msg=p_wiz.stderr or p_wiz.stdout)

            # 5. Public test suites pass & proprietary subtests skip gracefully
            p_tests = subprocess.run(
                [
                    "python3",
                    "-m",
                    "unittest",
                    "tests/test_release_readiness.py",
                    "tests/test_do330_sbom_repro.py",
                    "tests/test_m13_security_and_sdk_lint.py",
                    "-v",
                ],
                cwd=str(oss_root),
                text=True,
                capture_output=True,
                timeout=180,
            )
            self.assertEqual(p_tests.returncode, 0, msg=f"{p_tests.stdout}\n{p_tests.stderr}")

    def test_03_build_and_verify_clean_wp_and_oss_guards(self) -> None:
        src = (REPO_ROOT / "scripts" / "build_and_verify.py").read_text(encoding="utf-8")
        self.assertIn('"--clean-wp"', src)
        self.assertIn('"none" if clean_wp else "update"', src)
        for guard in (
            "if not eva_entry.exists():",
            "if not trace_script.exists():",
            "if not misra_json.exists():",
            "if not cbmc_harness.exists():",
            'if not (CERT_ROOT / "specs" / "tla" / "TspScheduler.tla").exists():',
        ):
            self.assertIn(guard, src, msg=f"Missing OSS-only guard in build_and_verify.py: {guard}")


if __name__ == "__main__":
    unittest.main(verbosity=2)
