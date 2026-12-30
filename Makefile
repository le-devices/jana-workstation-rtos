# JANA RTOS - Makefile (SPDX-License-Identifier: Apache-2.0)

CC          := gcc
AS          := as
LD          := ld
PYTHON      := python3
FRAMAC      := $(shell command -v frama-c 2>/dev/null || echo /home/andre/.local/bin/frama-c)

WARN_FLAGS  := -std=c11 -O2 -Wall -Wextra -Werror -Wpedantic -Wconversion -Wsign-conversion \
               -Wshadow -Wstrict-prototypes -Wmissing-prototypes -Wcast-qual -Wundef -Wvla \
               -Wdouble-promotion -Wnull-dereference -Wformat=2 -Wstack-usage=1024 -fanalyzer

FREE_FLAGS  := -ffreestanding -nostdlib -mcmodel=small -mno-red-zone -mgeneral-regs-only \
               -mno-mmx -mno-sse -mno-sse2 -mno-80387 -fno-pie -fno-pic \
               -fno-stack-protector -fno-strict-aliasing -fno-common -fwrapv-pointer

BUILD_DIR   := build
OBJ_DIR     := $(BUILD_DIR)/obj
HOST_DIR    := $(BUILD_DIR)/host
KERNEL_ELF  := $(BUILD_DIR)/jana-rtos.elf
RELEASE_VERSION ?= 1.7.0

VERIFIED_SRCS := \
	kernel/tsp_sched.c \
	kernel/mc_sched.c \
	kernel/space_part.c \
	kernel/spsc_ring.c \
	kernel/ivshmem_ipc.c \
	kernel/slot_loader.c \
	kernel/hm.c \
	kernel/power_mgr.c \
	posix/posix_time.c \
	posix/posix_pthread.c \
	posix/posix_ipc.c \
	shell/jana_shell.c \
	drivers/ring3_eth.c \
	drivers/ring3_vtd_io.c \
	drivers/ring3_nvme.c

STATIC_SRCS := \
	$(VERIFIED_SRCS) \
	posix/posix_io.c \
	drivers/vuart.c \
	drivers/ivshmem.c \
	arch/x86_64/smp.c \
	arch/x86_64/idt.c

OBJS := \
	$(OBJ_DIR)/boot.o \
	$(OBJ_DIR)/isr.o \
	$(OBJ_DIR)/tsp_sched.o \
	$(OBJ_DIR)/mc_sched.o \
	$(OBJ_DIR)/space_part.o \
	$(OBJ_DIR)/spsc_ring.o \
	$(OBJ_DIR)/ivshmem_ipc.o \
	$(OBJ_DIR)/slot_loader.o \
	$(OBJ_DIR)/hm.o \
	$(OBJ_DIR)/power_mgr.o \
	$(OBJ_DIR)/kmain.o \
	$(OBJ_DIR)/posix_time.o \
	$(OBJ_DIR)/posix_io.o \
	$(OBJ_DIR)/posix_pthread.o \
	$(OBJ_DIR)/posix_ipc.o \
	$(OBJ_DIR)/posix_api.o \
	$(OBJ_DIR)/jana_shell.o \
	$(OBJ_DIR)/vuart.o \
	$(OBJ_DIR)/ivshmem.o \
	$(OBJ_DIR)/ring3_eth.o \
	$(OBJ_DIR)/ring3_vtd_io.o \
	$(OBJ_DIR)/ring3_nvme.o \
	$(OBJ_DIR)/smp.o \
	$(OBJ_DIR)/idt.o

.PHONY: all kernel test studio studio-native studio-test release-check evidence-bundle qemu-live e2e-qemu sdk-build sdk-test sdk-lint isolation-test sbom tql5-qual m11-test hil-audit hil-stress ivshmem-bench m12-test m13-test m14-test m16-test m17-test m18-test framac-wp framac-wp-clean framac-eva misra cppcheck-oss clang-tidy cbmc qemu tlc trace verify verify-clean verify-seq clean

