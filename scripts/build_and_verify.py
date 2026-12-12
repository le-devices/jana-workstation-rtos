#!/usr/bin/env python3
"""
JANA RTOS - Pipeline Mestre de Build e Verificação (Milestone 1).
@req HLR-TSP-SPACE-005
SPDX-License-Identifier: Apache-2.0

Suporta dois modos automaticamente:
  - Modo Open Source (sem pasta certification/): compila kernel ELF64, executa testes + gcov,
    prova contratos ACSL via Frama-C WP (+ Z3) e valida boot QEMU (se instalado).
  - Modo Certificação (com pasta certification/): executa também Frama-C EVA, auditoria de
    rastreabilidade bidirecional, MISRA cppcheck, CBMC e TLC.
"""

from __future__ import annotations

import pathlib
import re
import shutil
import subprocess
import sys

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
CERT_ROOT = REPO_ROOT / "certification"
BUILD_DIR = REPO_ROOT / "build"
OBJ_DIR = BUILD_DIR / "obj"
HOST_DIR = BUILD_DIR / "host"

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

KERNEL_C_SOURCES = [
    "kernel/tsp_sched.c",
    "kernel/mc_sched.c",
    "kernel/kmain.c",
    "posix/posix_time.c",
    "posix/posix_io.c",
    "posix/posix_api.c",
    "drivers/vuart.c",
]


def run_cmd(cmd: list[str], cwd: pathlib.Path = REPO_ROOT, check: bool = True, timeout: int = 180) -> subprocess.CompletedProcess[str]:
    print(f"$ {' '.join(cmd)}")
    proc = subprocess.run(cmd, cwd=str(cwd), text=True, capture_output=True, timeout=timeout)
    if proc.stdout:
        print(proc.stdout.rstrip())
    if proc.stderr:
        print(proc.stderr.rstrip(), file=sys.stderr)
    if check and proc.returncode != 0:
        raise RuntimeError(f"Comando falhou (exit={proc.returncode}): {' '.join(cmd)}")
    return proc


def find_framac() -> str:
    found = shutil.which("frama-c")
    if found:
        return found
    local_fc = pathlib.Path.home() / ".local" / "bin" / "frama-c"
    if local_fc.exists():
        return str(local_fc)
    raise RuntimeError("frama-c não encontrado no PATH nem em ~/.local/bin/frama-c")


def stage_kernel_build() -> None:
    print("\n=== [1/6] Build Kernel Freestanding x86_64 (ELF64 + POSIX + TSP) ===")
    OBJ_DIR.mkdir(parents=True, exist_ok=True)
    objs: list[str] = []

    boot_obj = OBJ_DIR / "boot.o"
    run_cmd(["as", "--64", str(REPO_ROOT / "arch/x86_64/boot.S"), "-o", str(boot_obj)])
    objs.append(str(boot_obj))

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

    print("[PASS] Kernel x86_64 ELF64 compilado, W^X válido, 0 instruções SSE/FPU, PVH/Multiboot presente, 0 símbolos indefinidos.")


def stage_host_tests() -> None:
    print("\n=== [2/6] Testes Unitários no Host + Cobertura gcov ===")
    HOST_DIR.mkdir(parents=True, exist_ok=True)
    for f in HOST_DIR.glob("*"):
        f.unlink()

    test_bin = HOST_DIR / "test_tsp_sched"
    cmd = [
        "gcc",
        *COMMON_WARNINGS,
        "-fprofile-arcs",
        "-ftest-coverage",
        "-Iinclude",
        "kernel/tsp_sched.c",
        "kernel/mc_sched.c",
        "posix/posix_time.c",
        "tests/test_tsp_sched.c",
        "-o",
        str(test_bin),
    ]
    run_cmd(cmd)
    run_cmd([str(test_bin)])

    for src in ["tsp_sched.c", "mc_sched.c", "posix_time.c"]:
        gcda = HOST_DIR / f"test_tsp_sched-{pathlib.Path(src).stem}.gcda"
        gcov_proc = run_cmd(["gcov", "-b", str(gcda)], cwd=REPO_ROOT)
        coverage_pct: float | None = None
        for line in gcov_proc.stdout.splitlines():
            if "Lines executed:" in line:
                m = re.search(r"Lines executed:([0-9.]+)%", line)
                if m:
                    coverage_pct = float(m.group(1))
                    if coverage_pct < 95.0:
                        raise RuntimeError(f"Cobertura insuficiente em {src}: {line}")
        if coverage_pct is None:
            raise RuntimeError(f"gcov não reportou 'Lines executed:' para {src}!")
    for gcov_file in REPO_ROOT.glob("*.gcov"):
        gcov_file.replace(HOST_DIR / gcov_file.name)

    print("[PASS] Testes unitários e cobertura gcov (>=95%) aprovados.")


