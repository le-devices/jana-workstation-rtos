#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""
JANA RTOS Workstation — Milestone 12 Tests: Intel/ACRN Board Audit, Ring 3 WCET/Jitter SDK App & CAST-32A Stress Harness.
@req HLR-SYS-002, HLR-SYS-005, HLR-PWR-002, HLR-MC-001, HLR-IPC-002, HLR-POSIX-001, HLR-SHELL-005
@llr LLR-BOOT-002, LLR-BOOT-003, LLR-ARCH-003, LLR-IVSHMEM-003, LLR-SLOT-001
"""

from __future__ import annotations

import json
import pathlib
import shutil
import subprocess
import sys
import tempfile
import unittest

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
SCRIPTS_DIR = REPO_ROOT / "scripts"
for p in (str(REPO_ROOT), str(SCRIPTS_DIR)):
    if p not in sys.path:
        sys.path.insert(0, p)

import acrn_board_audit  # noqa: E402
import hil_cast32a_stress  # noqa: E402
import validate_acrn_xml  # noqa: E402
from ide import qemu_live, sdk_builder  # noqa: E402

SAMPLE_BOARD_INSPECTOR_XML = """<?xml version="1.0" encoding="utf-8"?>
<acrn-config board="Intel-13700E-BoardInspector">
  <CPU_BRAND>13th Gen Intel(R) Core(TM) i7-13700E</CPU_BRAND>
  <CPU_FLAGS>vmx ept x2apic rdt_a cat_l3 smep smap nx constant_tsc nonstop_tsc</CPU_FLAGS>
  <CPU_PROCESSOR_INFO>0, 1, 2, 3, 4, 5</CPU_PROCESSOR_INFO>
  <CLOS_INFO>
    rdt resources supported: L3
    rdt resource clos max: 16
    rdt resource mask max: 0xffff
  </CLOS_INFO>
  <IOMMU_INFO>DMAR table detected; VT-d active</IOMMU_INFO>
  <power_policy hwp_enabled="n" turbo_enabled="n" smt_enabled="n" max_cstate="C1E" package_cstate_limit="C0">
    <governor>performance</governor>
  </power_policy>
  <memory>
    <high_region start_hpa="0x180000000" size_mib="4096" />
  </memory>
  <pci_devices>
    <pci_dev bdf="00:02.0" role="gpu" desc="Intel UHD Graphics" iommu_group="1" />
    <pci_dev bdf="01:00.0" role="nvme" desc="Primary Linux NVMe SSD" iommu_group="3" />
    <pci_dev bdf="00:1f.6" role="ethernet" desc="Workstation Gigabit NIC" iommu_group="4" />
  </pci_devices>
</acrn-config>
"""


SAMPLE_BOARD_INSPECTOR_V3_XML = """<?xml version="1.0" encoding="utf-8"?>
<acrn-config board="Intel-ADL-1260P-v3">
  <processors>
    <model>12th Gen Intel(R) Core(TM) i7-1260P</model>
    <flags>vmx ept x2apic cat_l3 smep smap nx constant_tsc nonstop_tsc</flags>
    <die id="0">
      <core id="0"><thread id="0"><cpu_id>0</cpu_id></thread></core>
      <core id="1"><thread id="0"><cpu_id>1</cpu_id></thread></core>
      <core id="2"><thread id="0"><cpu_id>2</cpu_id></thread></core>
      <core id="3"><thread id="0"><cpu_id>3</cpu_id></thread></core>
    </die>
  </processors>
  <caches>
    <cache level="3" id="0" type="3">
      <capability id="CAT">
        <capacity_mask_length>12</capacity_mask_length>
        <clos_number>16</clos_number>
      </capability>
    </cache>
  </caches>
  <acpi_tables>
    <table id="DMAR" />
  </acpi_tables>
  <power_policy hwp_enabled="n" turbo_enabled="n" max_cstate="C1E-ADL" package_cstate_limit="C0">
    <governor>performance</governor>
  </power_policy>
  <memory>
    <range start="0x100000000" end="0x2ffffffff" size="8589934592" />
  </memory>
  <devices>
    <bus type="pci" address="0x0">
      <device address="0x20000" id="0x46a6">
        <class>0x030000</class>
        <description>VGA compatible controller: Intel Alder Lake Graphics</description>
        <iommu_group>1</iommu_group>
      </device>
      <device address="0x140000" id="0x51ed">
        <class>0x0c0330</class>
        <description>USB controller: Intel PCH xHCI</description>
        <iommu_group>2</iommu_group>
      </device>
    </bus>
    <bus type="pci" address="0x1">
      <device address="0x0" id="0xa80a">
        <class>0x010802</class>
        <description>Non-Volatile memory controller: Primary Workstation NVMe</description>
        <iommu_group>3</iommu_group>
      </device>
    </bus>
  </devices>
