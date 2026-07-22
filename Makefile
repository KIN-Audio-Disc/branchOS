NSX ?= nsx
JOBS ?=
PROBE ?=
PYTHON ?= python3
HOST_CC ?= cc
CLANG_FORMAT ?= .venv/bin/clang-format
CPPCHECK ?= cppcheck
JLINK_ROOT ?=
JLINK_EXE ?= $(if $(strip $(JLINK_ROOT)),$(JLINK_ROOT)/JLinkExe,JLinkExe)
JLINK_SWO ?= $(if $(strip $(JLINK_ROOT)),$(JLINK_ROOT)/JLinkSWOViewerCLExe,JLinkSWOViewerCLExe)
JLINK_GDB_SERVER ?= $(if $(strip $(JLINK_ROOT)),$(JLINK_ROOT)/JLinkGDBServerCLExe,JLinkGDBServerCLExe)
TPIU_FREQ ?= 48000000
BUILD_DIR ?= build/apollo510dL_evb

FLASH_PYTHON := .venv/bin/python
FLASH_STAMP := .venv/.ap510l-flash-tools
FLASH_BINARY := $(BUILD_DIR)/ap510dl_template.bin
FLASH_ELF := $(BUILD_DIR)/ap510dl_template
HOST_TEST_BINARY := build/host-tests/test_cmsis_nn_result

NSX_ENV := NSX_SKIP_COMPAT_CHECK=1
APP_ARGS := --app-dir .

ifneq ($(strip $(JOBS)),)
JOB_ARGS := --jobs $(JOBS)
endif

ifneq ($(strip $(PROBE)),)
PROBE_ARGS := --probe-serial $(PROBE)
FLASH_PROBE_ARGS := --serial $(PROBE)
JLINK_PROBE_ARGS := -SelectEmuBySN $(PROBE)
HIL_PROBE_ARGS := --probe-serial $(PROBE)
endif

.DEFAULT_GOAL := build

.PHONY: help doctor check-versions check-hardware setup flash-tools configure \
	configure-debug configure-release build compile build-debug build-release \
	flash view logs run hil-test probes commands size test test-c test-python \
	format format-check static-analysis lint ci gdbserver gdb clean distclean

help:
	@printf '%s\n' \
		'AP510D Lite development commands' \
		'' \
		'  make setup       Install flash tools, resolve modules, configure Ninja' \
		'  make             Incremental compile/link (same as make build)' \
		'  make flash       Build and program through J-Link' \
		'  make view        Open the SWO/ITM console' \
		'  make run         Flash, reset, and open the console' \
		'  make test        Run host-side C and Python unit tests' \
		'  make ci          Run the local CI quality gate' \
		'  make build-debug Configure/build an inspectable Debug image' \
		'  make gdbserver   Start the J-Link GDB server' \
		'  make gdb         Attach arm-none-eabi-gdb in another terminal' \
		'  make hil-test    Flash and require a passing SWO heartbeat' \
		'  make probes      List connected J-Link probes' \
		'  make size        Report and enforce firmware memory budgets' \
		'  make clean       Clean compiled objects' \
		'  make distclean   Remove the board build directory' \
		'' \
		'Optional: JOBS=8 PROBE=<serial>'

doctor:
	$(NSX_ENV) $(NSX) doctor
	$(PYTHON) tools/check_versions.py

check-versions:
	$(PYTHON) tools/check_versions.py

check-hardware:
	$(PYTHON) tools/check_versions.py --hardware

setup: doctor check-hardware flash-tools configure

flash-tools: $(FLASH_STAMP)

$(FLASH_STAMP): requirements-dev.txt
	$(PYTHON) -m venv .venv
	$(FLASH_PYTHON) -m pip install -r requirements-dev.txt
	@touch $@

configure:
	$(NSX_ENV) $(NSX) configure $(APP_ARGS) --build-dir $(BUILD_DIR) $(PROBE_ARGS)

configure-debug:
	cmake --preset gcc-debug

configure-release:
	cmake --preset gcc-release

build compile:
	$(NSX_ENV) $(NSX) build $(APP_ARGS) --build-dir $(BUILD_DIR) $(JOB_ARGS)

build-debug: configure-debug
	cmake --build --preset gcc-debug $(if $(strip $(JOBS)),--parallel $(JOBS),)

build-release: configure-release
	cmake --build --preset gcc-release $(if $(strip $(JOBS)),--parallel $(JOBS),)

flash: build $(FLASH_STAMP)
	$(FLASH_PYTHON) -u tools/ap510l_flash.py $(FLASH_PROBE_ARGS) $(FLASH_BINARY)

view logs:
	$(JLINK_SWO) -device Cortex-M55 -cpufreq $(TPIU_FREQ) \
		-swofreq 1000000 -itmport 0

run: flash
	$(JLINK_SWO) -device Cortex-M55 -cpufreq $(TPIU_FREQ) \
		-swofreq 1000000 -itmport 0

hil-test: flash
	$(PYTHON) tools/hil_swo_test.py --viewer $(JLINK_SWO) \
		--cpu-frequency $(TPIU_FREQ) $(HIL_PROBE_ARGS)

probes:
	$(NSX) probes

commands:
	$(NSX_ENV) $(NSX) commands

size: build
	$(PYTHON) tools/check_memory.py $(FLASH_ELF) $(FLASH_BINARY)

test: test-c test-python

test-c:
	mkdir -p build/host-tests
	$(HOST_CC) -std=c11 -Wall -Wextra -Wpedantic -Werror -Isrc \
		src/cmsis_nn_result.c tests/test_cmsis_nn_result.c -o $(HOST_TEST_BINARY)
	$(HOST_TEST_BINARY)

test-python: $(FLASH_STAMP)
	$(FLASH_PYTHON) -m unittest discover -s tests -p 'test_*.py' -v

format: $(FLASH_STAMP)
	$(CLANG_FORMAT) -i src/*.c src/*.h tests/*.c

format-check: $(FLASH_STAMP)
	$(CLANG_FORMAT) --dry-run --Werror src/*.c src/*.h tests/*.c

static-analysis:
	CPPCHECK=$(CPPCHECK) $(PYTHON) tools/static_analysis.py

lint: format-check static-analysis
	$(FLASH_PYTHON) -m compileall -q tools tests

ci: check-versions lint test build size

gdbserver: build
	$(JLINK_GDB_SERVER) -device Cortex-M55 -if SWD -speed 1000 \
		$(JLINK_PROBE_ARGS) -port 2331

gdb: build
	arm-none-eabi-gdb $(FLASH_ELF) -ex 'target remote localhost:2331'

clean:
	$(NSX_ENV) $(NSX) clean $(APP_ARGS) --build-dir $(BUILD_DIR)

distclean:
	$(NSX_ENV) $(NSX) clean $(APP_ARGS) --build-dir $(BUILD_DIR) --full