def stage_framac_wp() -> None:
    print("\n=== [3/6] Prova Dedutiva Frama-C WP + Z3 (-wp-rte) ===")
    proc = run_cmd(
        [
            find_framac(),
            "-wp",
            "-wp-model",
            "Typed+ref",
            "-wp-rte",
            "-wp-prover",
            "z3",
            "-wp-timeout",
            "15",
            "-wp-split",
            "-wp-split-cnf",
            "4",
            "-cpp-extra-args=-Iinclude",
            "kernel/tsp_sched.c",
            "kernel/mc_sched.c",
            "posix/posix_time.c",
        ],
        timeout=180,
    )
    m = re.search(r"Proved goals:\s*(\d+)\s*/\s*(\d+)", proc.stdout)
    if not m:
        raise RuntimeError("Não foi possível ler o resumo 'Proved goals' do Frama-C WP.")
    proved, total = int(m.group(1)), int(m.group(2))
    if total == 0 or proved != total:
        raise RuntimeError(f"Frama-C WP não provou todas as obrigações: {proved}/{total}")
    print(f"[PASS] Frama-C WP provou {proved}/{total} obrigações de prova (100%).")


def stage_framac_eva() -> None:
    print("\n=== [4/6] Interpretação Abstrata Frama-C EVA ===")
    eva_entry = CERT_ROOT / "verification" / "framac" / "eva_entry.c"
    if not eva_entry.exists():
        print("[SKIP] Pacote certification/ ausente (modo open source público).")
        return

    proc = run_cmd(
        [
            find_framac(),
            "-eva",
            "-eva-precision",
            "3",
            "-cpp-extra-args=-Iinclude",
            "kernel/tsp_sched.c",
            "kernel/mc_sched.c",
            "posix/posix_time.c",
            str(eva_entry),
        ]
    )
    if "0 alarms generated by the analysis" not in proc.stdout:
        raise RuntimeError("Frama-C EVA reportou alarmes ou não concluiu com 0 alarmes!")
    print("[PASS] Frama-C EVA concluiu com 0 alarmes.")


def stage_traceability() -> None:
    print("\n=== [5/6] Verificação de Rastreabilidade Bidirecional ===")
    trace_script = CERT_ROOT / "scripts" / "check_traceability.py"
    if not trace_script.exists():
        print("[SKIP] Pacote certification/ ausente (modo open source público).")
        return
    run_cmd(["python3", str(trace_script)])