</acrn-config>
"""


class TestHilDay1AndWcet(unittest.TestCase):
    @classmethod
    def tearDownClass(cls) -> None:
        qemu_live.stop_qemu_live()

    def test_01_acrn_board_audit_compliant_vtd_noncompliant_and_xml_diff(self) -> None:
        audit_script = SCRIPTS_DIR / "acrn_board_audit.py"
        with tempfile.TemporaryDirectory(prefix="jana_board_audit_test_") as tmp:
            tmp_p = pathlib.Path(tmp)

            # 1a. Compliant default profile fixture (--strict must exit 0 and emit valid XML + diff)
            comp_json = tmp_p / "compliant.json"
            out_json = tmp_p / "report_compliant.json"
            out_md = tmp_p / "report_compliant.md"
            comp_json.write_text(json.dumps(acrn_board_audit.sample_compliant_fixture(vtd_optional=False)), encoding="utf-8")
            proc = subprocess.run(
                [
                    "python3",
                    str(audit_script),
                    "--fixture",
                    str(comp_json),
                    "--strict",
                    "--out-json",
                    str(out_json),
                    "--out-md",
                    str(out_md),
                ],
                cwd=str(REPO_ROOT),
                text=True,
                capture_output=True,
                timeout=30,
            )
            self.assertEqual(proc.returncode, 0, msg=proc.stderr or proc.stdout)
            rep = json.loads(out_json.read_text(encoding="utf-8"))
            self.assertTrue(rep["ready_for_acrn_day1"], msg=json.dumps(rep["blocking_issues"]))
            self.assertEqual(rep["blocking_issues"], [])
            self.assertTrue(rep["xml_guidance"]["suggested_xml_valid"])
            self.assertIn("Linux Service VM owns main SSD", rep["xml_guidance"]["default_storage_policy"])
            self.assertIn("0x140000000", rep["xml_guidance"]["unified_diff"])
            md_text = out_md.read_text(encoding="utf-8")
            self.assertIn("READY FOR ACRN DAY 1", md_text)
            self.assertIn("SPDX-License-Identifier: Apache-2.0", md_text)

            # Double-check suggested XML passes validate_acrn_xml directly
            adapted_xml = tmp_p / "adapted_ref.xml"
            adapted_xml.write_text(rep["xml_guidance"]["suggested_xml"], encoding="utf-8")
            self.assertEqual(validate_acrn_xml.validate_profile(adapted_xml, require_vtd_pci=False), [])

            # 1b. Compliant optional VT-d fixture (--vtd-optional --strict)
            vtd_json = tmp_p / "compliant_vtd.json"
            vtd_json.write_text(json.dumps(acrn_board_audit.sample_compliant_fixture(vtd_optional=True)), encoding="utf-8")
            proc_vtd = subprocess.run(
                ["python3", str(audit_script), "--fixture", str(vtd_json), "--vtd-optional", "--strict", "--json"],
                cwd=str(REPO_ROOT),
                text=True,
                capture_output=True,
                timeout=30,
            )
            self.assertEqual(proc_vtd.returncode, 0, msg=proc_vtd.stderr or proc_vtd.stdout)
            rep_vtd = json.loads(proc_vtd.stdout)
            self.assertTrue(rep_vtd["ready_for_acrn_day1"])
            self.assertTrue(rep_vtd["xml_guidance"]["suggested_xml_valid"])
            adapted_vtd = tmp_p / "adapted_vtd.xml"
            adapted_vtd.write_text(rep_vtd["xml_guidance"]["suggested_xml"], encoding="utf-8")
            self.assertEqual(validate_acrn_xml.validate_profile(adapted_vtd, require_vtd_pci=True), [])

            # 1b-neg. Overlapping IOMMU group between Service VM SSD and RT-VM NIC must fail --vtd-optional --strict
            conflict_snap = acrn_board_audit.sample_compliant_fixture(vtd_optional=True)
            for dev in conflict_snap["pci_devices"]:
                if dev["bdf"] == "02:00.0":
                    dev["iommu_group"] = "3"  # Collides with primary Linux NVMe SSD
            conflict_rep = acrn_board_audit.evaluate_board_audit(conflict_snap, vtd_optional=True)
            self.assertFalse(conflict_rep["ready_for_acrn_day1"])
            self.assertEqual(conflict_rep["checks"]["pci_bdfs"]["status"], "FAIL")

            # 1b-edge1. Integer IOMMU group 0 must be preserved (valid disjoint passes, shared group 0 fails)
            grp0_ok = acrn_board_audit.sample_compliant_fixture(vtd_optional=True)
            grp0_ok["pci_devices"][4]["iommu_group"] = 0
            grp0_ok["iommu_groups"]["0"] = ["02:00.0"]
            grp0_ok["iommu_groups"].pop("10", None)
            rep_grp0_ok = acrn_board_audit.evaluate_board_audit(grp0_ok, vtd_optional=True)
            self.assertTrue(rep_grp0_ok["ready_for_acrn_day1"], msg=json.dumps(rep_grp0_ok["blocking_issues"]))
            self.assertEqual(rep_grp0_ok["checks"]["pci_bdfs"]["status"], "PASS")

            grp0_bad = acrn_board_audit.sample_compliant_fixture(vtd_optional=True)
            grp0_bad["pci_devices"][0]["iommu_group"] = 0  # GPU in group 0
            grp0_bad["pci_devices"][4]["iommu_group"] = 0  # RT NIC also in group 0
            rep_grp0_bad = acrn_board_audit.evaluate_board_audit(grp0_bad, vtd_optional=True)
            self.assertFalse(rep_grp0_bad["ready_for_acrn_day1"])
            self.assertEqual(rep_grp0_bad["checks"]["pci_bdfs"]["status"], "FAIL")

            # 1b-edge2. Shared IOMMU group with role="other" Linux device must FAIL VT-d isolation
            other_peer = acrn_board_audit.sample_compliant_fixture(vtd_optional=True)
            other_peer["pci_devices"].append(
                {"bdf": "02:00.1", "class": "0x040300", "role": "other", "desc": "Shared PCIe Audio", "iommu_group": "10"}
            )
            other_peer["iommu_groups"]["10"] = ["02:00.0", "02:00.1"]
            rep_other = acrn_board_audit.evaluate_board_audit(other_peer, vtd_optional=True)
            self.assertFalse(rep_other["ready_for_acrn_day1"])
            self.assertEqual(rep_other["checks"]["pci_bdfs"]["status"], "FAIL")

            # 1b-edge3. Partial VT-d hardware (only secondary NIC; Linux GPU in group 11) must prune stale placeholders
            partial_vtd = acrn_board_audit.sample_compliant_fixture(vtd_optional=False)
            partial_vtd["pci_devices"][0]["iommu_group"] = "11"
            partial_vtd["iommu_groups"].pop("1", None)
            partial_vtd["iommu_groups"]["11"] = ["00:02.0"]
            partial_vtd["pci_devices"].append(
                {"bdf": "02:00.0", "class": "0x020000", "role": "ethernet", "desc": "Dedicated TSN NIC", "iommu_group": "20"}
            )
            partial_vtd["iommu_groups"]["20"] = ["02:00.0"]
            rep_partial = acrn_board_audit.evaluate_board_audit(partial_vtd, vtd_optional=True)
            self.assertTrue(rep_partial["ready_for_acrn_day1"], msg=json.dumps(rep_partial["blocking_issues"]))
            self.assertTrue(rep_partial["xml_guidance"]["suggested_xml_valid"])

            # 1b-edge4. Duplicate physical_cores must deduplicate and fail topology without emitting invalid XML
            dup_cores = acrn_board_audit.sample_compliant_fixture(vtd_optional=False)
            dup_cores["physical_cores"] = [0, 0, 1, 1]
            rep_dup = acrn_board_audit.evaluate_board_audit(dup_cores, vtd_optional=False)
            self.assertEqual(rep_dup["checks"]["cpu_topology"]["status"], "FAIL")
            self.assertEqual(rep_dup["checks"]["cpu_topology"]["physical_core_count"], 2)
            self.assertTrue(rep_dup["xml_guidance"]["suggested_xml_valid"])

            # 1b-edge5. Unmounted resctrl (CAT flag without CLOS count) must fail with actionable guidance
            unmounted_cat = acrn_board_audit.sample_compliant_fixture(vtd_optional=False)
            unmounted_cat["cat_clos_count"] = 0
            unmounted_cat["cat_cbm_len"] = 0
            rep_uncat = acrn_board_audit.evaluate_board_audit(unmounted_cat, vtd_optional=False)
            self.assertEqual(rep_uncat["checks"]["intel_rdt_cat"]["status"], "FAIL")
            self.assertTrue(any("resctrl" in b for b in rep_uncat["blocking_issues"]))

            # 1c. Non-compliant BIOS fixture (--strict must fail with explicit blocking issues)
            bad_json = tmp_p / "noncompliant.json"
            bad_json.write_text(json.dumps(acrn_board_audit.sample_noncompliant_fixture()), encoding="utf-8")
            proc_bad = subprocess.run(
                ["python3", str(audit_script), "--fixture", str(bad_json), "--strict", "--json"],
                cwd=str(REPO_ROOT),
                text=True,
                capture_output=True,
                timeout=30,
            )
            self.assertNotEqual(proc_bad.returncode, 0)
            rep_bad = json.loads(proc_bad.stdout)
            self.assertFalse(rep_bad["ready_for_acrn_day1"])
            self.assertGreaterEqual(len(rep_bad["blocking_issues"]), 5)
            self.assertEqual(rep_bad["checks"]["vtx_ept"]["status"], "FAIL")
            self.assertEqual(rep_bad["checks"]["vtd_iommu"]["status"], "FAIL")
            self.assertEqual(rep_bad["checks"]["intel_rdt_cat"]["status"], "FAIL")
            self.assertEqual(rep_bad["checks"]["power_determinism"]["status"], "FAIL")

            # 1d. ACRN Board Inspector XML input (--board-xml) with 16-bit CAT CBM
            board_xml = tmp_p / "board_inspector.xml"
            board_xml.write_text(SAMPLE_BOARD_INSPECTOR_XML, encoding="utf-8")
            proc_bxml = subprocess.run(
                ["python3", str(audit_script), "--board-xml", str(board_xml), "--strict", "--json"],
                cwd=str(REPO_ROOT),
                text=True,
                capture_output=True,
                timeout=30,
            )
            self.assertEqual(proc_bxml.returncode, 0, msg=proc_bxml.stderr or proc_bxml.stdout)
            rep_bxml = json.loads(proc_bxml.stdout)
            self.assertTrue(rep_bxml["ready_for_acrn_day1"])
            masks = rep_bxml["xml_guidance"]["recommended_clos_masks"]
            self.assertEqual(int(masks[0], 16) & int(masks[1], 16), 0)
            self.assertGreater(int(masks[0], 16), 0)
            self.assertGreater(int(masks[1], 16), 0)
            self.assertIn("0x180000000", rep_bxml["xml_guidance"]["unified_diff"])

            # 1d-v3. Authentic ACRN v3.x Board Inspector XML schema + clean comment-preserving diff
            board_v3 = tmp_p / "board_inspector_v3.xml"
            board_v3.write_text(SAMPLE_BOARD_INSPECTOR_V3_XML, encoding="utf-8")
            proc_v3 = subprocess.run(
                ["python3", str(audit_script), "--board-xml", str(board_v3), "--strict", "--json"],
                cwd=str(REPO_ROOT),
                text=True,
                capture_output=True,
                timeout=30,
            )
            self.assertEqual(proc_v3.returncode, 0, msg=proc_v3.stderr or proc_v3.stdout)
            rep_v3 = json.loads(proc_v3.stdout)
            self.assertTrue(rep_v3["ready_for_acrn_day1"], msg=json.dumps(rep_v3["blocking_issues"]))
            self.assertEqual(rep_v3["checks"]["cpu_topology"]["physical_cores"], [0, 1, 2, 3])
            self.assertEqual(rep_v3["checks"]["intel_rdt_cat"]["clos_count"], 16)
            self.assertEqual(rep_v3["checks"]["intel_rdt_cat"]["cbm_len"], 12)
            self.assertEqual(rep_v3["checks"]["pci_bdfs"]["nvme_count"], 1)
            self.assertEqual(rep_v3["checks"]["power_determinism"]["max_cstate_detected"], "C1E")
            self.assertIn("SPDX-License-Identifier: Apache-2.0", rep_v3["xml_guidance"]["suggested_xml"])
            # Comment-preserving XML serialization should yield zero diff when values match reference
            self.assertEqual(rep_v3["xml_guidance"]["unified_diff"], "")

            # 1e. Local host read-only probe (--local-probe) must exit 0 and emit valid JSON
            proc_loc = subprocess.run(
                ["python3", str(audit_script), "--local-probe", "--json"],
                cwd=str(REPO_ROOT),
                text=True,
                capture_output=True,
                timeout=30,
            )
            self.assertEqual(proc_loc.returncode, 0, msg=proc_loc.stderr or proc_loc.stdout)
            rep_loc = json.loads(proc_loc.stdout)
            self.assertEqual(rep_loc["source"], "local-probe")
            self.assertTrue(rep_loc["xml_guidance"]["suggested_xml_valid"])

    @unittest.skipUnless(
        shutil.which("qemu-system-x86_64") and shutil.which("grub-mkrescue"),
        "qemu-system-x86_64 and grub-mkrescue required",
    )
    def test_02_wcet_jitter_bench_build_and_live_qemu_rdtsc(self) -> None:
        qemu_live.stop_qemu_live()
        bld = sdk_builder.build_sdk_app("wcet_jitter_bench", slot_id=0, run_static_check=True)
        self.assertTrue(bld["ok"], msg=json.dumps(bld, indent=2))
        self.assertEqual(bld["static_check"]["heap_violations"], [])
        self.assertNotEqual(bld["static_check"]["cppcheck_ok"], False)
        sig = bld["signed_image"]
        self.assertTrue(sig["slot_fit_ok"])
        self.assertEqual(sig["undefined_symbols"], 0)
        self.assertEqual(sig["simd_instructions"], 0)
        self.assertLessEqual(sig["elf_size"], 16384)

        res = sdk_builder.run_one_click_pipeline(
            app_name="wcet_jitter_bench",
            slot_id=0,
            run_seconds=0.35,
            keep_qemu_running=True,
        )
        self.assertTrue(res["passed"], msg=json.dumps(res, indent=2))
        m = res["live_metrics"]
        self.assertGreaterEqual(m.get("slot0_steps", 0), 4)
        self.assertEqual(m.get("slot0_faults", 0), 0)
        self.assertTrue(m.get("slot0_hb", "").lower().startswith("0x5743"), msg=f"hb={m.get('slot0_hb')}")

        wcet = hil_cast32a_stress.decode_wcet_timeline(res["timeline"])
        self.assertTrue(wcet["valid"], msg=json.dumps(wcet, indent=2))
        self.assertGreater(wcet["exec_min_cycles"], 0)
        self.assertLessEqual(wcet["exec_min_cycles"], wcet["exec_avg_cycles"])
        self.assertLessEqual(wcet["exec_avg_cycles"], wcet["exec_max_cycles"])
        self.assertGreaterEqual(wcet["preempt_jitter_cycles"], 0)

    @unittest.skipUnless(
        shutil.which("qemu-system-x86_64") and shutil.which("grub-mkrescue"),
        "qemu-system-x86_64 and grub-mkrescue required",
    )
    def test_03_hil_cast32a_stress_harness_qemu_live_e2e(self) -> None:
        qemu_live.stop_qemu_live()
        stress_script = SCRIPTS_DIR / "hil_cast32a_stress.py"
        with tempfile.TemporaryDirectory(prefix="jana_hil_stress_test_") as tmp:
            out_json = pathlib.Path(tmp) / "stress_report.json"
            out_md = pathlib.Path(tmp) / "stress_report.md"
            proc = subprocess.run(
                [
                    "python3",
                    str(stress_script),
                    "--target",
                    "qemu-live",
                    "--samples",
                    "6",
                    "--cpu-workers",
                    "1",
                    "--mem-mb",
                    "4",
                    "--out-json",
                    str(out_json),
                    "--out-md",
                    str(out_md),
                ],
                cwd=str(REPO_ROOT),
                text=True,
                capture_output=True,
                timeout=120,
            )
            self.assertEqual(proc.returncode, 0, msg=f"stdout:\n{proc.stdout}\nstderr:\n{proc.stderr}")
            rep = json.loads(out_json.read_text(encoding="utf-8"))
            self.assertTrue(rep["overall_pass"], msg=json.dumps(rep["invariants"], indent=2))
            self.assertEqual(rep["target"], "qemu-live")
            self.assertEqual(rep["baseline"]["ivshmem"]["errors"], 0)
            self.assertEqual(rep["stressed"]["ivshmem"]["errors"], 0)
            self.assertGreater(rep["baseline"]["ivshmem"]["latency_us"]["p50"], 0.0)
            self.assertGreater(rep["stressed"]["ivshmem"]["latency_us"]["p99"], 0.0)
            self.assertGreater(rep["stressed"]["ivshmem"]["latency_us"]["max"], 0.0)
            self.assertEqual(rep["stressed"]["rtos_faults"], 0)
            self.assertGreater(rep["stressed"]["slot0_steps_delta"], 0)
            self.assertGreater(rep["stressed"]["ap1_ticks_delta"], 0)
            self.assertTrue(rep["stressed"]["wcet_rdtsc"]["valid"])
            self.assertTrue(rep["invariants"]["scrub_ok"])

            md = out_md.read_text(encoding="utf-8")
            self.assertIn("SPDX-License-Identifier: Apache-2.0", md)
            self.assertIn("CAST-32A", md)

            # 3b. Hard SLA breach via CLI (--max-ivshmem-p99-us 0.001) must exit non-zero with sla_ok=False
            proc_sla = subprocess.run(
                [
                    "python3",
                    str(stress_script),
                    "--target",
                    "qemu-live",
                    "--samples",
                    "2",
                    "--cpu-workers",
                    "1",
                    "--mem-mb",
                    "2",
                    "--max-ivshmem-p99-us",
                    "0.001",
                    "--json",
                ],
                cwd=str(REPO_ROOT),
                text=True,
                capture_output=True,
                timeout=120,
            )
            self.assertNotEqual(proc_sla.returncode, 0)
            rep_sla = json.loads(proc_sla.stdout)
            self.assertFalse(rep_sla["overall_pass"])
            self.assertFalse(rep_sla["invariants"]["sla_ok"])

            # 3c. Stale unread IVSHMEM frame in ring must be drained cleanly without off-by-one failures
            from ide import deploy_flow

            st = qemu_live.start_qemu_live(smp=2, force_rebuild=False)
            try:
                peer = str(deploy_flow.LINUX_PEER_BIN)
                subprocess.run([peer, "--dev", st["shm_path"], "--mode", "handshake"], check=True, capture_output=True)
                subprocess.run(
                    [peer, "--dev", st["shm_path"], "--mode", "send-linux", "--seq", "77", "--type", "9", "--text", "STALE"],
                    check=True,
                    capture_output=True,
                )
                import time as _time

                _time.sleep(0.15)
                rep_stale = hil_cast32a_stress.run_qemu_live_stress(
                    samples=3, cpu_workers=1, mem_mb=2, keep_qemu_running=False
                )
                self.assertTrue(rep_stale["overall_pass"], msg=json.dumps(rep_stale["invariants"], indent=2))
                self.assertEqual(rep_stale["baseline"]["ivshmem"]["errors"], 0)
                self.assertGreaterEqual(rep_stale["baseline"]["ivshmem"]["drained_stale"], 1)
            finally:
                qemu_live.stop_qemu_live()

    def test_04_stats_and_decoder_edge_cases(self) -> None:
        # Empty distribution
        empty = hil_cast32a_stress.compute_latency_stats([])
        self.assertEqual(empty["count"], 0)
        self.assertEqual(empty["p99"], 0.0)

        # Single sample
        one = hil_cast32a_stress.compute_latency_stats([42.5])
        self.assertEqual(one["count"], 1)
        self.assertEqual(one["min"], 42.5)
        self.assertEqual(one["p50"], 42.5)
        self.assertEqual(one["p99"], 42.5)
        self.assertEqual(one["max"], 42.5)
        self.assertEqual(one["jitter"], 0.0)

        # Unsorted 100-sample distribution
        dist = hil_cast32a_stress.compute_latency_stats([float(100 - i) for i in range(100)])
        self.assertEqual(dist["min"], 1.0)
        self.assertEqual(dist["p50"], 50.0)
        self.assertEqual(dist["p95"], 95.0)
        self.assertEqual(dist["p99"], 99.0)
        self.assertEqual(dist["max"], 100.0)

        # Malformed & non-WCET heartbeat words
        self.assertIsNone(hil_cast32a_stress.decode_wcet_heartbeat_word(""))
        self.assertIsNone(hil_cast32a_stress.decode_wcet_heartbeat_word("not_hex"))
        self.assertIsNone(hil_cast32a_stress.decode_wcet_heartbeat_word("0x5049440000000001"))  # PID prefix
        self.assertIsNone(hil_cast32a_stress.decode_wcet_heartbeat_word("0x5743900000000001"))  # invalid kind 9

        # Partial timeline (missing kind 4) must report valid=False
        partial = hil_cast32a_stress.decode_wcet_timeline(
            [
                {"tsc_delta": 1000, "hb_word": "0x5743100000000100"},
                {"tsc_delta": 1200, "hb_word": "0x5743200000000200"},
                {"tsc_delta": 1100, "hb_word": "0x5743300000000150"},
            ]
        )
        self.assertFalse(partial["valid"])

        # Missing /dev/uioX in acrn-hw mode must fail cleanly
        with self.assertRaises(FileNotFoundError):
            hil_cast32a_stress.run_acrn_hw_stress(uio_dev="/nonexistent/uio999", samples=1)

        # Zero samples must be rejected (no silent PASS with 0 samples)
        with self.assertRaises(ValueError):
            hil_cast32a_stress.run_qemu_live_stress(samples=0)
        with self.assertRaises(ValueError):
            hil_cast32a_stress.run_acrn_hw_stress(uio_dev="/nonexistent/uio999", samples=0)
        proc_zero = subprocess.run(
            ["python3", str(SCRIPTS_DIR / "hil_cast32a_stress.py"), "--target", "qemu-live", "--samples", "0"],
            cwd=str(REPO_ROOT),
            text=True,
            capture_output=True,
            timeout=30,
        )
        self.assertNotEqual(proc_zero.returncode, 0)


if __name__ == "__main__":
    unittest.main(verbosity=2)