all: kernel

$(OBJ_DIR) $(HOST_DIR):
	mkdir -p $@

$(OBJ_DIR)/boot.o: arch/x86_64/boot.S | $(OBJ_DIR)
	$(AS) --64 $< -o $@

$(OBJ_DIR)/isr.o: arch/x86_64/isr.S | $(OBJ_DIR)
	$(AS) --64 $< -o $@

$(OBJ_DIR)/tsp_sched.o: kernel/tsp_sched.c | $(OBJ_DIR)
	$(CC) $(WARN_FLAGS) $(FREE_FLAGS) -Iinclude -Iinclude/posix -Iarch/x86_64 -c $< -o $@

$(OBJ_DIR)/mc_sched.o: kernel/mc_sched.c | $(OBJ_DIR)
	$(CC) $(WARN_FLAGS) $(FREE_FLAGS) -Iinclude -Iinclude/posix -Iarch/x86_64 -c $< -o $@

$(OBJ_DIR)/space_part.o: kernel/space_part.c | $(OBJ_DIR)
	$(CC) $(WARN_FLAGS) $(FREE_FLAGS) -Iinclude -Iinclude/posix -Iarch/x86_64 -c $< -o $@

$(OBJ_DIR)/spsc_ring.o: kernel/spsc_ring.c | $(OBJ_DIR)
	$(CC) $(WARN_FLAGS) $(FREE_FLAGS) -Iinclude -Iinclude/posix -Iarch/x86_64 -c $< -o $@

$(OBJ_DIR)/ivshmem_ipc.o: kernel/ivshmem_ipc.c | $(OBJ_DIR)
	$(CC) $(WARN_FLAGS) $(FREE_FLAGS) -Iinclude -Iinclude/posix -Iarch/x86_64 -c $< -o $@

$(OBJ_DIR)/slot_loader.o: kernel/slot_loader.c | $(OBJ_DIR)
	$(CC) $(WARN_FLAGS) $(FREE_FLAGS) -Iinclude -Iinclude/posix -Iarch/x86_64 -c $< -o $@

$(OBJ_DIR)/hm.o: kernel/hm.c | $(OBJ_DIR)
	$(CC) $(WARN_FLAGS) $(FREE_FLAGS) -Iinclude -Iinclude/posix -Iarch/x86_64 -c $< -o $@

$(OBJ_DIR)/power_mgr.o: kernel/power_mgr.c | $(OBJ_DIR)
	$(CC) $(WARN_FLAGS) $(FREE_FLAGS) -Iinclude -Iinclude/posix -Iarch/x86_64 -c $< -o $@

$(OBJ_DIR)/kmain.o: kernel/kmain.c | $(OBJ_DIR)
	$(CC) $(WARN_FLAGS) $(FREE_FLAGS) -Iinclude -Iinclude/posix -Iarch/x86_64 -c $< -o $@

$(OBJ_DIR)/posix_time.o: posix/posix_time.c | $(OBJ_DIR)
	$(CC) $(WARN_FLAGS) $(FREE_FLAGS) -Iinclude -Iinclude/posix -Iarch/x86_64 -c $< -o $@

$(OBJ_DIR)/posix_io.o: posix/posix_io.c | $(OBJ_DIR)
	$(CC) $(WARN_FLAGS) $(FREE_FLAGS) -Iinclude -Iinclude/posix -Iarch/x86_64 -c $< -o $@

$(OBJ_DIR)/posix_pthread.o: posix/posix_pthread.c | $(OBJ_DIR)
	$(CC) $(WARN_FLAGS) $(FREE_FLAGS) -Iinclude -Iinclude/posix -Iarch/x86_64 -c $< -o $@

$(OBJ_DIR)/posix_ipc.o: posix/posix_ipc.c | $(OBJ_DIR)
	$(CC) $(WARN_FLAGS) $(FREE_FLAGS) -Iinclude -Iinclude/posix -Iarch/x86_64 -c $< -o $@

