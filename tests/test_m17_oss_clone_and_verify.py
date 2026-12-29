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

TOP_LEVEL_EXCLUDED_COPY_DIRS = {".git", ".frama-c", "build", "tools", "certification", "states"}
ANY_DEPTH_EXCLUDED_COPY_DIRS = {"__pycache__"}


def _copy_public_tree(src_root: pathlib.Path, dst_root: pathlib.Path) -> None:
    for root, dirs, files in os.walk(src_root):
        rel_dir = pathlib.Path(root).relative_to(src_root)
        is_root = str(rel_dir) == "."
        dirs[:] = sorted(
            d
            for d in dirs
            if d not in ANY_DEPTH_EXCLUDED_COPY_DIRS and not (is_root and d in TOP_LEVEL_EXCLUDED_COPY_DIRS)
        )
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

            # Nested excluded-dir name bypasses (sdk/build, docs/tools, docs/certification) -> BOTH verifiers must fail
            for nested_rel, content in (
                ("sdk/build/rogue.c", "/* SPDX-License-Identifier: Apache-2.0 */\nint rogue(void) { return 1; }\n"),
                ("docs/tools/rogue.md", "<!-- SPDX-License-Identifier: Apache-2.0 -->\n# Rogue\n"),
                ("docs/certification/secret.md", "PROPRIETARY LEAK\n"),
            ):
                nested_p = tmp_repo / nested_rel
                nested_p.parent.mkdir(parents=True, exist_ok=True)
                nested_p.write_text(content, encoding="utf-8")
                try:
                    bad_mn = subprocess.run(
                        ["python3", "scripts/build_release_manifest.py", "--verify", str(manifest_out)],
                        cwd=str(tmp_repo),
                        text=True,
                        capture_output=True,
                        timeout=60,
                    )
                    self.assertNotEqual(bad_mn.returncode, 0, msg=f"Manifest accepted nested {nested_rel}")
                    self.assertIn("Unlisted public file", bad_mn.stderr)

                    bad_sn = subprocess.run(
                        ["python3", "scripts/build_sbom.py", "--verify", str(sbom_out)],
                        cwd=str(tmp_repo),
                        text=True,
                        capture_output=True,
                        timeout=60,
                    )
                    self.assertNotEqual(bad_sn.returncode, 0, msg=f"SBOM accepted nested {nested_rel}")
                    self.assertIn("Unlisted public file", bad_sn.stderr)

                    if "certification" in nested_rel:
                        bad_mb = subprocess.run(
                            ["python3", "scripts/build_release_manifest.py", "--version", "1.9.0", "--out", str(out_dir / "m_cert.json")],
                            cwd=str(tmp_repo),
                            text=True,
                            capture_output=True,
                            timeout=60,
                        )
                        self.assertNotEqual(bad_mb.returncode, 0, msg="Manifest build accepted nested certification/")
                        bad_sb = subprocess.run(
                            ["python3", "scripts/build_sbom.py", "--version", "1.9.0", "--out", str(out_dir / "s_cert.json")],
                            cwd=str(tmp_repo),
                            text=True,
                            capture_output=True,
                            timeout=60,
                        )
                        self.assertNotEqual(bad_sb.returncode, 0, msg="SBOM build accepted nested certification/")
                finally:
                    nested_p.unlink()
                    nested_p.parent.rmdir()

            # Remove rogue file and inject a stray .dump file (root and nested) -> BOTH build and verify must fail
            rogue.unlink()
            for dump_rel in ("stray.c.dump", "sdk/nested_stray.c.dump"):
                stray_dump = tmp_repo / dump_rel
                stray_dump.write_text("<dump/>\n", encoding="utf-8")

                for cmd_args, label in (
                    (["python3", "scripts/build_release_manifest.py", "--verify", str(manifest_out)], "manifest --verify"),
                    (["python3", "scripts/build_sbom.py", "--verify", str(sbom_out)], "sbom --verify"),
                    (["python3", "scripts/build_release_manifest.py", "--version", "1.9.0", "--out", str(out_dir / "m_dump.json")], "manifest build"),
                    (["python3", "scripts/build_sbom.py", "--version", "1.9.0", "--out", str(out_dir / "s_dump.json")], "sbom build"),
                ):
                    bad_d = subprocess.run(cmd_args, cwd=str(tmp_repo), text=True, capture_output=True, timeout=60)
                    self.assertNotEqual(bad_d.returncode, 0, msg=f"{label} accepted dump {dump_rel}")
                    self.assertNotIn("Traceback", bad_d.stderr)
                    self.assertIn("dump", bad_d.stderr.lower())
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

            # Symlinked file, broken symlink, and symlinked directory on disk -> BOTH build & verify must fail cleanly
            for link_name, target_str in (
                ("evil_file_link", "README.md"),
                ("evil_broken_link", "/nonexistent_jana_m17_target"),
                ("evil_dir_link", "docs"),
            ):
                link_path = tmp_repo / link_name
                link_path.symlink_to(target_str)
                try:
                    for cmd_args, label in (
                        (["python3", "scripts/build_release_manifest.py", "--verify", str(manifest_out)], "manifest --verify"),
                        (["python3", "scripts/build_sbom.py", "--verify", str(sbom_out)], "sbom --verify"),
                        (["python3", "scripts/build_release_manifest.py", "--version", "1.9.0", "--out", str(out_dir / "m_sym.json")], "manifest build"),
                        (["python3", "scripts/build_sbom.py", "--version", "1.9.0", "--out", str(out_dir / "s_sym.json")], "sbom build"),
                    ):
                        bad_s = subprocess.run(cmd_args, cwd=str(tmp_repo), text=True, capture_output=True, timeout=60)
                        self.assertNotEqual(bad_s.returncode, 0, msg=f"{label} accepted symlink {link_name}")
                        self.assertNotIn("Traceback", bad_s.stderr, msg=f"{label} crashed on symlink {link_name}: {bad_s.stderr}")
                        self.assertIn("symlink", bad_s.stderr.lower())
                finally:
                    link_path.unlink()

            # Symlinked build/jana-rtos.elf must also be rejected cleanly in build mode
            elf_link = tmp_repo / "build" / "jana-rtos.elf"
            elf_link.parent.mkdir(parents=True, exist_ok=True)
            elf_link.symlink_to(tmp_repo / "README.md")
            try:
                for cmd_args, label in (
                    (["python3", "scripts/build_release_manifest.py", "--version", "1.9.0", "--out", str(out_dir / "m_elfsym.json")], "manifest build elf symlink"),
                    (["python3", "scripts/build_sbom.py", "--version", "1.9.0", "--out", str(out_dir / "s_elfsym.json")], "sbom build elf symlink"),
                ):
                    bad_e = subprocess.run(cmd_args, cwd=str(tmp_repo), text=True, capture_output=True, timeout=60)
                    self.assertNotEqual(bad_e.returncode, 0, msg=f"{label} accepted symlinked ELF")
                    self.assertNotIn("Traceback", bad_e.stderr)
            finally:
                elf_link.unlink()

    def test_02_open_source_only_clean_clone_end_to_end(self) -> None:
        with tempfile.TemporaryDirectory(prefix="jana_m17_oss_clone_") as tmp:
            tmp_p = pathlib.Path(tmp)
            oss_root = tmp_p / "jana-oss"
            out_dir = tmp_p / "out"
            out_dir.mkdir(parents=True, exist_ok=True)
            _copy_public_tree(REPO_ROOT, oss_root)
            self.assertFalse((oss_root / "certification").exists())

            # 1. Freestanding kernel ELF64 & native Studio helpers build cleanly without certification/
            p_kern = subprocess.run(["make", "kernel", "studio-native"], cwd=str(oss_root), text=True, capture_output=True, timeout=120)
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

            # 4. make sdk-lint, Studio v4 wizard lint, and IDE verification_panel cppcheck pass without certification/
            if shutil.which("cppcheck") and shutil.which("clang-tidy"):
                p_lint = subprocess.run(["make", "sdk-lint"], cwd=str(oss_root), text=True, capture_output=True, timeout=90)
                self.assertEqual(p_lint.returncode, 0, msg=p_lint.stderr or p_lint.stdout)

                p_wiz = subprocess.run(
                    [
                        "python3",
                        "-c",
                        (
                            "from ide import studio_v4, verification_panel; "
                            "out = studio_v4.generate_ring3_app_template("
                            "app_name='oss_app', template='periodic_heartbeat', slot_id=0, run_lint=True); "
                            "res = out['lint']; "
                            "assert out['ok'] and res['ok'] and res['cppcheck_ok'] and res['clang_tidy_ok'] "
                            "and not res['cppcheck_misra_enabled'], out; "
                            "vp = verification_panel.run_cppcheck_panel(); "
                            "assert vp['status'] == 'PASS' and not vp['misra_enabled'] and vp['diagnostics'] == [], vp"
                        ),
                    ],
                    cwd=str(oss_root),
                    text=True,
                    capture_output=True,
                    timeout=120,
                )
                self.assertEqual(p_wiz.returncode, 0, msg=p_wiz.stderr or p_wiz.stdout)

            # 5. All public test suites pass & proprietary subtests skip gracefully
            public_suites = [
                "tests/test_release_readiness.py",
                "tests/test_do330_sbom_repro.py",
                "tests/test_m13_security_and_sdk_lint.py",
                "tests/test_ide_studio.py",
                "tests/test_m14_studio_v4.py",
                "tests/test_m16_ivshmem_bench.py",
                "tests/test_hil_day1_and_wcet.py",
                "tests/test_m18_ci_and_sdk_guide.py",
            ]
            if shutil.which("qemu-system-x86_64") and shutil.which("grub-mkrescue"):
                public_suites.extend(
                    [
                        "tests/test_qemu_e2e.py",
                        "tests/test_sdk_pipeline.py",
                        "tests/test_multislot_isolation_and_gdb.py",
                    ]
                )
            p_tests = subprocess.run(
                ["python3", "-m", "unittest", *public_suites, "-v"],
                cwd=str(oss_root),
                text=True,
                capture_output=True,
                timeout=240,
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