def stage_optional_tools() -> list[str]:
    print("\n=== [6/6] Ferramentas Complementares (se instaladas) ===")
    skipped: list[str] = []

    misra_json = CERT_ROOT / "verification" / "misra" / "misra.json"
    misra_suppr = CERT_ROOT / "verification" / "misra" / "cppcheck_suppressions.txt"
    if misra_json.exists() and shutil.which("cppcheck"):
        run_cmd(
            [
                "cppcheck",
                "--enable=all",
                "--std=c11",
                "--platform=unix64",
                "--inline-suppr",
                f"--suppressions-list={misra_suppr}",
                f"--addon={misra_json}",
                "--error-exitcode=1",
                "-Iinclude",
                "-Iarch/x86_64",
                "kernel/tsp_sched.c",
                "kernel/mc_sched.c",
                "posix/posix_time.c",
                "posix/posix_io.c",
                "drivers/vuart.c",
            ]
        )
    elif misra_json.exists():
        print("[SKIP] cppcheck não instalado (instale via: bash scripts/setup-wsl.sh)")
        skipped.append("cppcheck")

    if shutil.which("clang-tidy"):
        run_cmd(
            [
                "clang-tidy",
                "kernel/tsp_sched.c",
                "kernel/mc_sched.c",
                "posix/posix_time.c",
                "posix/posix_io.c",
                "drivers/vuart.c",
                "--",
                "-std=c11",
                "-Iinclude",
                "-Iarch/x86_64",
            ]
        )
    else:
        print("[SKIP] clang-tidy não instalado (instale via: bash scripts/setup-wsl.sh)")
        skipped.append("clang-tidy")

    cbmc_harness = CERT_ROOT / "verification" / "cbmc" / "tsp_sched_harness.c"
    if cbmc_harness.exists() and shutil.which("cbmc"):
        run_cmd(
            [
                "cbmc",
                "-DCBMC",
                "--bounds-check",
                "--pointer-check",
                "--signed-overflow-check",
                "--unsigned-overflow-check",
                "--div-by-zero-check",
                "-Iinclude",
                "kernel/tsp_sched.c",
                "kernel/mc_sched.c",
                "posix/posix_time.c",
                str(cbmc_harness),
            ]
        )
    elif cbmc_harness.exists():
        print("[SKIP] cbmc não instalado (instale via: bash scripts/setup-wsl.sh)")
        skipped.append("cbmc")

    if shutil.which("qemu-system-x86_64"):
        qemu_elf = BUILD_DIR / "jana-rtos-qemu.elf"
        qemu_kmain_obj = OBJ_DIR / "kmain_qemu.o"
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
            ]
        )
        objs = [
            str(OBJ_DIR / "boot.o"),
            str(OBJ_DIR / "tsp_sched.o"),
            str(OBJ_DIR / "mc_sched.o"),
            str(qemu_kmain_obj),
            str(OBJ_DIR / "posix_time.o"),
            str(OBJ_DIR / "posix_io.o"),
            str(OBJ_DIR / "posix_api.o"),
            str(OBJ_DIR / "vuart.o"),
        ]
        run_cmd(["ld", "-m", "elf_x86_64", "-T", "arch/x86_64/linker.ld", "-nostdlib", "-o", str(qemu_elf), *objs])
        qproc = run_cmd(
            [
                "qemu-system-x86_64",
                "-kernel",
                str(qemu_elf),
                "-nographic",
                "-no-reboot",
                "-serial",
                "stdio",
                "-device",
                "isa-debug-exit,iobase=0xf4,iosize=0x04",
            ],
            check=False,
            timeout=15,
        )
        if "[JANA] SELFTEST PASS" not in qproc.stdout:
            raise RuntimeError("QEMU não imprimiu '[JANA] SELFTEST PASS' na serial!")
    else:
        print("[SKIP] qemu-system-x86_64 não instalado (instale via: bash scripts/setup-wsl.sh)")
        skipped.append("qemu-system-x86_64")

    tla_jar = REPO_ROOT / "tools/tla/tla2tools.jar"
    tla_specs = [
        ("TspScheduler.tla", "TspScheduler.cfg"),
        ("MulticoreTspScheduler.tla", "MulticoreTspScheduler.cfg"),
    ]
    if shutil.which("java") and tla_jar.exists():
        for spec_name, cfg_name in tla_specs:
            tla_spec = CERT_ROOT / "specs" / "tla" / spec_name
            tla_cfg = CERT_ROOT / "specs" / "tla" / cfg_name
            if tla_spec.exists():
                run_cmd(["java", "-cp", str(tla_jar), "tlc2.TLC", "-config", str(tla_cfg), str(tla_spec)])
    elif (CERT_ROOT / "specs" / "tla" / "TspScheduler.tla").exists():
        print("[SKIP] java/tla2tools.jar não encontrado (instale via: bash scripts/setup-wsl.sh)")
        skipped.append("tlc")

    return skipped


def main() -> int:
    stage_kernel_build()
    stage_host_tests()
    stage_framac_wp()
    stage_framac_eva()
    stage_traceability()
    skipped = stage_optional_tools()

    print("\n========================================================")
    print("JANA RTOS Milestone 1: GATES OBRIGATÓRIOS APROVADOS!")
    if skipped:
        print(f"Ferramentas opcionais não instaladas nesta máquina: {', '.join(skipped)}")
        print("Para habilitá-las no WSL2, execute: bash scripts/setup-wsl.sh")
    print("========================================================")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