$(OBJ_DIR)/posix_api.o: posix/posix_api.c | $(OBJ_DIR)
	$(CC) $(WARN_FLAGS) $(FREE_FLAGS) -Iinclude -Iinclude/posix -Iarch/x86_64 -c $< -o $@

$(OBJ_DIR)/jana_shell.o: shell/jana_shell.c | $(OBJ_DIR)
	$(CC) $(WARN_FLAGS) $(FREE_FLAGS) -Iinclude -Iinclude/posix -Iarch/x86_64 -c $< -o $@

$(OBJ_DIR)/vuart.o: drivers/vuart.c | $(OBJ_DIR)
	$(CC) $(WARN_FLAGS) $(FREE_FLAGS) -Iinclude -Iinclude/posix -Iarch/x86_64 -c $< -o $@

$(OBJ_DIR)/ivshmem.o: drivers/ivshmem.c | $(OBJ_DIR)
	$(CC) $(WARN_FLAGS) $(FREE_FLAGS) -Iinclude -Iinclude/posix -Iarch/x86_64 -c $< -o $@

$(OBJ_DIR)/ring3_eth.o: drivers/ring3_eth.c | $(OBJ_DIR)
	$(CC) $(WARN_FLAGS) $(FREE_FLAGS) -Iinclude -Iinclude/posix -Iarch/x86_64 -c $< -o $@

$(OBJ_DIR)/ring3_vtd_io.o: drivers/ring3_vtd_io.c | $(OBJ_DIR)
	$(CC) $(WARN_FLAGS) $(FREE_FLAGS) -Iinclude -Iinclude/posix -Iarch/x86_64 -c $< -o $@

$(OBJ_DIR)/ring3_nvme.o: drivers/ring3_nvme.c | $(OBJ_DIR)
	$(CC) $(WARN_FLAGS) $(FREE_FLAGS) -Iinclude -Iinclude/posix -Iarch/x86_64 -c $< -o $@

$(OBJ_DIR)/smp.o: arch/x86_64/smp.c | $(OBJ_DIR)
	$(CC) $(WARN_FLAGS) $(FREE_FLAGS) -Iinclude -Iinclude/posix -Iarch/x86_64 -c $< -o $@

$(OBJ_DIR)/idt.o: arch/x86_64/idt.c | $(OBJ_DIR)
	$(CC) $(WARN_FLAGS) $(FREE_FLAGS) -Iinclude -Iinclude/posix -Iarch/x86_64 -c $< -o $@

kernel: $(KERNEL_ELF)

$(KERNEL_ELF): $(OBJS) arch/x86_64/linker.ld
	$(LD) -m elf_x86_64 -T arch/x86_64/linker.ld -nostdlib -o $@ $(OBJS)

