<!-- SPDX-License-Identifier: Apache-2.0 -->
# JANA RTOS Workstation — Engineering, Formal Verification & Build Guardrails

This file codifies hard-won lessons and non-negotiable architectural invariants for **JANA RTOS Workstation** (`x86_64`, POSIX, Multicore TSP) so every agent and developer achieves fast feedback loops **without sacrificing safety, runtime performance, or robustness**.

---

## 0. Primary Architectural Pillars (Non-Negotiable)

- **Separation Microkernel primary architecture:** Keep the Ring 0 TCB minimal — strictly TSP/multicore scheduling, PML4/CR3 address-space switching, interrupt/LAPIC routing, static capability-gated IPC, and Health Monitor. Isolate applications, POSIX services, and device drivers (`vuart`, PCI/`ivshmem`) into unprivileged Ring 3 partitions (enforced progressively from M2+ while preserving strict module boundaries in M1).
- **Absolute prohibition of dynamic memory allocation:** `malloc`, `calloc`, `realloc`, `free`, `sbrk`, `alloca`, dynamic heaps, and VLAs are **strictly forbidden in ALL phases** (boot and runtime), in both the microkernel and critical partitions. Every buffer, state struct, stack, and IPC channel must be statically sized and pre-allocated.
- **Extreme isolation between applications:** Enforce strictly disjoint per-partition PML4 address spaces (`NX`, `SMEP`, `SMAP`), zero implicit shared mutable memory by default, static capability-checked directional IPC only, register/FPU/TLB (`CR3`/PCID) sanitization on partition switch, and hardware cache/core isolation (Intel CAT + 64-byte cache-line alignment).
- **Isolated Ring 3 Maintenance Shell (M2+):** Keep the diagnostic/admin shell strictly out of the Ring 0 TCB as an isolated Ring 3 partition with zero heap (`<= 256`-byte static line buffer), strict `OPERATIONAL` (read-only/disabled) vs `MAINTENANCE` mode gating, and static-slot `install`/`uninstall` with full RAM/PML4 scrubbing to prevent data remanence.
- **Deterministic Real-Time-Safe Low Power (`HLR-PWR-001..003`, M4/M5):** Utilize platform low-power idle states exclusively during idle windows/slack via a static zero-heap table when `entry_latency_ns + exit_latency_ns + guard_band_ns <= slack_ns`, with **zero WCET/deadline degradation**, strict per-core CAST-32A independence, no cache-flushing deep C-states under Intel CAT, and no uncontrolled DVFS/Turbo/HWP during critical execution.
- **Complete Development IDE (JANA Studio, M5/M6):** Keep the IDE strictly outside the RT-VM Ring 0 TCB (running on the Linux Workstation Service VM / host via vUART & IVSHMEM `/dev/uioX`), integrating SDD/ACSL/TLA+/WP/EVA/CBMC/MISRA/MC-DC panels, visual TSP/multicore schedule editor, Ring 3 Maintenance Shell terminal, and static-slot deploy while preserving the `Apache-2.0` vs. `certification/` boundary.

---

## 1. Frama-C WP + Z3 Fast-Feedback Protocol (Zero Wasted Runs)

