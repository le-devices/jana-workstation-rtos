#!/usr/bin/env python3
"""
JANA RTOS - Ferramenta de Diagnóstico e Aceleração de Provas Formais (Frama-C WP + Z3).
@req HLR-SAFE-002
SPDX-License-Identifier: Apache-2.0

Recursos:
  - Execução focada por arquivo/função/propriedade/behavior com -wp-report-json.
  - Resumo estruturado por função e propriedade (proved, Qed, Z3, timeouts, slowest).
  - Modo paralelo por função (--parallel-fcts) para acelerar ciclos iterativos de prova.
  - Inspeção automática de obrigações de prova falhas (--inspect-failed) exibindo VCs exatas.
"""

from __future__ import annotations

import argparse
import collections
import concurrent.futures
import json
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile
import time

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
DEFAULT_SOURCES = [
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
DEFAULT_CACHE_DIR = pathlib.Path.home() / ".cache" / "jana-wp"
PROVER_PRIORITY = ("z3", "cvc5", "cvc4", "alt-ergo")


def find_framac() -> str:
    found = shutil.which("frama-c")
    if found:
        return found
    local_fc = pathlib.Path.home() / ".local" / "bin" / "frama-c"
    if local_fc.exists():
        return str(local_fc)
    raise RuntimeError("frama-c não encontrado no PATH nem em ~/.local/bin/frama-c")


def detect_wp_provers(framac: str) -> list[str]:
    proc = subprocess.run(
        [framac, "-wp-list-provers"],
        cwd=str(REPO_ROOT),
        text=True,
        capture_output=True,
    )
    if proc.returncode != 0:
        return ["z3"]
    detected: set[str] = set()
    for line in (proc.stdout + "\n" + proc.stderr).splitlines():
        for token in re.findall(r"\(([a-zA-Z0-9_.-]+)\)", line):
            low = token.lower()
            if low in PROVER_PRIORITY:
                detected.add(low)
    ordered = [p for p in PROVER_PRIORITY if p in detected]
    return ordered if ordered else ["z3"]


def build_wp_cmd(
    framac: str,
    files: list[str],
    timeout: int,
    par: int,
    split_cnf: int,
    cache_mode: str,
    cache_dir: pathlib.Path | None = DEFAULT_CACHE_DIR,
    provers: list[str] | None = None,
    report_json: pathlib.Path | None = None,
    fcts: list[str] | None = None,
    props: list[str] | None = None,
    bhvs: list[str] | None = None,
    print_vcs: bool = False,
    wp_status: bool = False,
    extra_args: list[str] | None = None,
) -> list[str]:
    prover_list = provers if provers else ["z3"]
    cmd = [
        framac,
        "-wp",
        "-wp-model",
        "Typed+ref",
        "-wp-rte",
        "-wp-prover",
        ",".join(prover_list),
        "-wp-timeout",
        str(timeout),
        "-wp-par",
        str(par),
        "-wp-cache",
        cache_mode,
        "-cpp-extra-args=-Iinclude",
    ]
    if cache_mode != "none" and cache_dir is not None:
        cache_dir.mkdir(parents=True, exist_ok=True)
        cmd.extend(["-wp-cache-dir", str(cache_dir)])
    if split_cnf >= 0:
        cmd.extend(["-wp-split", "-wp-split-cnf", str(split_cnf)])
    if fcts:
        cmd.extend(["-wp-fct", ",".join(fcts)])
    if props:
        cmd.extend(["-wp-prop", ",".join(props)])
    if bhvs:
        cmd.extend(["-wp-bhv", ",".join(bhvs)])
    if not print_vcs:
        cmd.append("-wp-no-print")
    if wp_status:
        cmd.append("-wp-status")
    if report_json is not None:
        cmd.extend(["-wp-report-json", str(report_json)])
    if extra_args:
        cmd.extend(extra_args)
    cmd.extend(files)
    return cmd


def run_wp_json(
    framac: str,
    files: list[str],
    timeout: int,
    par: int,
    split_cnf: int,
    cache_mode: str,
    cache_dir: pathlib.Path | None = DEFAULT_CACHE_DIR,
    provers: list[str] | None = None,
    fcts: list[str] | None = None,
    props: list[str] | None = None,
    bhvs: list[str] | None = None,
    extra_args: list[str] | None = None,
) -> tuple[list[dict], float, subprocess.CompletedProcess[str]]:
    with tempfile.TemporaryDirectory(prefix="jana_wp_") as tmpdir:
        rep_path = pathlib.Path(tmpdir) / "report.json"
        cmd = build_wp_cmd(
            framac=framac,
            files=files,
            timeout=timeout,
            par=par,
            split_cnf=split_cnf,
            cache_mode=cache_mode,
            cache_dir=cache_dir,
            provers=provers,
            report_json=rep_path,
            fcts=fcts,
            props=props,
            bhvs=bhvs,
            print_vcs=False,
            extra_args=extra_args,
        )
        t0 = time.monotonic()
        proc = subprocess.run(cmd, cwd=str(REPO_ROOT), text=True, capture_output=True)
        elapsed = time.monotonic() - t0
        if not rep_path.exists():
            raise RuntimeError(
                f"Frama-C WP não gerou {rep_path} (exit={proc.returncode}):\n"
                f"{proc.stdout}\n{proc.stderr}"
            )
        data = json.loads(rep_path.read_text(encoding="utf-8"))
        return data, elapsed, proc


def summarize_goals(goals: list[dict], elapsed: float, show_slowest: int) -> int:
    total = len(goals)
    passed = sum(1 for g in goals if g.get("passed"))
    failed = [g for g in goals if not g.get("passed")]

    by_fct: dict[str, list[dict]] = collections.defaultdict(list)
    slowest: list[tuple[float, str, str, str]] = []

    for g in goals:
        fct = g.get("function") or "<global>"
        by_fct[fct].append(g)
        prover_time = 0.0
        prover_name = "none"
        for p in g.get("provers", []):
            prover_time += float(p.get("time", 0.0))
            if p.get("success"):
                prover_name = p.get("prover", prover_name)
        slowest.append((prover_time, fct, g.get("property", ""), g.get("goal", "")))

    print(f"[WP-TOOL] Goals: {passed}/{total} proved | Failed: {len(failed)} | Elapsed: {elapsed:.2f}s")
    print("\n--- Por Função ---")
    for fct in sorted(by_fct):
        f_goals = by_fct[fct]
        f_pass = sum(1 for g in f_goals if g.get("passed"))
        f_fail = len(f_goals) - f_pass
        marker = "OK  " if f_fail == 0 else "FAIL"
        print(f"  [{marker}] {fct:<42} {f_pass:4d}/{len(f_goals):4d} (fail={f_fail})")

    if failed:
        print("\n--- Propriedades Não Provadas (agrupadas) ---")
        by_prop: dict[tuple[str, str], list[dict]] = collections.defaultdict(list)
        for g in failed:
            by_prop[(g.get("function") or "<global>", g.get("property") or "<unknown>")].append(g)
        for (fct, prop), items in sorted(by_prop.items()):
            verdicts = collections.Counter(i.get("verdict", "?") for i in items)
            v_str = ", ".join(f"{k}:{v}" for k, v in sorted(verdicts.items()))
            sample = ", ".join(i.get("goal", "") for i in items[:3])
            suffix = f" (+{len(items) - 3} more)" if len(items) > 3 else ""
            print(f"  * {fct} :: {prop} [{len(items)} goals: {v_str}]")
            print(f"      samples: {sample}{suffix}")

    if show_slowest > 0 and slowest:
        print(f"\n--- Top {show_slowest} Goals Mais Lentos ---")
        for t, fct, prop, goal in sorted(slowest, reverse=True)[:show_slowest]:
            print(f"  {t:6.3f}s | {fct} | {prop} | {goal}")

    return 0 if not failed else 1


def inspect_failed_goals(
    framac: str,
    files: list[str],
    goals: list[dict],
    timeout: int,
    par: int,
    split_cnf: int,
    cache_mode: str,
    cache_dir: pathlib.Path | None,
    provers: list[str] | None,
    max_inspect: int,
) -> None:
    failed = [g for g in goals if not g.get("passed")]
    if not failed:
        return

    grouped: dict[tuple[str, str | None, str], list[str]] = collections.defaultdict(list)
    for g in failed:
        fct = g.get("function")
        prop = g.get("property") or ""
        if not fct or not prop:
            continue
        bhv: str | None = None
        prop_cat = "@ensures"
        rest = prop[len(fct) + 1 :] if prop.startswith(fct + "_") else prop
        for cat in ("ensures", "assert", "requires", "assigns", "invariant", "variant", "exits", "terminates"):
            if rest == cat or rest.startswith(cat + "_"):
                prop_cat = "@" + cat
                break
            marker = "_" + cat
            idx = rest.find(marker)
            if idx > 0 and (len(rest) == idx + len(marker) or rest[idx + len(marker)] == "_"):
                bhv = rest[:idx]
                prop_cat = "@" + cat
                break
        key = (fct, bhv, prop_cat)
        if prop not in grouped[key]:
            grouped[key].append(prop)

    print(f"\n=== Inspeção de VCs Falhas (até {max_inspect} goals) ===")
    shown = 0
    for (fct, bhv, prop_cat), _props in sorted(grouped.items(), key=lambda kv: (kv[0][0], kv[0][1] or "", kv[0][2])):
        if shown >= max_inspect:
            return
        cmd = build_wp_cmd(
            framac=framac,
            files=files,
            timeout=min(timeout, 2),
            par=par,
            split_cnf=split_cnf,
            cache_mode=cache_mode,
            cache_dir=cache_dir,
            provers=provers,
            fcts=[fct],
            props=[prop_cat],
            bhvs=[bhv] if bhv else None,
            print_vcs=True,
            wp_status=True,
        )
        proc = subprocess.run(cmd, cwd=str(REPO_ROOT), text=True, capture_output=True)
        blocks = proc.stdout.split("-" * 60)
        for blk in blocks:
            if "Prove:" in blk and ("Timeout" in blk or "Unknown" in blk):
                print("-" * 60)
                print(blk.strip())
                shown += 1
                if shown >= max_inspect:
                    return


def discover_functions(framac: str, files: list[str]) -> list[str]:
    del framac
    keywords = {"if", "for", "while", "switch", "else", "do", "sizeof", "return"}
    fn_re = re.compile(
        r"^(?:static\s+)?(?:inline\s+)?[a-zA-Z_][a-zA-Z0-9_\s\*]*?\b([a-zA-Z_][a-zA-Z0-9_]*)\s*\([^;{]*\)\s*\{",
        re.MULTILINE,
    )
    fcts: set[str] = set()
    for rel in files:
        p = REPO_ROOT / rel
        if not p.exists():
            continue
        src = p.read_text(encoding="utf-8")
        src = re.sub(r"/\*.*?\*/", "", src, flags=re.DOTALL)
        src = re.sub(r"//.*", "", src)
        for m in fn_re.finditer(src):
            name = m.group(1)
            if name not in keywords:
                fcts.add(name)
    return sorted(fcts)


def run_parallel_fcts(
    framac: str,
    files: list[str],
    timeout: int,
    par_per_worker: int,
    workers: int,
    split_cnf: int,
    cache_mode: str,
    cache_dir: pathlib.Path | None = DEFAULT_CACHE_DIR,
    provers: list[str] | None = None,
) -> tuple[list[dict], float]:
    fcts = discover_functions(framac, files)
    t0 = time.monotonic()
    all_goals: list[dict] = []

    with concurrent.futures.ThreadPoolExecutor(max_workers=workers) as pool:
        futs = {
            pool.submit(
                run_wp_json,
                framac,
                files,
                timeout,
                par_per_worker,
                split_cnf,
                cache_mode,
                cache_dir,
                provers,
                [fct],
            ): fct
            for fct in fcts
        }
        for fut in concurrent.futures.as_completed(futs):
            goals, _, _ = fut.result()
            all_goals.extend(goals)

    return all_goals, time.monotonic() - t0


def normalize_repo_path(raw_file: str | None) -> str:
    if not raw_file:
        return ""
    p = pathlib.Path(raw_file)
    try:
        return str(p.resolve().relative_to(REPO_ROOT.resolve())).replace("\\", "/")
    except ValueError:
        return str(raw_file).replace("\\", "/")


def build_json_report(
    goals: list[dict],
    elapsed: float,
    provers: list[str],
    cache_mode: str,
    show_slowest: int,
) -> dict:
    total = len(goals)
    passed = sum(1 for g in goals if g.get("passed"))
    failed_list = [g for g in goals if not g.get("passed")]

    by_file_acc: dict[str, dict[str, int]] = {}
    by_fct_acc: dict[tuple[str, str], dict[str, int]] = {}
    normalized_goals: list[dict] = []
    slowest: list[dict] = []

    for g in goals:
        fct = g.get("function") or "<global>"
        rel_file = normalize_repo_path(g.get("file"))
        line = g.get("line")
        is_ok = bool(g.get("passed"))

        f_entry = by_file_acc.setdefault(rel_file or "<unknown>", {"total": 0, "proved": 0, "failed": 0})
        f_entry["total"] += 1
        f_entry["proved" if is_ok else "failed"] += 1

        fn_entry = by_fct_acc.setdefault((rel_file, fct), {"total": 0, "proved": 0, "failed": 0})
        fn_entry["total"] += 1
        fn_entry["proved" if is_ok else "failed"] += 1

        prover_time = 0.0
        prover_name = "none"
        for p in g.get("provers", []):
            prover_time += float(p.get("time", 0.0))
            if p.get("success"):
                prover_name = p.get("prover", prover_name)

        norm = {
            "file": rel_file,
            "line": line,
            "function": fct,
            "property": g.get("property", ""),
            "goal": g.get("goal", ""),
            "passed": is_ok,
            "verdict": g.get("verdict", ""),
            "prover": prover_name,
            "time_s": round(prover_time, 4),
        }
        normalized_goals.append(norm)
        slowest.append(
            {
                "time_s": round(prover_time, 4),
                "prover": prover_name,
                "function": fct,
                "file": rel_file,
                "line": line,
                "property": g.get("property", ""),
                "goal": g.get("goal", ""),
            }
        )

    by_function = [
        {
            "file": f_path,
            "function": fct,
            "total": stats["total"],
            "proved": stats["proved"],
            "failed": stats["failed"],
            "status": "OK" if stats["failed"] == 0 else "FAIL",
        }
        for (f_path, fct), stats in sorted(by_fct_acc.items(), key=lambda kv: (kv[0][1], kv[0][0]))
    ]

    failed_goals = [
        {
            "file": normalize_repo_path(g.get("file")),
            "line": g.get("line"),
            "function": g.get("function") or "<global>",
            "property": g.get("property", ""),
            "goal": g.get("goal", ""),
            "verdict": g.get("verdict", "?"),
        }
        for g in failed_list
    ]

    slowest_sorted = sorted(slowest, key=lambda x: x["time_s"], reverse=True)
    if show_slowest > 0:
        slowest_sorted = slowest_sorted[:show_slowest]
    else:
        slowest_sorted = []

    return {
        "tool": "frama-c-wp",
        "provers": provers,
        "cache_mode": cache_mode,
        "elapsed_s": round(elapsed, 3),
        "summary": {
            "total": total,
            "proved": passed,
            "failed": len(failed_list),
            "passed": len(failed_list) == 0 and total > 0,
        },
        "by_file": dict(sorted(by_file_acc.items())),
        "by_function": by_function,
        "failed_goals": failed_goals,
        "slowest_goals": slowest_sorted,
        "goals": normalized_goals,
    }


def run_per_file(
    framac: str,
    files: list[str],
    timeout: int,
    par_per_worker: int,
    workers: int,
    split_cnf: int,
    cache_mode: str,
    cache_dir: pathlib.Path | None = DEFAULT_CACHE_DIR,
    provers: list[str] | None = None,
    quiet: bool = False,
) -> tuple[list[dict], float, dict[str, list[dict]]]:
    t0 = time.monotonic()
    all_goals: list[dict] = []
    by_file: dict[str, list[dict]] = {}

    def verify_file(rel: str) -> tuple[str, list[dict], float]:
        goals, f_elapsed, _ = run_wp_json(
            framac=framac,
            files=[rel],
            timeout=timeout,
            par=par_per_worker,
            split_cnf=split_cnf,
            cache_mode=cache_mode,
            cache_dir=cache_dir,
            provers=provers,
        )
        return rel, goals, f_elapsed

    with concurrent.futures.ThreadPoolExecutor(max_workers=workers) as pool:
        for rel, goals, f_elapsed in pool.map(verify_file, files):
            passed = sum(1 for g in goals if g.get("passed"))
            if not quiet:
                print(f"[WP-MOD] {rel:<24} {passed:4d}/{len(goals):4d} proved ({f_elapsed:.2f}s)")
            all_goals.extend(goals)
            by_file[rel] = goals

    return all_goals, time.monotonic() - t0, by_file


def main() -> int:
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(line_buffering=True)
    parser = argparse.ArgumentParser(description="Frama-C WP diagnostic & acceleration tool")
    parser.add_argument("files", nargs="*", default=DEFAULT_SOURCES, help="Arquivos C para analisar")
    parser.add_argument("--fct", action="append", default=[], help="Filtrar função (pode repetir)")
    parser.add_argument("--prop", action="append", default=[], help="Filtrar propriedade -wp-prop")
    parser.add_argument("--bhv", action="append", default=[], help="Filtrar behavior -wp-bhv")
    parser.add_argument("--timeout", type=int, default=20, help="Timeout Z3 por goal (s)")
    parser.add_argument(
        "--par",
        type=int,
        default=max(4, (os.cpu_count() or 4) // 2),
        help="Processos de prover paralelos (padrão: núcleos físicos estimados)",
    )
    parser.add_argument("--split-cnf", type=int, default=4, help="-wp-split-cnf N (-1 desabilita split)")
    parser.add_argument("--prover", default="auto", help="Provers WP (auto ou lista separada por vírgula)")
    parser.add_argument("--cache", default="update", help="Modo -wp-cache (update/replay/none/rebuild)")
    parser.add_argument("--cache-dir", default=str(DEFAULT_CACHE_DIR), help="Diretório de cache WP em ext4 nativo")
    parser.add_argument("--clean", action="store_true", help="Executar prova sem cache (-wp-cache none)")
    parser.add_argument("--slowest", type=int, default=10, help="Mostrar N goals mais lentos")
    parser.add_argument("--inspect-failed", type=int, default=0, metavar="N", help="Imprimir até N VCs falhas")
    parser.add_argument(
        "--parallel-fcts",
        type=int,
        default=0,
        metavar="WORKERS",
        help="Executar funções em paralelo com N workers Frama-C",
    )
    parser.add_argument(
        "--single-session",
        action="store_true",
        help="Forçar todos os arquivos em uma única instância Frama-C (maior consumo de RAM)",
    )
    parser.add_argument(
        "--json",
        action="store_true",
        help="Emitir diagnóstico estruturado em JSON (consumido pelo JANA Studio)",
    )
    args = parser.parse_args()

    framac = find_framac()
    provers = detect_wp_provers(framac) if args.prover == "auto" else [p.strip() for p in args.prover.split(",") if p.strip()]
    cache_mode = "none" if args.clean else args.cache
    cache_dir = pathlib.Path(args.cache_dir).expanduser() if cache_mode != "none" else None
    cache_info = f"{cache_mode} ({cache_dir})" if cache_dir is not None else "none (uncached)"
    if not args.json:
        print(f"[WP-TOOL] Provers: {','.join(provers)} | par={args.par} | cache={cache_info}")

    by_file: dict[str, list[dict]] | None = None
    if args.parallel_fcts > 0 and not args.fct and not args.prop and not args.bhv:
        goals, elapsed = run_parallel_fcts(
            framac=framac,
            files=args.files,
            timeout=args.timeout,
            par_per_worker=max(2, args.par // args.parallel_fcts),
            workers=args.parallel_fcts,
            split_cnf=args.split_cnf,
            cache_mode=cache_mode,
            cache_dir=cache_dir,
            provers=provers,
        )
    elif len(args.files) > 1 and not args.single_session and not args.fct and not args.prop and not args.bhv:
        file_workers = min(2, len(args.files))
        goals, elapsed, by_file = run_per_file(
            framac=framac,
            files=args.files,
            timeout=args.timeout,
            par_per_worker=max(2, args.par // file_workers),
            workers=file_workers,
            split_cnf=args.split_cnf,
            cache_mode=cache_mode,
            cache_dir=cache_dir,
            provers=provers,
            quiet=args.json,
        )
    else:
        goals, elapsed, _ = run_wp_json(
            framac=framac,
            files=args.files,
            timeout=args.timeout,
            par=args.par,
            split_cnf=args.split_cnf,
            cache_mode=cache_mode,
            cache_dir=cache_dir,
            provers=provers,
            fcts=args.fct or None,
            props=args.prop or None,
            bhvs=args.bhv or None,
        )

    if args.json:
        report = build_json_report(goals, elapsed, provers, cache_mode, args.slowest)
        print(json.dumps(report, indent=2))
        return 0 if report["summary"]["passed"] else 1

    rc = summarize_goals(goals, elapsed, args.slowest)
    if args.inspect_failed > 0 and rc != 0:
        if by_file is not None:
            for rel, f_goals in by_file.items():
                if any(not g.get("passed") for g in f_goals):
                    inspect_failed_goals(
                        framac=framac,
                        files=[rel],
                        goals=f_goals,
                        timeout=args.timeout,
                        par=args.par,
                        split_cnf=args.split_cnf,
                        cache_mode=cache_mode,
                        cache_dir=cache_dir,
                        provers=provers,
                        max_inspect=args.inspect_failed,
                    )
        else:
            inspect_failed_goals(
                framac=framac,
                files=args.files,
                goals=goals,
                timeout=args.timeout,
                par=args.par,
                split_cnf=args.split_cnf,
                cache_mode=cache_mode,
                cache_dir=cache_dir,
                provers=provers,
                max_inspect=args.inspect_failed,
            )
    return rc


if __name__ == "__main__":
    raise SystemExit(main())
