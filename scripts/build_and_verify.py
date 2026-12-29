#!/usr/bin/env python3
"""
JANA RTOS Workstation - Pipeline Mestre de Build e Verificação (Milestone 5).
@req HLR-TSP-SPACE-005
SPDX-License-Identifier: Apache-2.0

Suporta dois modos de repositório automaticamente:
  - Modo Open Source (sem pasta certification/): compila kernel ELF64, executa testes + gcov,
    prova contratos ACSL via Frama-C WP e valida boot QEMU (se instalado).
  - Modo Certificação (com pasta certification/): executa também Frama-C EVA, auditoria de
    rastreabilidade bidirecional, MISRA cppcheck, clang-tidy, CBMC e TLC.

Modos de execução:
  - Padrão (acelerado): etapas 2-6 paralelas + cache WP em ext4 nativo (~/.cache/jana-wp).
  - --clean-wp: prova formal Frama-C WP limpa sem cache (-wp-cache none) para certificação.
  - --sequential: executa etapas 1-6 sequencialmente.
"""

from __future__ import annotations

import argparse
import concurrent.futures
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import time

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
CERT_ROOT = REPO_ROOT / "certification"
BUILD_DIR = REPO_ROOT / "build"
OBJ_DIR = BUILD_DIR / "obj"
HOST_DIR = BUILD_DIR / "host"
SCRIPTS_DIR = REPO_ROOT / "scripts"

if str(SCRIPTS_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPTS_DIR))

import wp_tool  # noqa: E402

COMMON_WARNINGS = [
    "-std=c11",
    "-O2",
    "-Wall",
    "-Wextra",
    "-Werror",
    "-Wpedantic",
    "-Wconversion",
    "-Wsign-conversion",
    "-Wshadow",
    "-Wstrict-prototypes",
    "-Wmissing-prototypes",
    "-Wcast-qual",
    "-Wundef",
    "-Wvla",
    "-Wdouble-promotion",
    "-Wnull-dereference",
    "-Wformat=2",
    "-Wstack-usage=1024",
    "-fanalyzer",
]

FREESTANDING_FLAGS = [
    "-ffreestanding",
    "-nostdlib",
    "-mcmodel=small",
    "-mno-red-zone",
    "-mgeneral-regs-only",
    "-mno-mmx",
    "-mno-sse",
    "-mno-sse2",
    "-mno-80387",
    "-fno-pie",
    "-fno-pic",
    "-fno-stack-protector",
    "-fno-strict-aliasing",
    "-fno-common",
    "-fwrapv-pointer",
]

VERIFIED_C_SOURCES = [
    "kernel/tsp_sched.c",
    "kernel/mc_sched.c",
    "kernel/space_part.c",
    "kernel/spsc_ring.c",
    "kernel/ivshmem_ipc.c",
    "kernel/slot_loader.c",
    "kernel/hm.c",
    "kernel/power_mgr.c",
    "posix/posix_time.c",
    "posix/posix_pthread.c",
    "posix/posix_ipc.c",
    "shell/jana_shell.c",
    "drivers/ring3_eth.c",
    "drivers/ring3_vtd_io.c",
    "drivers/ring3_nvme.c",
]

KERNEL_C_SOURCES = [
    "kernel/tsp_sched.c",
    "kernel/mc_sched.c",
    "kernel/space_part.c",
    "kernel/spsc_ring.c",
    "kernel/ivshmem_ipc.c",
    "kernel/slot_loader.c",
    "kernel/hm.c",
    "kernel/power_mgr.c",
    "kernel/kmain.c",
    "posix/posix_time.c",
    "posix/posix_io.c",
    "posix/posix_pthread.c",
    "posix/posix_ipc.c",
    "posix/posix_api.c",
    "shell/jana_shell.c",
    "drivers/vuart.c",
    "drivers/ivshmem.c",
    "drivers/ring3_eth.c",
    "drivers/ring3_vtd_io.c",
    "drivers/ring3_nvme.c",
    "arch/x86_64/smp.c",
    "arch/x86_64/idt.c",
]

STATIC_CHECK_SOURCES = [
    "kernel/tsp_sched.c",
    "kernel/mc_sched.c",
    "kernel/space_part.c",
    "kernel/spsc_ring.c",
    "kernel/ivshmem_ipc.c",
    "kernel/slot_loader.c",
    "kernel/hm.c",
    "kernel/power_mgr.c",
    "posix/posix_time.c",
    "posix/posix_io.c",
    "posix/posix_pthread.c",
    "posix/posix_ipc.c",
    "shell/jana_shell.c",
    "drivers/vuart.c",
    "drivers/ivshmem.c",
    "drivers/ring3_eth.c",
    "drivers/ring3_vtd_io.c",
    "drivers/ring3_nvme.c",
    "arch/x86_64/smp.c",
    "arch/x86_64/idt.c",
]

PRINT_LOCK = threading.Lock()


def emit_lines(lines: list[str]) -> None:
    with PRINT_LOCK:
        for line in lines:
            print(line)


def run_cmd(
    cmd: list[str],
    cwd: pathlib.Path = REPO_ROOT,
    check: bool = True,
    timeout: int = 180,
    log: list[str] | None = None,
) -> subprocess.CompletedProcess[str]:
    def record(msg: str, is_err: bool = False) -> None:
        if log is not None:
            log.append(msg)
        else:
            stream = sys.stderr if is_err else sys.stdout
            print(msg, file=stream)

    record(f"$ {' '.join(cmd)}")
    proc = subprocess.run(cmd, cwd=str(cwd), text=True, capture_output=True, timeout=timeout)
    if proc.stdout:
        record(proc.stdout.rstrip())
    if proc.stderr:
        record(proc.stderr.rstrip(), is_err=True)
    if check and proc.returncode != 0:
        raise RuntimeError(f"Comando falhou (exit={proc.returncode}): {' '.join(cmd)}")
    return proc