- **Isolate before running full suites:** Never iterate on WP proof failures by re-running the uncached multi-file verification suite (2–3+ min). Isolate the failing function immediately with `-wp-fct <func> -wp-timeout 2 -wp-out /tmp/wp_dbg` (or the repository's proof-acceleration script) and inspect the tail of the generated `.smt2` file.
- **Check for missing bounds / real counterexamples before blaming Z3:** When a goal times out or returns `Unknown`, read the `.smt2` goal first to check whether a missing invariant or bound (e.g., an unbounded index `x` allowing `&arr[x]` to alias a `separated(...)` pointer or sibling struct field) creates a genuine counterexample or unnecessary quantifier search.
- **Promote only after green isolation:** Only run the full uncached 7-module Frama-C WP gate after every modified function proves 100% in isolation.

## 2. Compositional ACSL Rules for `Typed+ref` + Z3

- **At most ONE core state/config invariant per Z3 goal:** Never force Z3 to expand multiple instances of `jana_valid_state` / `jana_valid_config` simultaneously with frame updates over the shared `Mint` map. Prove full per-core invariants inside single-core helpers and export quantifier-free, explicitly bounded cross-core predicates (always including index bounds such as `< JANA_MAX_PARTITIONS` / `< JANA_MAX_CORES` so pointer separation holds).
- **No structs by value in ACSL predicates:** Pass scalar fields or pointers (passing structs by value triggers `Load_S*` / `eqmem` E-matching loops in Z3).
- **Avoid manual unrolled `assigns` element lists:** Expanding `dst[0 .. N-1]` into `N` individual elements degrades WP performance; keep range `assigns` inside small, isolated helper functions.
- **Clean `behavior` splits:** Avoid placing quantified predicates inside competing `behavior assumes` (`P` vs `!P`). Prefer clean 2-behavior (`null_args` / `non_null`) contracts combined with `-wp-split -wp-split-cnf 4` so Qed discharges `complete`/`disjoint` in < 1 ms.
- **Remember how `-wp-split` works:** `-wp-split` splits C `if` / `switch` branches, **not** disjunctive `/*@ assert a || b; */` hypotheses. Use explicit per-core dispatch when bounded (`JANA_MAX_CORES == 4`).
- **One annotation per comment block:** Write separate `/*@ assert A; */ /*@ assert B; */` blocks instead of placing multiple `assert` statements in one comment.
- **Contract every `static` helper:** Every `static` helper called from WP-verified code must have complete `requires`, `assigns`, and `ensures` clauses.
- **Zero unproven `axiom`s and zero contract weakening:** Never add ad-hoc axioms or relax functional safety postconditions to force a proof through.

## 3. Windows PowerShell 5.1 + WSL2 Execution Discipline

- Always run `wsl.exe` with `BypassSandbox: true` (the Windows sandbox blocks WSL COM).
- Prefer `wsl -d Ubuntu --cd "C:\Users\Andre Santos\.gemini\antigravity\scratch\jana-rtos" -- <command>` and run complex scripts via `python3 scripts/...`.
- Never pass complex quoted shell pipelines, colon flags (`-T:3`), or `@`-prefixed arguments through PowerShell 5.1 directly into `wsl.exe`.
- In non-login WSL2 shells, Frama-C 33.0 is located at `/home/andre/.local/bin/frama-c`.

## 4. Freestanding `x86_64` Kernel & Quality Guardrails

- Always compile freestanding kernel objects with:
  `-mcmodel=small -mno-red-zone -mgeneral-regs-only -mno-mmx -mno-sse -mno-sse2 -mno-80387 -fno-pie -fno-pic -Wstack-usage=1024 -Werror`
  and verify **0 SSE/FPU instructions** (`objdump -d`), valid **W^X** + **PVH note**, and empty `nm -u`.
- **Header isolation:** Never pass `-Iinclude/posix` to host tests, Frama-C, or CBMC — only to freestanding kernel builds (avoids colliding with host libc / Frama-C headers).
- **Stack discipline:** Never allocate large structs (`jana_mc_sched_state_t`, `jana_mc_schedule_config_t`) on the stack; use `static` storage to respect `-Wstack-usage=1024 -Werror`.
- **Coverage & zero dead code:** Maintain >= 95% (target **100%**) `gcov` line coverage and >= 85% GCC 15 `-fcondition-coverage` (`gcov -b -c -g`) MC/DC coverage across all 15 verified modules (`kernel/tsp_sched.c`, `kernel/mc_sched.c`, `kernel/space_part.c`, `kernel/spsc_ring.c`, `kernel/ivshmem_ipc.c`, `kernel/slot_loader.c`, `kernel/hm.c`, `kernel/power_mgr.c`, `posix/posix_time.c`, `posix/posix_pthread.c`, `posix/posix_ipc.c`, `shell/jana_shell.c`, `drivers/ring3_eth.c`, `drivers/ring3_vtd_io.c`, `drivers/ring3_nvme.c`).

## 5. Brand, Dual-Licensing & Traceability Boundaries

- **Brand:** In all documentation, refer to the RTOS strictly as **JANA RTOS Workstation** (`jana_*`, `JANA_*` prefixes in code) — zero `AEGIS` references anywhere in the tree.
- **Dual-licensing:** Open-source kernel/POSIX/driver/build files at the root remain strictly **Apache-2.0** (`SPDX-License-Identifier: Apache-2.0`). Proprietary/restricted customer certification documentation, TLA+ specs, harnesses, and traceability scripts stay strictly isolated inside `certification/` (`certification/LICENSE-PROPRIETARY.txt`).
- **Continuous traceability:** Whenever code, requirements, or verification harnesses change, keep `@req`/`@llr` annotations, `certification/docs/05-traceability-matrix.md`, `certification/verification/framac/eva_entry.c`, and `certification/verification/cbmc/tsp_sched_harness.c` synchronized, and verify all gates via `python3 scripts/build_and_verify.py`.

---

## 6. Milestone Execution Discipline (Mandatory Pauses)

- **Always pause between milestones (`faça pausas entre milestones sempre`):** Complete and verify 100% of the current milestone's build, test, formal verification, and certification gates, then stop and report cleanly for user review. Do **NOT** begin implementation of the next milestone without explicit user authorization.

---

## 7. Continuous Improvement & Experience-Driven Engineering (Kaizen)

- **Permanent experience-accumulation rule:** *"Melhoria contínua de processos de desenvolvimento e código gerado com base no acúmulo de experiências com o que deu certo e com o que deu errado ou não tenha ficado muito bom."* Development processes, verification workflows, and generated C/ACSL/TLA+ code MUST continuously improve based on accumulated empirical experience — capturing what worked well, what failed, and what was suboptimal and evolved.
- **Mandatory consultation before design or code generation:** Before designing architecture, writing formal specifications (`ACSL`/`TLA+`), or generating C, assembly, or verification harness code for any new milestone or feature, engineers and agents MUST read [`docs/LESSONS_LEARNED.md`](docs/LESSONS_LEARNED.md) to replicate proven patterns and avoid known anti-patterns.
- **Mandatory recording at milestone closure & debugging cycles:** Every milestone closure and every significant verification, proof-debugging, static-analysis, or target-execution cycle MUST record concrete, verified lessons in [`docs/LESSONS_LEARNED.md`](docs/LESSONS_LEARNED.md) organized into:
  1. **O que deu certo (Padrões a replicar)** — verified patterns in C11, ACSL, TLA+, CBMC, tooling, and x86_64 architecture.
  2. **O que deu errado (Anti-padrões proibidos)** — observed failures, Z3 timeouts, UB traps, toolchain collisions, and rejected approaches.
  3. **O que não ficou bom o suficiente e foi evoluído (Melhoria Contínua)** — suboptimal workflows or code structures that evolved into faster, safer, or cleaner engineering practices.
- **Empirical grounding:** Record only real, observed, and verified engineering lessons tied to actual repository modules, compiler/verifier flags, and `scripts/build_and_verify.py` gates.
