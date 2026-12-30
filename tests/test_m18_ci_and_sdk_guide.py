#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""
JANA RTOS Workstation — Milestone 18 Tests: GitHub Actions Open-Source CI Workflow & Ring 3 SDK Developer Guide.
@req HLR-POSIX-001, HLR-SHELL-005, HLR-IDE-002, HLR-IDE-004, HLR-SAFE-004
@llr LLR-SLOT-001, LLR-IDE-004, LLR-IDE-007
"""

from __future__ import annotations

import json
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

try:
    import yaml  # type: ignore[import-untyped]
except ImportError:  # pragma: no cover
    yaml = None

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
SCRIPTS_DIR = REPO_ROOT / "scripts"
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))
if str(SCRIPTS_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPTS_DIR))

import jana_app_build  # noqa: E402
from ide import studio_v4  # noqa: E402

CI_WORKFLOW = REPO_ROOT / ".github" / "workflows" / "ci.yml"
SDK_GUIDE = REPO_ROOT / "docs" / "SDK_DEVELOPER_GUIDE.md"
MAKEFILE_PATH = REPO_ROOT / "Makefile"
IDE_SERVER_PATH = REPO_ROOT / "ide" / "server.py"
SDK_HEADER_PATH = REPO_ROOT / "sdk" / "include" / "jana_sdk.h"
LEGACY_BRAND = "AE" + "GIS"


def _parse_makefile_targets(makefile_text: str) -> set[str]:
    targets: set[str] = set()
    for line in makefile_text.splitlines():
        if line.startswith("\t") or line.lstrip().startswith("#"):
            continue
        m = re.match(r"^([A-Za-z0-9_.-]+)\s*:(?!=)", line)
        if m:
            targets.add(m.group(1))
    return targets


def _extract_make_invocations(text: str) -> set[str]:
    found: set[str] = set()
    # Join backslash-continued shell lines first so multi-line apt-get install lists stay single commands
    logical_lines: list[str] = []
    buf = ""
    for raw_line in text.splitlines():
        line = raw_line.rstrip()
        if line.endswith("\\"):
            buf += line[:-1] + " "
        else:
            logical_lines.append(buf + line)
            buf = ""
    if buf:
        logical_lines.append(buf)

    opts_with_arg = {"-C", "-f", "-I", "-j", "-l", "-o", "-W"}
    for line in logical_lines:
        stripped = line.strip()
        if not stripped or stripped.startswith("#"):
            continue
        if stripped.startswith("run:"):
            stripped = stripped[4:].strip()
        # Split into shell command segments separated by &&, ||, ;, or |
        for seg in re.split(r"\s*(?:&&|\|\||;|\|)\s*", stripped):
            seg = seg.split("#", 1)[0].strip()
            if not seg:
                continue
            tokens = seg.split()
            # Skip leading KEY=VAL env assignments
            idx = 0
            while idx < len(tokens) and "=" in tokens[idx] and not tokens[idx].startswith("-"):
                idx += 1
            if idx >= len(tokens) or tokens[idx] != "make":
                continue
            idx += 1
            while idx < len(tokens):
                tok = tokens[idx]
                if tok in opts_with_arg:
                    idx += 2
                    continue
                if tok.startswith("-") or "=" in tok:
                    idx += 1
                    continue
                found.add(tok)
                idx += 1
    return found


class TestM18CiAndSdkGuide(unittest.TestCase):
    def test_01_ci_workflow_yaml_structure_security_and_coverage(self) -> None:
        self.assertTrue(CI_WORKFLOW.is_file(), msg=f"Missing CI workflow: {CI_WORKFLOW}")
        raw = CI_WORKFLOW.read_text(encoding="utf-8")

        self.assertIn("SPDX-License-Identifier: Apache-2.0", raw)
        self.assertNotIn(LEGACY_BRAND, raw)
        self.assertNotIn("\t", raw, msg="YAML workflow must not contain tab characters")

        # Must strictly target open-source mode (zero proprietary certification secrets/scripts)
        for forbidden in (
            "secrets.",
            "certification/scripts",
            "certification/docs",
            "certification/verification",
            "evidence-bundle",
            "tql5-qual",
            "make misra",
        ):
            self.assertNotIn(forbidden, raw, msg=f"Open-source CI must not reference {forbidden!r}")

        self.assertIsNotNone(yaml, msg="PyYAML is required to validate .github/workflows/ci.yml")
        doc = yaml.safe_load(raw)
        self.assertIsInstance(doc, dict)

        # YAML 1.1 parses bare 'on' as boolean True
        triggers = doc.get("on") if "on" in doc else doc.get(True)
        self.assertIsInstance(triggers, dict, msg="Workflow must define trigger mapping under 'on:'")
        self.assertIn("push", triggers)
        self.assertIn("pull_request", triggers)
        self.assertIn("workflow_dispatch", triggers)
        self.assertIn("main", triggers["push"].get("branches", []))
        self.assertIn("main", triggers["pull_request"].get("branches", []))

        # Least-privilege permissions & concurrency
        self.assertEqual(doc.get("permissions"), {"contents": "read"})
        conc = doc.get("concurrency")
        self.assertIsInstance(conc, dict)
        self.assertTrue(conc.get("cancel-in-progress"))

        jobs = doc.get("jobs")
        self.assertIsInstance(jobs, dict)
        self.assertGreaterEqual(len(jobs), 2)

        all_run_cmds: list[str] = []
        for job_id, job in jobs.items():
            self.assertIsInstance(job, dict, msg=f"Job {job_id} must be a mapping")
            self.assertEqual(job.get("runs-on"), "ubuntu-24.04", msg=f"Job {job_id} must target ubuntu-24.04")
            timeout = job.get("timeout-minutes")
            self.assertIsInstance(timeout, int, msg=f"Job {job_id} must set integer timeout-minutes")
            self.assertGreaterEqual(timeout, 5)
            self.assertLessEqual(timeout, 60)

            steps = job.get("steps")
            self.assertIsInstance(steps, list)
            self.assertGreater(len(steps), 3)
            has_checkout = False
            for step in steps:
                self.assertIsInstance(step, dict)
                uses = step.get("uses")
                if isinstance(uses, str):
                    self.assertNotRegex(uses, r"@(main|master)$", msg=f"Unpinned action ref: {uses}")
                    if uses.startswith("actions/checkout@v"):
                        has_checkout = True
                run_cmd = step.get("run")
                if isinstance(run_cmd, str):
                    self.assertNotIn("${{ github.event.", run_cmd, msg="Potential shell injection via github.event.*")
                    all_run_cmds.append(run_cmd)
            self.assertTrue(has_checkout, msg=f"Job {job_id} must checkout repository")

        combined_runs = "\n".join(all_run_cmds)
        required_ci_markers = [
            "test ! -d certification",
            "update-alternatives --set gcc /usr/bin/gcc-14",
            "finally:",
            "make kernel",
            "stage_host_tests",
            "make clang-tidy",
            "make cppcheck-oss",
            "make sdk-build",
            "make sdk-lint",
            "scripts/validate_acrn_xml.py",
            "scripts/acrn_deploy_check.py",
            "make release-check",
            "make sbom",
            "make m11-test",
            "make qemu",
            "make e2e-qemu",
            "make sdk-test",
            "make isolation-test",
            "make m12-test",
            "make m13-test",
            "make studio-test",
            "make m14-test",
            "make m16-test",
            "make m18-test",
            "*.dump",
        ]
        for marker in required_ci_markers:
            self.assertIn(marker, combined_runs, msg=f"CI workflow missing required check: {marker}")

        # Verify _extract_make_invocations handles chained commands, flags and line continuations accurately
        self.assertEqual(_extract_make_invocations("foo && make kernel && echo done"), {"kernel"})
        self.assertEqual(_extract_make_invocations("make -j 4 RELEASE_VERSION=1.10.0 release-check sbom"), {"release-check", "sbom"})
        self.assertEqual(_extract_make_invocations("sudo apt-get install -y \\\n  make \\\n  gcc-14"), set())

        # Every make target and script referenced in ci.yml must actually exist
        mk_src = MAKEFILE_PATH.read_text(encoding="utf-8")
        mk_targets = _parse_makefile_targets(mk_src)
        ci_make_targets = _extract_make_invocations(combined_runs)
        self.assertGreater(len(ci_make_targets), 10)
        for tgt in sorted(ci_make_targets):
            self.assertIn(tgt, mk_targets, msg=f"CI references nonexistent Makefile target: {tgt}")

        # Ubuntu 24.04 cppcheck 2.13.0 lacks staticFunction (added in 2.17) and flags inline misra-c2012-*
        # suppressions without --addon=misra.json: OSS-only branches must suppress unmatchedSuppression
        self.assertIn("--suppress=unmatchedSuppression", mk_src)
        self.assertIn(
            'EXTRA="--suppress=missingIncludeSystem --suppress=unusedFunction --suppress=unmatchedSuppression"',
            mk_src,
            msg="Makefile sdk-lint OSS-only branch must suppress unmatchedSuppression for cppcheck 2.13.0",
        )
        m13_src = (REPO_ROOT / "tests" / "test_m13_security_and_sdk_lint.py").read_text(encoding="utf-8")
        self.assertIn(
            '"--suppress=unmatchedSuppression"',
            m13_src,
            msg="test_m13_security_and_sdk_lint.py OSS-only branch must suppress unmatchedSuppression",
        )
        s4_src = (REPO_ROOT / "ide" / "studio_v4.py").read_text(encoding="utf-8")
        self.assertIn(
            '"--suppress=unmatchedSuppression"',
            s4_src,
            msg="ide/studio_v4.py OSS-only branch must suppress unmatchedSuppression",
        )

        for script_rel in sorted(set(re.findall(r"scripts/[A-Za-z0-9_.-]+\.py", combined_runs))):
            self.assertTrue((REPO_ROOT / script_rel).is_file(), msg=f"CI references missing script: {script_rel}")

        # Every dotted unittest target referenced in ci.yml must actually load
        unittest_targets = sorted(set(re.findall(r"\btests\.test_[A-Za-z0-9_.]+\b", combined_runs)))
        self.assertGreaterEqual(len(unittest_targets), 2)
        loader = unittest.defaultTestLoader
        for ut_name in unittest_targets:
            suite = loader.loadTestsFromName(ut_name)
            self.assertGreater(suite.countTestCases(), 0, msg=f"CI unittest target resolved to 0 tests: {ut_name}")

        # Verify stage [6q/6] is registered in master pipeline
        bav_src = (REPO_ROOT / "scripts" / "build_and_verify.py").read_text(encoding="utf-8")
        self.assertIn("[6q/6]", bav_src)
        self.assertIn("tests/test_m18_ci_and_sdk_guide.py", bav_src)

    def test_02_ci_executable_oss_steps_and_manifest_sbom_compatibility(self) -> None:
        # 1. ACRN XML + deploy pre-flight check (same commands as CI)
        p_xml = subprocess.run(
            ["python3", "scripts/validate_acrn_xml.py"],
            cwd=str(REPO_ROOT),
            text=True,
            capture_output=True,
            timeout=30,
        )
        self.assertEqual(p_xml.returncode, 0, msg=p_xml.stderr or p_xml.stdout)

        p_pref = subprocess.run(
            ["python3", "scripts/acrn_deploy_check.py", "--json"],
            cwd=str(REPO_ROOT),
            text=True,
            capture_output=True,
            timeout=60,
        )
        self.assertEqual(p_pref.returncode, 0, msg=p_pref.stderr or p_pref.stdout)
        self.assertTrue(json.loads(p_pref.stdout)["ok"])

        # 2. cppcheck-oss & clang-tidy targets pass cleanly with zero .dump leaks
        if shutil.which("cppcheck"):
            p_cpp = subprocess.run(
                ["make", "cppcheck-oss"],
                cwd=str(REPO_ROOT),
                text=True,
                capture_output=True,
                timeout=120,
            )
            self.assertEqual(p_cpp.returncode, 0, msg=p_cpp.stderr or p_cpp.stdout)

        if shutil.which("clang-tidy"):
            p_ct = subprocess.run(
                ["make", "clang-tidy"],
                cwd=str(REPO_ROOT),
                text=True,
                capture_output=True,
                timeout=120,
            )
            self.assertEqual(p_ct.returncode, 0, msg=p_ct.stderr or p_ct.stdout)

        # 3. Manifest & CycloneDX 1.5 SBOM include new M18 public files and pass --verify
        with tempfile.TemporaryDirectory(prefix="jana_m18_rel_") as tmp:
            tmp_p = pathlib.Path(tmp)
            m_out = tmp_p / "manifest.json"
            s_out = tmp_p / "sbom.cdx.json"

            for cmd in (
                ["python3", "scripts/build_release_manifest.py", "--version", "1.10.0", "--out", str(m_out)],
                ["python3", "scripts/build_release_manifest.py", "--verify", str(m_out)],
                ["python3", "scripts/build_sbom.py", "--version", "1.10.0", "--out", str(s_out)],
                ["python3", "scripts/build_sbom.py", "--verify", str(s_out)],
            ):
                proc = subprocess.run(cmd, cwd=str(REPO_ROOT), text=True, capture_output=True, timeout=60)
                self.assertEqual(proc.returncode, 0, msg=f"{cmd} failed:\n{proc.stdout}\n{proc.stderr}")

            mdoc = json.loads(m_out.read_text(encoding="utf-8"))
            mpaths = {entry["path"] for entry in mdoc["files"]}
            self.assertIn(".github/workflows/ci.yml", mpaths)
            self.assertIn("docs/SDK_DEVELOPER_GUIDE.md", mpaths)
            self.assertIn("tests/test_m18_ci_and_sdk_guide.py", mpaths)

            sdoc = json.loads(s_out.read_text(encoding="utf-8"))
            snames = {comp["name"] for comp in sdoc["components"] if comp.get("type") == "file"}
            self.assertIn(".github/workflows/ci.yml", snames)
            self.assertIn("docs/SDK_DEVELOPER_GUIDE.md", snames)
            self.assertIn("tests/test_m18_ci_and_sdk_guide.py", snames)

        dumps = [p for p in REPO_ROOT.rglob("*.dump") if ".git" not in p.parts]
        self.assertEqual(dumps, [], msg=f"Unexpected .dump files found: {dumps}")

    def test_03_sdk_developer_guide_links_commands_endpoints_and_content(self) -> None:
        self.assertTrue(SDK_GUIDE.is_file(), msg=f"Missing SDK Developer Guide: {SDK_GUIDE}")
        text = SDK_GUIDE.read_text(encoding="utf-8")

        self.assertIn("SPDX-License-Identifier: Apache-2.0", text)
        self.assertIn("JANA RTOS Workstation", text)
        self.assertNotIn(LEGACY_BRAND, text)

        # Required technical coverage across the full Ring 3 SDK lifecycle
        required_topics = [
            "libjana-posix.a",
            "scripts/jana_app_build.py",
            "sdk/include/jana_sdk.h",
            "sdk/jana_slot.ld.in",
            "make sdk-lint",
            "clang-tidy",
            "cppcheck",
            "New Ring 3 App",
            "JANA Studio v4",
            "QEMU",
            "build/jana-rtos-live.elf",
            "target remote",
            "wcet_jitter_bench",
            "jana_linux_peer",
            "--mode bench",
            "--uio-map",
            "CLOCK_MONOTONIC_RAW",
            "scripts/hil_cast32a_stress.py",
            ".github/workflows/ci.yml",
        ]
        for topic in required_topics:
            self.assertIn(topic, text, msg=f"SDK Developer Guide missing required topic: {topic}")

        # Verify all 6 Ring 3 syscall macros match sdk/include/jana_sdk.h
        sdk_hdr = SDK_HEADER_PATH.read_text(encoding="utf-8")
        for macro in re.findall(r"#define\s+(JANA_SYS_[A-Z0-9_]+)\s+\d+", sdk_hdr):
            self.assertIn(macro, text, msg=f"SDK Developer Guide missing syscall constant {macro}")

        # Verify every relative Markdown link resolves to a real file or directory
        links = re.findall(r"\[[^\]]+\]\(([^)]+)\)", text)
        self.assertGreater(len(links), 8)
        for link in links:
            if link.startswith(("http://", "https://", "#")):
                continue
            clean = link.split("#", 1)[0]
            target = (SDK_GUIDE.parent / clean).resolve()
            self.assertTrue(target.exists(), msg=f"Broken relative link in SDK guide: {link} -> {target}")

        # Verify every `make <target>` in code blocks exists in Makefile
        mk_targets = _parse_makefile_targets(MAKEFILE_PATH.read_text(encoding="utf-8"))
        code_blocks = re.findall(r"```(?:bash|sh)\n(.*?)```", text, flags=re.DOTALL)
        self.assertGreater(len(code_blocks), 4)
        guide_make_targets = _extract_make_invocations("\n".join(code_blocks))
        self.assertGreater(len(guide_make_targets), 10)
        for tgt in sorted(guide_make_targets):
            self.assertIn(tgt, mk_targets, msg=f"SDK guide references nonexistent Makefile target: {tgt}")

        # Verify every `/api/...` route (and its GET/POST HTTP method) mentioned in guide exists in ide/server.py
        server_src = IDE_SERVER_PATH.read_text(encoding="utf-8")
        idx_get = server_src.index("def do_GET(")
        idx_post = server_src.index("def do_POST(")
        get_body = server_src[idx_get:idx_post]
        post_body = server_src[idx_post:]

        api_routes = sorted(set(re.findall(r"/api/[a-z0-9_/-]+", text)))
        self.assertGreater(len(api_routes), 10)
        for route in api_routes:
            self.assertIn(f'"{route}"', server_src, msg=f"SDK guide references unknown Studio API route: {route}")

        method_routes = re.findall(r"\b(GET|POST)\s+(/api/[a-z0-9_/-]+)", text)
        self.assertGreater(len(method_routes), 10)
        for method, route in method_routes:
            haystack = get_body if method == "GET" else post_body
            self.assertIn(f'"{route}"', haystack, msg=f"SDK guide HTTP method mismatch for {method} {route}")

        # Verify every `scripts/*.py` mentioned in guide exists on disk
        for script_rel in sorted(set(re.findall(r"scripts/[A-Za-z0-9_.-]+\.py", text))):
            self.assertTrue((REPO_ROOT / script_rel).is_file(), msg=f"SDK guide references missing script: {script_rel}")

    def test_04_sdk_guide_minimal_c_snippet_lint_compile_and_sign(self) -> None:
        text = SDK_GUIDE.read_text(encoding="utf-8")
        c_blocks = re.findall(r"```c\n(.*?)```", text, flags=re.DOTALL)
        self.assertGreaterEqual(len(c_blocks), 1, msg="SDK Developer Guide must include a C11 Ring 3 example")
        snippet = c_blocks[0]
        self.assertIn("SPDX-License-Identifier: Apache-2.0", snippet)
        self.assertIn("int jana_app_main(void)", snippet)

        # Static lint check via Studio v4 (zero heap, zero FPU, cppcheck, clang-tidy)
        lint = studio_v4.lint_ring3_source(source_code=snippet, app_name="guide_sample")
        self.assertEqual(lint["heap_violations"], [], msg=str(lint))
        self.assertEqual(lint["fpu_violations"], [], msg=str(lint))
        if shutil.which("cppcheck"):
            self.assertTrue(lint["cppcheck_ok"], msg=f"Guide snippet failed cppcheck:\n{lint['cppcheck_output']}")
        if shutil.which("clang-tidy"):
            self.assertTrue(lint["clang_tidy_ok"], msg=f"Guide snippet failed clang-tidy:\n{lint['clang_tidy_output']}")

        # Freestanding compile, link against libjana-posix.a & W^X sign for Slot 0 and Slot 1
        with tempfile.TemporaryDirectory(prefix="jana_m18_guide_app_") as tmp:
            src_file = pathlib.Path(tmp) / "main.c"
            src_file.write_text(snippet, encoding="utf-8")
            for slot_id in (0, 1):
                res = jana_app_build.build_and_sign_app(
                    app_name="m18_guide_sample",
                    slot_id=slot_id,
                    src_path=src_file,
                )
                self.assertTrue(res["slot_fit_ok"], msg=str(res))
                self.assertTrue(res["wx_verified"], msg=str(res))
                self.assertEqual(res["undefined_symbols"], 0)
                self.assertEqual(res["simd_instructions"], 0)
                self.assertLessEqual(res["elf_size"], jana_app_build.MAX_LIVE_ELF_BYTES)

        dumps = [p for p in REPO_ROOT.rglob("*.dump") if ".git" not in p.parts]
        self.assertEqual(dumps, [], msg=f"Unexpected .dump files leaked after guide snippet test: {dumps}")


if __name__ == "__main__":
    unittest.main(verbosity=2)