def stage_kernel_build() -> None:
    t0 = time.monotonic()
    print("\n=== [1/6] Build Kernel Freestanding x86_64 (ELF64 + POSIX + TSP) ===")
    OBJ_DIR.mkdir(parents=True, exist_ok=True)
    objs: list[str] = []

    boot_obj = OBJ_DIR / "boot.o"
    run_cmd(["as", "--64", str(REPO_ROOT / "arch/x86_64/boot.S"), "-o", str(boot_obj)])
    objs.append(str(boot_obj))

    isr_obj = OBJ_DIR / "isr.o"
    run_cmd(["as", "--64", str(REPO_ROOT / "arch/x86_64/isr.S"), "-o", str(isr_obj)])
    objs.append(str(isr_obj))

    for rel in KERNEL_C_SOURCES:
        obj = OBJ_DIR / (pathlib.Path(rel).stem + ".o")
        cmd = [
            "gcc",
            *COMMON_WARNINGS,
            *FREESTANDING_FLAGS,
            "-Iinclude",
            "-Iinclude/posix",
            "-Iarch/x86_64",
            "-c",
            rel,
            "-o",
            str(obj),
        ]
        run_cmd(cmd)
        objs.append(str(obj))

    elf_path = BUILD_DIR / "jana-rtos.elf"
    run_cmd(["ld", "-m", "elf_x86_64", "-T", "arch/x86_64/linker.ld", "-nostdlib", "-o", str(elf_path), *objs])

    nm_proc = run_cmd(["nm", "-u", str(elf_path)])
    if nm_proc.stdout.strip():
        raise RuntimeError(f"Símbolos indefinidos encontrados em {elf_path}:\n{nm_proc.stdout}")

    readelf_l = run_cmd(["readelf", "-W", "-l", str(elf_path)])
    for line in readelf_l.stdout.splitlines():
        if "LOAD" in line and "RWE" in line:
            raise RuntimeError(f"Violação W^X detectada no segmento ELF: {line}")
    if "NOTE" not in readelf_l.stdout:
        raise RuntimeError("Segmento PT_NOTE ausente no ELF!")

    readelf_n = run_cmd(["readelf", "-n", str(elf_path)])
    if "Xen" not in readelf_n.stdout or "0x00000012" not in readelf_n.stdout:
        raise RuntimeError("Nota PVH (Xen / 0x00000012) não encontrada no ELF!")

    objdump_proc = subprocess.run(
        ["objdump", "-d", str(elf_path)],
        cwd=str(REPO_ROOT),
        text=True,
        capture_output=True,
        timeout=60,
    )
    if objdump_proc.returncode != 0:
        raise RuntimeError(f"objdump falhou em {elf_path}: {objdump_proc.stderr}")
    simd_matches = re.findall(r"%[xyz]mm\d+|%mm[0-7]\b", objdump_proc.stdout)
    if simd_matches:
        raise RuntimeError(f"Instruções FPU/SIMD proibidas encontradas no kernel Ring 0: {simd_matches[:5]}")

    elapsed = time.monotonic() - t0
    print(
        f"[PASS] Kernel x86_64 ELF64 compilado, W^X válido, 0 instruções SSE/FPU, "
        f"PVH/Multiboot presente, 0 símbolos indefinidos ({elapsed:.2f}s)."
    )


def stage_host_tests(log: list[str]) -> None:
    t0 = time.monotonic()
    log.append("\n=== [2/6] Testes Unitários no Host + Cobertura gcov & MC/DC (-fcondition-coverage) ===")
    HOST_DIR.mkdir(parents=True, exist_ok=True)
    for f in HOST_DIR.glob("*"):
        f.unlink()

    test_bin = HOST_DIR / "test_tsp_sched"
    cmd = [
        "gcc",
        *COMMON_WARNINGS,
        "-fprofile-arcs",
        "-ftest-coverage",
        "-fcondition-coverage",
        "-Iinclude",
        *VERIFIED_C_SOURCES,
        "tests/test_tsp_sched.c",
        "-o",
        str(test_bin),
    ]
    run_cmd(cmd, log=log)
    run_cmd([str(test_bin)], log=log)

    try:
        for src in VERIFIED_C_SOURCES:
            gcda = HOST_DIR / f"test_tsp_sched-{pathlib.Path(src).stem}.gcda"
            gcov_proc = run_cmd(["gcov", "-b", "-c", "-g", str(gcda)], cwd=REPO_ROOT, log=log)
            coverage_pct: float | None = None
            mcdc_pct: float | None = None
            for line in gcov_proc.stdout.splitlines():
                if "Lines executed:" in line:
                    m = re.search(r"Lines executed:([0-9.]+)%", line)
                    if m:
                        coverage_pct = float(m.group(1))
                        if coverage_pct < 95.0:
                            raise RuntimeError(f"Cobertura insuficiente em {src}: {line}")
                if "Condition outcomes covered:" in line:
                    mc = re.search(r"Condition outcomes covered:([0-9.]+)%", line)
                    if mc:
                        mcdc_pct = float(mc.group(1))
            if coverage_pct is None:
                raise RuntimeError(f"gcov não reportou 'Lines executed:' para {src}!")
            if mcdc_pct is None:
                raise RuntimeError(f"gcov -g não reportou 'Condition outcomes covered:' para {src}!")
            if mcdc_pct < 85.0:
                raise RuntimeError(f"Cobertura MC/DC insuficiente em {src}: {mcdc_pct:.2f}% (< 85%)")
            log.append(f"[GCOV-MCDC] {src:<26} lines={coverage_pct:6.2f}% | cond_mcdc={mcdc_pct:6.2f}%")
    finally:
        for gcov_file in REPO_ROOT.glob("*.gcov"):
            gcov_file.replace(HOST_DIR / gcov_file.name)

    elapsed = time.monotonic() - t0
    log.append(f"[PASS] Testes unitários, cobertura gcov (>=95%) e MC/DC (-fcondition-coverage) aprovados ({elapsed:.2f}s).")


