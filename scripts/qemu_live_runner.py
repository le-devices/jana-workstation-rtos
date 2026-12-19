#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""
JANA RTOS Workstation — CLI Runner for Live QEMU End-to-End Session (Milestone 8).
@req HLR-SYS-001, HLR-IPC-002, HLR-IPC-003, HLR-SHELL-005
@llr LLR-BOOT-002, LLR-SMP-001, LLR-IVSHMEM-003
"""

from __future__ import annotations

import argparse
import json
import pathlib
import sys
import time

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from ide import qemu_live  # noqa: E402


def main() -> int:
    parser = argparse.ArgumentParser(description="Start live JANA RTOS Workstation inside QEMU (SMP + IVSHMEM + GDB)")
    parser.add_argument("--smp", type=int, default=2, help="Number of vCPUs (1..4, default: 2)")
    parser.add_argument("--vuart-port", type=int, default=None, help="TCP port for interactive vUART")
    parser.add_argument("--gdb-port", type=int, default=None, help="TCP port for QEMU GDB stub")
    parser.add_argument("--shm-path", default=None, help="IVSHMEM backing file (default: /dev/shm/jana_ivshmem_live)")
    parser.add_argument("--rebuild", action="store_true", help="Force rebuild of jana-rtos-live.iso")
    parser.add_argument("--smoke-test", action="store_true", help="Run E2E smoke test (vUART + IVSHMEM + Ring 3 ELF64 + GDB) and exit")
    args = parser.parse_args()

    st = qemu_live.start_qemu_live(
        smp=args.smp,
        force_rebuild=args.rebuild,
        vuart_port=args.vuart_port,
        gdb_port=args.gdb_port,
        shm_path=args.shm_path,
    )
    print(json.dumps(st, indent=2))
    try:
        if args.smoke_test:
            res_cmd = qemu_live.send_vuart_command("status")
            res_ipc = qemu_live.exchange_ivshmem_live("JANA_SMOKE_PING")
            res_elf = qemu_live.deploy_elf_to_live_qemu(slot_id=0)
            res_gdb = qemu_live.probe_gdb_stub()
            summary = {
                "vuart_status": res_cmd,
                "ivshmem_passed": res_ipc["passed"],
                "ring3_deploy_passed": res_elf["passed"],
                "gdb_ok": res_gdb["ok"],
            }
            print(json.dumps(summary, indent=2))
            ok = bool(res_ipc["passed"] and res_elf["passed"] and res_gdb["ok"])
            return 0 if ok else 1

        print(f"[JANA-QEMU-LIVE] Running. vUART=127.0.0.1:{st['vuart_port']} | GDB={st['gdb_remote']} | SHM={st['shm_path']} (Ctrl+C to stop)")
        while qemu_live.get_qemu_live_status()["running"]:
            time.sleep(0.5)
    except KeyboardInterrupt:
        pass
    finally:
        qemu_live.stop_qemu_live()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