test: | $(HOST_DIR)
	rm -f $(HOST_DIR)/*.gcda $(HOST_DIR)/*.gcno $(HOST_DIR)/*.gcov
	$(CC) $(WARN_FLAGS) -fprofile-arcs -ftest-coverage -fcondition-coverage -Iinclude \
		$(VERIFIED_SRCS) tests/test_tsp_sched.c -o $(HOST_DIR)/test_tsp_sched
	$(HOST_DIR)/test_tsp_sched
	gcov -b -c -g $(HOST_DIR)/*.gcda
	mv -f *.gcov $(HOST_DIR)/

framac-wp:
	$(PYTHON) scripts/wp_tool.py --timeout 20

framac-wp-clean:
	$(PYTHON) scripts/wp_tool.py --timeout 20 --clean

framac-eva:
	$(FRAMAC) -eva -eva-precision 3 -cpp-extra-args="-Iinclude" \
		$(VERIFIED_SRCS) certification/verification/framac/eva_entry.c

misra:
	cppcheck --enable=all --check-level=exhaustive --std=c11 --platform=unix64 --inline-suppr -D__CPPCHECK__ \
		--suppressions-list=certification/verification/misra/cppcheck_suppressions.txt \
		--addon=certification/verification/misra/misra.json --error-exitcode=1 \
		-Iinclude -Iarch/x86_64 $(STATIC_SRCS)

cppcheck-oss:
	cppcheck --enable=all --check-level=exhaustive --std=c11 --platform=unix64 --inline-suppr -D__CPPCHECK__ \
		--suppress=missingIncludeSystem --suppress=unusedFunction --suppress=staticFunction \
		--suppress=unmatchedSuppression --error-exitcode=1 -Iinclude -Iarch/x86_64 $(STATIC_SRCS)

clang-tidy:
	clang-tidy $(STATIC_SRCS) -- \
		-std=c11 -Iinclude -Iarch/x86_64

cbmc:
	cbmc -DCBMC --unwind 25 --unwinding-assertions --bounds-check --pointer-check --signed-overflow-check \
		--unsigned-overflow-check --div-by-zero-check -Iinclude \
		$(VERIFIED_SRCS) certification/verification/cbmc/tsp_sched_harness.c

qemu:
	$(PYTHON) scripts/build_and_verify.py --only qemu

tlc:
	$(PYTHON) -c "import subprocess, tempfile; exec(\"with tempfile.TemporaryDirectory(prefix='jana_tlc_') as d:\\n [subprocess.run(['java','-XX:+UseParallelGC','-cp','tools/tla/tla2tools.jar','tlc2.TLC','-cleanup','-metadir',d,'-config',f'certification/specs/tla/{s}.cfg',f'certification/specs/tla/{s}.tla'], check=True) for s in ['TspScheduler','MulticoreTspScheduler','SpscRing','SpaceIsolation','IvshmemIpc','SlotLifecycle','HealthMonitor','PowerManager','Ring3NetDriver','Ring3StorageVtd']]\")"

trace:
	$(PYTHON) scripts/validate_acrn_xml.py
	$(PYTHON) certification/scripts/check_traceability.py

studio-native:
	mkdir -p $(BUILD_DIR)/ide
	$(CC) $(WARN_FLAGS) -Iinclude shell/jana_shell.c kernel/slot_loader.c kernel/space_part.c \
		ide/native/jana_shell_bridge.c -o $(BUILD_DIR)/ide/jana_shell_bridge
	$(CC) $(WARN_FLAGS) -Iinclude kernel/ivshmem_ipc.c ide/native/jana_linux_peer.c \
		-o $(BUILD_DIR)/ide/jana_linux_peer
	$(CC) $(WARN_FLAGS) -g -no-pie -Iinclude kernel/tsp_sched.c kernel/mc_sched.c kernel/space_part.c \
		kernel/spsc_ring.c kernel/slot_loader.c kernel/hm.c kernel/power_mgr.c kernel/ivshmem_ipc.c \
		posix/posix_time.c posix/posix_pthread.c posix/posix_ipc.c \
		ide/native/jana_debug_engine.c -o $(BUILD_DIR)/ide/jana_debug_engine

studio-test: studio-native
	$(PYTHON) -m unittest tests/test_ide_studio.py -v

studio: studio-native
	$(PYTHON) ide/server.py

release-check: kernel
	$(PYTHON) scripts/acrn_deploy_check.py --hardware-probe
	$(PYTHON) scripts/build_release_manifest.py --version $(RELEASE_VERSION)
	$(PYTHON) scripts/build_release_manifest.py --verify $(BUILD_DIR)/release/jana-workstation-rtos-v$(RELEASE_VERSION)-manifest.json
	$(PYTHON) -m unittest tests/test_release_readiness.py -v

evidence-bundle: kernel
	$(PYTHON) certification/scripts/generate_evidence_bundle.py --version $(RELEASE_VERSION) --tarball
	$(PYTHON) certification/scripts/generate_evidence_bundle.py --verify $(BUILD_DIR)/release/jana-certification-evidence-v$(RELEASE_VERSION)
	$(PYTHON) certification/scripts/generate_evidence_bundle.py --verify $(BUILD_DIR)/release/jana-certification-evidence-v$(RELEASE_VERSION).tar.gz

qemu-live: kernel
	$(PYTHON) scripts/qemu_live_runner.py

e2e-qemu: kernel studio-native
	$(PYTHON) -m unittest tests/test_qemu_e2e.py -v

sdk-build: studio-native
	$(PYTHON) scripts/jana_app_build.py --all --slot 0

sdk-test: kernel studio-native
	$(PYTHON) -m unittest tests/test_sdk_pipeline.py -v

isolation-test: kernel studio-native
	$(PYTHON) -m unittest tests/test_multislot_isolation_and_gdb.py -v

sbom: kernel
	$(PYTHON) scripts/build_sbom.py --version $(RELEASE_VERSION)
	$(PYTHON) scripts/build_sbom.py --verify $(BUILD_DIR)/release/jana-workstation-rtos-v$(RELEASE_VERSION)-sbom.cdx.json

tql5-qual:
	$(PYTHON) certification/scripts/run_tool_qualification.py

m11-test: kernel
	$(PYTHON) -m unittest tests/test_do330_sbom_repro.py -v

hil-audit:
	$(PYTHON) scripts/acrn_board_audit.py --local-probe

hil-stress: kernel studio-native
	$(PYTHON) scripts/hil_cast32a_stress.py --target qemu-live --samples 8 --cpu-workers 1 --mem-mb 4

ivshmem-bench: kernel studio-native
	$(PYTHON) scripts/hil_cast32a_stress.py --target qemu-live --samples 50 --cpu-workers 1 --mem-mb 4

m12-test: kernel studio-native
	$(PYTHON) -m unittest tests/test_hil_day1_and_wcet.py -v

sdk-lint:
	@tmpdir=$$(mktemp -d); \
	set -e; \
	trap 'rm -rf "$$tmpdir"' EXIT; \
	if [ -f certification/verification/misra/misra.json ]; then \
		EXTRA="--suppressions-list=certification/verification/misra/cppcheck_suppressions.txt --addon=certification/verification/misra/misra.json"; \
	else \
		EXTRA="--suppress=missingIncludeSystem --suppress=unusedFunction --suppress=unmatchedSuppression"; \
	fi; \
	cppcheck --enable=all --check-level=exhaustive --std=c11 --platform=unix64 --inline-suppr -D__CPPCHECK__ \
		--cppcheck-build-dir="$$tmpdir" $$EXTRA --error-exitcode=1 \
		-Isdk/include sdk/lib/jana_rt_crt0.c sdk/lib/jana_sdk_posix.c; \
	for ex in sdk/examples/*/main.c; do \
		cppcheck --enable=all --check-level=exhaustive --std=c11 --platform=unix64 --inline-suppr -D__CPPCHECK__ \
			--cppcheck-build-dir="$$tmpdir" $$EXTRA --error-exitcode=1 \
			-Isdk/include "$$ex"; \
	done; \
	clang-tidy sdk/lib/jana_rt_crt0.c sdk/lib/jana_sdk_posix.c sdk/examples/*/main.c -- -std=c11 -Isdk/include

m13-test: kernel studio-native
	$(PYTHON) -m unittest tests/test_m13_security_and_sdk_lint.py -v

m14-test: kernel studio-native
	$(PYTHON) -m unittest tests/test_m14_studio_v4.py -v

m16-test: kernel studio-native
	$(PYTHON) -m unittest tests/test_m16_ivshmem_bench.py -v

m17-test: kernel studio-native
	$(PYTHON) -m unittest tests/test_m17_oss_clone_and_verify.py -v

m18-test: kernel studio-native
	$(PYTHON) -m unittest tests/test_m18_ci_and_sdk_guide.py -v

verify:
	$(PYTHON) scripts/build_and_verify.py

verify-clean:
	$(PYTHON) scripts/build_and_verify.py --clean-wp

verify-seq:
	$(PYTHON) scripts/build_and_verify.py --sequential

clean:
	rm -rf $(BUILD_DIR) states