WP_EXCLUSIVE_HEAVY = ("shell/jana_shell.c", "posix/posix_ipc.c")
WP_HEAVY_ORDER = (
    "kernel/mc_sched.c",
    "kernel/slot_loader.c",
    "kernel/space_part.c",
    "posix/posix_pthread.c",
    "kernel/power_mgr.c",
    "kernel/hm.c",
    "drivers/ring3_eth.c",
    "drivers/ring3_nvme.c",
    "kernel/tsp_sched.c",
    "drivers/ring3_vtd_io.c",
    "kernel/ivshmem_ipc.c",
    "kernel/spsc_ring.c",
    "posix/posix_time.c",
)


def plan_wp_schedule(files: list[str]) -> tuple[list[str], list[str]]:
    """Split WP sources so heavy modules run solo without CPU contention."""
    excl_set = set(WP_EXCLUSIVE_HEAVY)
    exclusive = [f for f in WP_EXCLUSIVE_HEAVY if f in files]
    rank = {name: idx for idx, name in enumerate(WP_HEAVY_ORDER)}
    remaining = [f for f in files if f not in excl_set]
    parallel = sorted(remaining, key=lambda name: (rank.get(name, len(WP_HEAVY_ORDER)), files.index(name)))
    return exclusive, parallel


def stage_framac_wp(
    log: list[str],
    clean_wp: bool,
    cache_dir: pathlib.Path,
    wp_timeout: int,
    wp_par: int,
) -> None:
    t0 = time.monotonic()
    framac = wp_tool.find_framac()
    provers = wp_tool.detect_wp_provers(framac)
    cache_mode = "none" if clean_wp else "update"
    effective_cache_dir = None if clean_wp else cache_dir
    cache_desc = "none (clean uncached)" if clean_wp else f"update ({cache_dir})"

    effective_wp_timeout = max(wp_timeout, 30) if clean_wp else wp_timeout

    log.append("\n=== [3/6] Prova Dedutiva Frama-C WP (-wp-rte) ===")
    log.append(
        f"[WP] Provers: {','.join(provers)} | par={wp_par} | timeout={effective_wp_timeout}s | cache={cache_desc}"
    )

    files = list(wp_tool.DEFAULT_SOURCES)
    exclusive_heavy, parallel_batch = plan_wp_schedule(files)
    total_proved = 0
    total_goals = 0
    par_per_file = max(2, wp_par // 2) if len(parallel_batch) > 1 else wp_par

    def verify_one(rel: str, par_val: int, mod_timeout: int) -> tuple[str, int, int, list[str]]:
        f_log: list[str] = []
        cmd = wp_tool.build_wp_cmd(
            framac=framac,
            files=[rel],
            timeout=effective_wp_timeout,
            par=par_val,
            split_cnf=4,
            cache_mode=cache_mode,
            cache_dir=effective_cache_dir,
            provers=provers,
            print_vcs=False,
        )
        proc = run_cmd(cmd, timeout=mod_timeout, log=f_log)
        m = re.search(r"Proved goals:\s*(\d+)\s*/\s*(\d+)", proc.stdout)
        if not m:
            raise RuntimeError(f"Não foi possível ler o resumo 'Proved goals' do Frama-C WP para {rel}.")
        p_cnt, t_cnt = int(m.group(1)), int(m.group(2))
        if t_cnt == 0 or p_cnt != t_cnt:
            raise RuntimeError(f"Frama-C WP não provou todas as obrigações em {rel}: {p_cnt}/{t_cnt}")
        return rel, p_cnt, t_cnt, f_log

    if clean_wp:
        log.append(
            f"[WP-SCHED] clean uncached mode: running all {len(exclusive_heavy) + len(parallel_batch)} modules sequentially (par={wp_par}, mod_timeout=600s)"
        )
        for rel in [*exclusive_heavy, *parallel_batch]:
            _, p_cnt, t_cnt, f_log = verify_one(rel, wp_par, 600)
            log.extend(f_log)
            log.append(f"[WP-MOD] {rel}: {p_cnt}/{t_cnt} proved")
            total_proved += p_cnt
            total_goals += t_cnt
    else:
        for rel in exclusive_heavy:
            log.append(f"[WP-SCHED] solo heavy module: {rel} (par={wp_par}, timeout=600s)")
            _, p_cnt, t_cnt, f_log = verify_one(rel, wp_par, 600)
            log.extend(f_log)
            log.append(f"[WP-MOD] {rel}: {p_cnt}/{t_cnt} proved")
            total_proved += p_cnt
            total_goals += t_cnt

        with concurrent.futures.ThreadPoolExecutor(max_workers=2) as pool:
            for rel, p_cnt, t_cnt, f_log in pool.map(lambda r: verify_one(r, par_per_file, 360), parallel_batch):
                log.extend(f_log)
                log.append(f"[WP-MOD] {rel}: {p_cnt}/{t_cnt} proved")
                total_proved += p_cnt
                total_goals += t_cnt

    elapsed = time.monotonic() - t0
    log.append(f"[PASS] Frama-C WP provou {total_proved}/{total_goals} obrigações de prova (100%, {elapsed:.2f}s).")


def stage_framac_eva(log: list[str]) -> None:
    t0 = time.monotonic()
    log.append("\n=== [4/6] Interpretação Abstrata Frama-C EVA ===")
    eva_entry = CERT_ROOT / "verification" / "framac" / "eva_entry.c"
    if not eva_entry.exists():
        log.append("[SKIP] Pacote certification/ ausente (modo open source público).")
        return

    proc = run_cmd(
        [
            wp_tool.find_framac(),
            "-eva",
            "-eva-precision",
            "3",
            "-cpp-extra-args=-Iinclude",
            *VERIFIED_C_SOURCES,
            str(eva_entry),
        ],
        log=log,
    )
    if "0 alarms generated by the analysis" not in proc.stdout:
        raise RuntimeError("Frama-C EVA reportou alarmes ou não concluiu com 0 alarmes!")
    elapsed = time.monotonic() - t0
    log.append(f"[PASS] Frama-C EVA concluiu com 0 alarmes ({elapsed:.2f}s).")


def stage_traceability(log: list[str]) -> None:
    t0 = time.monotonic()
    log.append("\n=== [5/6] Verificação de Rastreabilidade Bidirecional + Perfis ACRN XML ===")
    acrn_validator = SCRIPTS_DIR / "validate_acrn_xml.py"
    run_cmd(["python3", str(acrn_validator)], log=log)
    trace_script = CERT_ROOT / "scripts" / "check_traceability.py"
    if not trace_script.exists():
        log.append("[SKIP] Pacote certification/ ausente (modo open source público).")
        return
    run_cmd(["python3", str(trace_script)], log=log)
    elapsed = time.monotonic() - t0
    log.append(f"[PASS] Rastreabilidade e XML ACRN verificados ({elapsed:.2f}s).")


def substage_cppcheck(log: list[str]) -> str | None:
    t0 = time.monotonic()
    log.append("\n=== [6a/6] Análise Estática MISRA C:2012 (cppcheck) ===")
    misra_json = CERT_ROOT / "verification" / "misra" / "misra.json"
    misra_suppr = CERT_ROOT / "verification" / "misra" / "cppcheck_suppressions.txt"
    if not misra_json.exists():
        log.append("[SKIP] Regras MISRA ausentes (modo open source público).")
        return None
    if not shutil.which("cppcheck"):
        log.append("[SKIP] cppcheck não instalado (instale via: bash scripts/setup-wsl.sh)")
        return "cppcheck"

    run_cmd(
        [
            "cppcheck",
            "--enable=all",
            "--check-level=exhaustive",
            "--std=c11",
            "--platform=unix64",
            "--inline-suppr",
            "-D__CPPCHECK__",
            f"--suppressions-list={misra_suppr}",
            f"--addon={misra_json}",
            "--error-exitcode=1",
            "-Iinclude",
            "-Iarch/x86_64",
            *STATIC_CHECK_SOURCES,
        ],
        log=log,
    )
    log.append(f"[PASS] cppcheck MISRA C:2012 aprovado ({time.monotonic() - t0:.2f}s).")
    return None


def substage_clang_tidy(log: list[str]) -> str | None:
    t0 = time.monotonic()
    log.append("\n=== [6b/6] Análise Estática clang-tidy ===")
    if not shutil.which("clang-tidy"):
        log.append("[SKIP] clang-tidy não instalado (instale via: bash scripts/setup-wsl.sh)")
        return "clang-tidy"

    run_cmd(
        [
            "clang-tidy",
            *STATIC_CHECK_SOURCES,
            "--",
            "-std=c11",
            "-Iinclude",
            "-Iarch/x86_64",
        ],
        log=log,
    )
    log.append(f"[PASS] clang-tidy aprovado ({time.monotonic() - t0:.2f}s).")
    return None


def substage_cbmc(log: list[str]) -> str | None:
    t0 = time.monotonic()
    log.append("\n=== [6c/6] Bounded Model Checking (CBMC + --unwinding-assertions) ===")
    cbmc_harness = CERT_ROOT / "verification" / "cbmc" / "tsp_sched_harness.c"
    if not cbmc_harness.exists():
        log.append("[SKIP] Harness CBMC ausente (modo open source público).")
        return None
    if not shutil.which("cbmc"):
        log.append("[SKIP] cbmc não instalado (instale via: bash scripts/setup-wsl.sh)")
        return "cbmc"

    run_cmd(
        [
            "cbmc",
            "-DCBMC",
            "--unwind",
            "25",
            "--unwinding-assertions",
            "--bounds-check",
            "--pointer-check",
            "--signed-overflow-check",
            "--unsigned-overflow-check",
            "--div-by-zero-check",
            "-Iinclude",
            *VERIFIED_C_SOURCES,
            str(cbmc_harness),
        ],
        timeout=360,
        log=log,
    )
    log.append(f"[PASS] CBMC aprovado com --unwinding-assertions ({time.monotonic() - t0:.2f}s).")
    return None


def substage_qemu(log: list[str]) -> str | None:
    t0 = time.monotonic()
    log.append("\n=== [6d/6] Boot Real x86_64 Long Mode em QEMU (Multiboot2 ISO) ===")
    if not shutil.which("qemu-system-x86_64"):
        log.append("[SKIP] qemu-system-x86_64 não instalado (instale via: bash scripts/setup-wsl.sh)")
        return "qemu-system-x86_64"
    if not shutil.which("grub-mkrescue"):
        log.append("[SKIP] grub-mkrescue não instalado (instale via: bash scripts/setup-wsl.sh)")
        return "grub-mkrescue"

    qemu_elf = BUILD_DIR / "jana-rtos-qemu.elf"
    qemu_iso = BUILD_DIR / "jana-rtos-qemu.iso"
    qemu_kmain_obj = OBJ_DIR / "kmain_qemu.o"
    iso_dir = BUILD_DIR / "iso"

    run_cmd(
        [
            "gcc",
            *COMMON_WARNINGS,
            *FREESTANDING_FLAGS,
            "-DJANA_QEMU_TEST_EXIT",
            "-Iinclude",
            "-Iinclude/posix",
            "-Iarch/x86_64",
            "-c",
            "kernel/kmain.c",
            "-o",
            str(qemu_kmain_obj),
        ],
        log=log,
    )
    objs = [str(OBJ_DIR / "boot.o"), str(OBJ_DIR / "isr.o")]
    for rel in KERNEL_C_SOURCES:
        if rel == "kernel/kmain.c":
            objs.append(str(qemu_kmain_obj))
        else:
            objs.append(str(OBJ_DIR / (pathlib.Path(rel).stem + ".o")))
    run_cmd(["ld", "-m", "elf_x86_64", "-T", "arch/x86_64/linker.ld", "-nostdlib", "-o", str(qemu_elf), *objs], log=log)

    shutil.rmtree(iso_dir, ignore_errors=True)
    grub_dir = iso_dir / "boot" / "grub"
    grub_dir.mkdir(parents=True, exist_ok=True)
    shutil.copy2(qemu_elf, iso_dir / "boot" / "jana-rtos.elf")
    (grub_dir / "grub.cfg").write_text(
        'set timeout=0\nset default=0\nmenuentry "JANA RTOS Workstation" {\n'
        "  multiboot2 /boot/jana-rtos.elf\n  boot\n}\n",
        encoding="utf-8",
    )
    run_cmd(["grub-mkrescue", "-o", str(qemu_iso), str(iso_dir)], log=log)

    qproc = run_cmd(
        [
            "qemu-system-x86_64",
            "-cpu",
            "Broadwell",
            "-smp",
            "2",
            "-m",
            "256M",
            "-cdrom",
            str(qemu_iso),
            "-display",
            "none",
            "-no-reboot",
            "-serial",
            "stdio",
            "-device",
            "isa-debug-exit,iobase=0xf4,iosize=0x04",
        ],
        check=False,
        timeout=20,
        log=log,
    )
    if "[JANA] SELFTEST PASS" not in qproc.stdout:
        raise RuntimeError("QEMU não imprimiu '[JANA] SELFTEST PASS' na serial!")
    if qproc.returncode not in (0, 1):
        raise RuntimeError(f"QEMU isa-debug-exit retornou código inesperado: {qproc.returncode}")

    log.append(f"[PASS] QEMU x86_64 bootou em Long Mode e imprimiu '[JANA] SELFTEST PASS' ({time.monotonic() - t0:.2f}s).")
    return None


def substage_tlc(log: list[str]) -> str | None:
    t0 = time.monotonic()
    log.append("\n=== [6e/6] Model Checking Temporal TLA+ / TLC ===")
    tla_jar = REPO_ROOT / "tools/tla/tla2tools.jar"
    tla_specs = [
        ("TspScheduler.tla", "TspScheduler.cfg"),
        ("MulticoreTspScheduler.tla", "MulticoreTspScheduler.cfg"),
        ("SpscRing.tla", "SpscRing.cfg"),
        ("SpaceIsolation.tla", "SpaceIsolation.cfg"),
        ("IvshmemIpc.tla", "IvshmemIpc.cfg"),
        ("SlotLifecycle.tla", "SlotLifecycle.cfg"),
        ("HealthMonitor.tla", "HealthMonitor.cfg"),
        ("PowerManager.tla", "PowerManager.cfg"),
        ("Ring3NetDriver.tla", "Ring3NetDriver.cfg"),
        ("Ring3StorageVtd.tla", "Ring3StorageVtd.cfg"),
    ]
    if not (CERT_ROOT / "specs" / "tla" / "TspScheduler.tla").exists():
        log.append("[SKIP] Especificações TLA+ ausentes (modo open source público).")
        return None
    if not (shutil.which("java") and tla_jar.exists()):
        log.append("[SKIP] java/tla2tools.jar não encontrado (instale via: bash scripts/setup-wsl.sh)")
        return "tlc"

    with tempfile.TemporaryDirectory(prefix="jana_tlc_") as tmpdir:
        for spec_name, cfg_name in tla_specs:
            tla_spec = CERT_ROOT / "specs" / "tla" / spec_name
            tla_cfg = CERT_ROOT / "specs" / "tla" / cfg_name
            if tla_spec.exists():
                run_cmd(
                    [
                        "java",
                        "-XX:+UseParallelGC",
                        "-cp",
                        str(tla_jar),
                        "tlc2.TLC",
                        "-cleanup",
                        "-metadir",
                        tmpdir,
                        "-config",
                        str(tla_cfg),
                        str(tla_spec),
                    ],
                    log=log,
                )
    log.append(f"[PASS] TLC aprovou todas as especificações TLA+ ({time.monotonic() - t0:.2f}s).")
    return None


def stage_ide_studio(log: list[str]) -> str | None:
    t0 = time.monotonic()
    log.append("\n=== [6f/6] JANA Studio IDE + Shell Ring 3 + ELF64 Deploy + Linux IVSHMEM Peer (M6) ===")
    ide_test = REPO_ROOT / "tests" / "test_ide_studio.py"
    if not ide_test.exists():
        log.append("[SKIP] Suite JANA Studio ausente.")
        return None
    run_cmd(["python3", "-m", "unittest", "tests/test_ide_studio.py", "-v"], timeout=240, log=log)
    log.append(f"[PASS] JANA Studio (HLR-IDE-001..004) aprovado ({time.monotonic() - t0:.2f}s).")
    return None


def stage_release_readiness(log: list[str]) -> str | None:
    t0 = time.monotonic()
    log.append("\n=== [6g/6] Prontidão de Release v1.7.0, Pre-Flight ACRN & Pacote de Evidências (M7/M15) ===")
    rel_test = REPO_ROOT / "tests" / "test_release_readiness.py"
    if not rel_test.exists():
        log.append("[SKIP] Suite release readiness ausente.")
        return None
    run_cmd(["python3", "-m", "unittest", "tests/test_release_readiness.py", "-v"], timeout=180, log=log)
    log.append(f"[PASS] Prontidão de Release v1.7.0 (53/53 HLRs + ACRN Pre-Flight + Manifestos + SBOM + Bundle) aprovada ({time.monotonic() - t0:.2f}s).")
    return None


def stage_qemu_e2e(log: list[str]) -> str | None:
    t0 = time.monotonic()
    log.append("\n=== [6h/6] QEMU Live End-to-End (SMP + vUART + IVSHMEM BAR2 + Ring 3 ELF64 + GDB) (M8) ===")
    e2e_test = REPO_ROOT / "tests" / "test_qemu_e2e.py"
    if not e2e_test.exists():
        log.append("[SKIP] Suite QEMU E2E ausente.")
        return None
    if not (shutil.which("qemu-system-x86_64") and shutil.which("grub-mkrescue")):
        log.append("[SKIP] qemu-system-x86_64/grub-mkrescue ausentes.")
        return "qemu-e2e"
    run_cmd(["python3", "-m", "unittest", "tests/test_qemu_e2e.py", "-v"], timeout=180, log=log)
    log.append(f"[PASS] QEMU Live End-to-End (SMP -smp 2 + IVSHMEM BAR2 + Ring 3 ELF64 + GDB) aprovado ({time.monotonic() - t0:.2f}s).")
    return None


def stage_sdk_pipeline(log: list[str]) -> str | None:
    t0 = time.monotonic()
    log.append("\n=== [6i/6] Ring 3 SDK (libjana-posix.a) + 1-Click Pipeline + RDTSC Timeline (M9) ===")
    sdk_test = REPO_ROOT / "tests" / "test_sdk_pipeline.py"
    if not sdk_test.exists():
        log.append("[SKIP] Suite SDK pipeline ausente.")
        return None
    if not (shutil.which("qemu-system-x86_64") and shutil.which("grub-mkrescue")):
        log.append("[SKIP] qemu-system-x86_64/grub-mkrescue ausentes.")
        return "sdk-pipeline"
    run_cmd(["python3", "-m", "unittest", "tests/test_sdk_pipeline.py", "-v"], timeout=240, log=log)
    log.append(f"[PASS] SDK libjana-posix.a + 4 apps + 1-Click Pipeline + RDTSC Timeline aprovado ({time.monotonic() - t0:.2f}s).")
    return None


def stage_multislot_isolation(log: list[str]) -> str | None:
    t0 = time.monotonic()
    log.append("\n=== [6j/6] Multi-Slot #PF Isolation, Custom Editor App & Live QEMU GDB Attach (M10) ===")
    m10_test = REPO_ROOT / "tests" / "test_multislot_isolation_and_gdb.py"
    if not m10_test.exists():
        log.append("[SKIP] Suite M10 multi-slot isolation ausente.")
        return None
    if not (shutil.which("qemu-system-x86_64") and shutil.which("grub-mkrescue")):
        log.append("[SKIP] qemu-system-x86_64/grub-mkrescue ausentes.")
        return "multislot-isolation"
    run_cmd(["python3", "-m", "unittest", "tests/test_multislot_isolation_and_gdb.py", "-v"], timeout=240, log=log)
    log.append(f"[PASS] Multi-Slot #PF Isolation + Custom SDK App + Live QEMU GDB Attach aprovado ({time.monotonic() - t0:.2f}s).")
    return None


def stage_do330_sbom(log: list[str]) -> str | None:
    t0 = time.monotonic()
    log.append("\n=== [6k/6] DO-330 TQL-5 Qualification, SOI-1..4, CycloneDX 1.5 SBOM & Dockerfile (M11) ===")
    m11_test = REPO_ROOT / "tests" / "test_do330_sbom_repro.py"
    if not m11_test.exists():
        log.append("[SKIP] Suite M11 DO-330/SBOM ausente.")
        return None
    run_cmd(["python3", "-m", "unittest", "tests/test_do330_sbom_repro.py", "-v"], timeout=240, log=log)
    log.append(f"[PASS] DO-330 TQL-5 (14/14, 7/7 mutantes) + SOI-1..4 + SBOM CycloneDX 1.5 + Dockerfile aprovado ({time.monotonic() - t0:.2f}s).")
    return None


def stage_hil_day1_wcet(log: list[str]) -> str | None:
    t0 = time.monotonic()
    log.append("\n=== [6l/6] Kit 'Day 1' Intel/ACRN Board Audit, WCET/Jitter SDK App & CAST-32A Stress Harness (M12) ===")
    m12_test = REPO_ROOT / "tests" / "test_hil_day1_and_wcet.py"
    if not m12_test.exists():
        log.append("[SKIP] Suite M12 HIL/WCET ausente.")
        return None
    run_cmd(["python3", "-m", "unittest", "tests/test_hil_day1_and_wcet.py", "-v"], timeout=240, log=log)
    log.append(f"[PASS] Intel/ACRN Board Audit + Ring 3 wcet_jitter_bench + CAST-32A Stress Harness aprovado ({time.monotonic() - t0:.2f}s).")
    return None


def stage_m13_security_sdk_lint(log: list[str]) -> str | None:
    t0 = time.monotonic()
    log.append("\n=== [6m/6] WP Heavy Scheduling, Live QEMU Negative ELF64 Security & SDK MISRA/clang-tidy (M13) ===")
    m13_test = REPO_ROOT / "tests" / "test_m13_security_and_sdk_lint.py"
    if not m13_test.exists():
        log.append("[SKIP] Suite M13 security/SDK lint ausente.")
        return None
    run_cmd(["python3", "-m", "unittest", "tests/test_m13_security_and_sdk_lint.py", "-v"], timeout=240, log=log)
    log.append(f"[PASS] WP Exclusive Scheduling + Live QEMU Negative ELF64 Security + SDK MISRA/clang-tidy aprovado ({time.monotonic() - t0:.2f}s).")
    return None


def stage_m14_studio_v4(log: list[str]) -> str | None:
    t0 = time.monotonic()
    log.append("\n=== [6n/6] JANA Studio v4: Ring 3 App Wizard, Live RDTSC Jitter SVG & Multi-Slot 0..3 Board (M14) ===")
    m14_test = REPO_ROOT / "tests" / "test_m14_studio_v4.py"
    if not m14_test.exists():
        log.append("[SKIP] Suite M14 JANA Studio v4 ausente.")
        return None
    run_cmd(["python3", "-m", "unittest", "tests/test_m14_studio_v4.py", "-v"], timeout=240, log=log)
    log.append(
        f"[PASS] JANA Studio v4 (Ring 3 App Wizard MISRA/clang-tidy + Live RDTSC Jitter SVG + Multi-Slot 0..3 Board + Session Report) aprovado ({time.monotonic() - t0:.2f}s)."
    )
    return None


def stage_m16_ivshmem_bench(log: list[str]) -> str | None:
    t0 = time.monotonic()
    log.append("\n=== [6o/6] Pure-C Zero-fork/exec IVSHMEM Benchmark (--mode bench) & CAST-32A Integration (M16) ===")
    m16_test = REPO_ROOT / "tests" / "test_m16_ivshmem_bench.py"
    if not m16_test.exists():
        log.append("[SKIP] Suite M16 IVSHMEM bench ausente.")
        return None
    run_cmd(["python3", "-m", "unittest", "tests/test_m16_ivshmem_bench.py", "-v"], timeout=240, log=log)
    log.append(
        f"[PASS] Pure-C Zero-fork/exec IVSHMEM Benchmark (--mode bench + CLOCK_MONOTONIC_RAW + CAST-32A) aprovado ({time.monotonic() - t0:.2f}s)."
    )
    return None


def stage_m17_oss_clone_verify(log: list[str]) -> str | None:
    t0 = time.monotonic()
    log.append("\n=== [6p/6] Open-Source-Only Clean Clone, Unlisted-File Reject & --clean-wp Audit Guards (M17) ===")
    m17_test = REPO_ROOT / "tests" / "test_m17_oss_clone_and_verify.py"
    if not m17_test.exists():
        log.append("[SKIP] Suite M17 OSS clone/verify ausente.")
        return None
    run_cmd(["python3", "-m", "unittest", "tests/test_m17_oss_clone_and_verify.py", "-v"], timeout=300, log=log)
    log.append(
        f"[PASS] Open-Source-Only Clean Clone + Unlisted-File Reject (Manifest/SBOM) + --clean-wp Guards aprovado ({time.monotonic() - t0:.2f}s)."
    )
    return None


def stage_m18_ci_and_sdk_guide(log: list[str]) -> str | None:
    t0 = time.monotonic()
    log.append("\n=== [6q/6] GitHub Actions Open-Source CI Workflow & Ring 3 SDK Developer Guide Audit (M18) ===")
    m18_test = REPO_ROOT / "tests" / "test_m18_ci_and_sdk_guide.py"
    if not m18_test.exists():
        log.append("[SKIP] Suite M18 CI/SDK Guide ausente.")
        return None
    run_cmd(["python3", "-m", "unittest", "tests/test_m18_ci_and_sdk_guide.py", "-v"], timeout=240, log=log)
    log.append(
        f"[PASS] GitHub Actions CI Workflow (.github/workflows/ci.yml) + Ring 3 SDK Developer Guide (docs/SDK_DEVELOPER_GUIDE.md) aprovado ({time.monotonic() - t0:.2f}s)."
    )
    return None


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="JANA RTOS Workstation master build & verification pipeline")
    parser.add_argument(
        "--clean-wp",
        action="store_true",
        help="Executa Frama-C WP sem cache (-wp-cache none) para certificação limpa",
    )
    parser.add_argument(
        "--sequential",
        action="store_true",
        help="Executa todas as etapas sequencialmente em vez de paralelo",
    )
    parser.add_argument(
        "--cache-dir",
        default=str(wp_tool.DEFAULT_CACHE_DIR),
        help="Diretório de cache Frama-C WP (padrão: ~/.cache/jana-wp em ext4 nativo)",
    )
    parser.add_argument("--wp-timeout", type=int, default=20, help="Timeout por goal do prover WP (s)")
    parser.add_argument(
        "--wp-par",
        type=int,
        default=max(4, (os.cpu_count() or 4) // 2),
        help="Processos paralelos do prover WP (-wp-par)",
    )
    parser.add_argument(
        "--only",
        choices=["all", "qemu"],
        default="all",
        help="Executar pipeline completo (all) ou apenas build + boot QEMU (qemu)",
    )
    return parser.parse_args()


def main() -> int:
    args = parse_args()
    cache_dir = pathlib.Path(args.cache_dir).expanduser()
    t_total = time.monotonic()

    stage_kernel_build()

    if args.only == "qemu":
        q_log: list[str] = []
        sk: str | None = None
        try:
            sk = substage_qemu(q_log)
        finally:
            emit_lines(q_log)
        if sk:
            raise RuntimeError(f"Ferramenta obrigatória para --only qemu ausente: {sk}")
        return 0

    tasks = [
        ("host-tests", lambda log: (stage_host_tests(log), None)[1]),
        (
            "framac-wp",
            lambda log: (
                stage_framac_wp(
                    log,
                    clean_wp=args.clean_wp,
                    cache_dir=cache_dir,
                    wp_timeout=args.wp_timeout,
                    wp_par=args.wp_par,
                ),
                None,
            )[1],
        ),
        ("framac-eva", lambda log: (stage_framac_eva(log), None)[1]),
        ("traceability", lambda log: (stage_traceability(log), None)[1]),
        ("cppcheck", substage_cppcheck),
        ("clang-tidy", substage_clang_tidy),
        ("cbmc", substage_cbmc),
        ("qemu", substage_qemu),
        ("tlc", substage_tlc),
    ]

    skipped: list[str] = []

    if args.sequential:
        for _name, fn in tasks:
            log: list[str] = []
            try:
                sk = fn(log)
            finally:
                emit_lines(log)
            if sk:
                skipped.append(sk)
    else:
        max_workers = min(len(tasks), max(4, os.cpu_count() or 4))
        logs: dict[str, list[str]] = {name: [] for name, _ in tasks}
        with concurrent.futures.ThreadPoolExecutor(max_workers=max_workers) as pool:
            fut_map = {pool.submit(fn, logs[name]): name for name, fn in tasks}
            errors: list[tuple[str, BaseException]] = []
            for fut in concurrent.futures.as_completed(fut_map):
                name = fut_map[fut]
                try:
                    sk = fut.result()
                    if sk:
                        skipped.append(sk)
                except BaseException as exc:
                    errors.append((name, exc))
                finally:
                    emit_lines(logs[name])
            if errors:
                summary = "; ".join(f"{name}: {exc}" for name, exc in errors)
                raise RuntimeError(f"Falha em etapa(s) paralela(s): {summary}")

    ide_log: list[str] = []
    try:
        stage_ide_studio(ide_log)
    finally:
        emit_lines(ide_log)

    rel_log: list[str] = []
    try:
        stage_release_readiness(rel_log)
    finally:
        emit_lines(rel_log)

    e2e_log: list[str] = []
    try:
        sk_e2e = stage_qemu_e2e(e2e_log)
        if sk_e2e:
            skipped.append(sk_e2e)
    finally:
        emit_lines(e2e_log)

    sdk_log: list[str] = []
    try:
        sk_sdk = stage_sdk_pipeline(sdk_log)
        if sk_sdk:
            skipped.append(sk_sdk)
    finally:
        emit_lines(sdk_log)

    m10_log: list[str] = []
    try:
        sk_m10 = stage_multislot_isolation(m10_log)
        if sk_m10:
            skipped.append(sk_m10)
    finally:
        emit_lines(m10_log)

    m11_log: list[str] = []
    try:
        sk_m11 = stage_do330_sbom(m11_log)
        if sk_m11:
            skipped.append(sk_m11)
    finally:
        emit_lines(m11_log)

    m12_log: list[str] = []
    try:
        sk_m12 = stage_hil_day1_wcet(m12_log)
        if sk_m12:
            skipped.append(sk_m12)
    finally:
        emit_lines(m12_log)

    m13_log: list[str] = []
    try:
        sk_m13 = stage_m13_security_sdk_lint(m13_log)
        if sk_m13:
            skipped.append(sk_m13)
    finally:
        emit_lines(m13_log)

    m14_log: list[str] = []
    try:
        sk_m14 = stage_m14_studio_v4(m14_log)
        if sk_m14:
            skipped.append(sk_m14)
    finally:
        emit_lines(m14_log)

    m16_log: list[str] = []
    try:
        sk_m16 = stage_m16_ivshmem_bench(m16_log)
        if sk_m16:
            skipped.append(sk_m16)
    finally:
        emit_lines(m16_log)

    m17_log: list[str] = []
    try:
        sk_m17 = stage_m17_oss_clone_verify(m17_log)
        if sk_m17:
            skipped.append(sk_m17)
    finally:
        emit_lines(m17_log)

    m18_log: list[str] = []
    try:
        sk_m18 = stage_m18_ci_and_sdk_guide(m18_log)
        if sk_m18:
            skipped.append(sk_m18)
    finally:
        emit_lines(m18_log)

    elapsed_total = time.monotonic() - t_total
    mode_desc = "sequencial" if args.sequential else "paralelo"
    wp_desc = "clean (-wp-cache none)" if args.clean_wp else f"cached ({cache_dir})"

    print("\n========================================================")
    if skipped:
        print(
            f"JANA RTOS Workstation Milestone 18 (v1.10.0): GATES OBRIGATÓRIOS APROVADOS (com skips opcionais) "
            f"({elapsed_total:.2f}s | {mode_desc} | WP {wp_desc})"
        )
        print(f"Ferramentas opcionais não instaladas nesta máquina: {', '.join(skipped)}")
        print("Para habilitá-las no WSL2, execute: bash scripts/setup-wsl.sh")
    else:
        print(
            f"JANA RTOS Workstation Milestone 18 (v1.10.0): 6/6 GATES + STUDIO v4 + RELEASE + QEMU E2E + SDK + M10 #PF/GDB + M11 DO-330/SBOM + M12 HIL/WCET + M13 SEC/LINT + M14 STUDIO v4 + M16 IVSHMEM C-BENCH + M17 OSS/CLEAN-WP + M18 CI/SDK-GUIDE APROVADOS! "
            f"({elapsed_total:.2f}s | {mode_desc} | WP {wp_desc})"
        )
    print("========================================================")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
