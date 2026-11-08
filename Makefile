NSX ?= nsx
JOBS ?=
PROBE ?=
PYTHON ?= python3
HOST_CC ?= cc
CLANG_FORMAT ?= .venv/bin/clang-format
CLANG_TIDY ?= .venv/bin/clang-tidy
RUFF ?= .venv/bin/ruff
GCOVR ?= .venv/bin/gcovr
PRE_COMMIT ?= .venv/bin/pre-commit
UV ?= .venv/bin/uv
JLINK_ROOT ?=
ARM_PACK_ROOT ?=
TPIU_FREQ ?= 48000000
BUILD_DIR ?= build/apollo510dL_evb
BLE_BUILD_DIR ?= build/gcc-release-ble
HOST_BUILD_DIR ?= build/host-tests
COVERAGE_BUILD_DIR ?= build/coverage
BLE_CONTROLLER_OTA ?=
WASI_SDK_PATH ?=
WASM_CC ?= $(if $(strip $(WASI_SDK_PATH)),$(WASI_SDK_PATH)/bin/clang,clang)
WASM ?= sketches/starter/sketch.wasm

export PATH := $(abspath .venv/bin):$(PATH)
LOCAL_TOOLCHAIN := $(wildcard .toolchains/arm-gnu-toolchain-15.2.rel1-*-arm-none-eabi/bin)
ifneq ($(strip $(LOCAL_TOOLCHAIN)),)
export PATH := $(abspath $(firstword $(LOCAL_TOOLCHAIN))):$(PATH)
endif

FLASH_PYTHON := .venv/bin/python
DEV_TOOLS_STAMP := .venv/.dev-tools
FLASH_BINARY := $(BUILD_DIR)/ap510dl_template.bin
FLASH_ELF := $(BUILD_DIR)/ap510dl_template
BLE_FLASH_BINARY := $(BLE_BUILD_DIR)/ap510dl_template.bin
BLE_FLASH_ELF := $(BLE_BUILD_DIR)/ap510dl_template
BLE_TOOLCHAIN_FILE := $(abspath cmake/nsx/toolchains/arm-none-eabi-gcc.cmake)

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

.NOTPARALLEL: setup setup-hardware update-lock

.PHONY: help doctor check-versions check-dev-tools check-hardware setup \
	setup-hardware bootstrap-macos dev-tools flash-tools sync lock-check update-lock \
	ble-sync ble-controller-check ble-controller-install \
	sketch wasm-reload ui-preview \
	update-python-lock \
	configure configure-debug configure-release build compile build-debug \
	build-release configure-ble build-ble flash-ble \
	flash view logs run hil-test ble-hil-test probes commands size stack-usage \
	test test-c test-python coverage sbom format format-check python-lint \
	static-analysis lint hooks ci gdbserver gdb clean distclean

help:
	@printf '%s\n' \
		'AP510D Lite development commands' \
		'' \
		'  make setup       Install dev tools, sync locked modules, configure Ninja' \
		'  make setup-hardware  Also validate J-Link, GDB, SWO, and Apollo DFP' \
		'  make bootstrap-macos Install open-source prerequisites, then run setup' \
		'  make             Incremental compile/link (same as make build)' \
		'  make flash       Build and program through J-Link' \
		'  make ble-controller-check  Validate installed CM4 BLE firmware' \
		'  make BLE_CONTROLLER_OTA=... ble-controller-install  Install signed BLE OTA' \
		'  make view        Open the SWO/ITM console' \
		'  make run         Flash, reset, and open the console' \
		'  make sketch      Compile the editable C UI sketch to WebAssembly' \
		'  make wasm-reload Hot-reload WASM=<file> over the attached J-Link' \
		'  make ui-preview  Mirror the live 240x240 framebuffer to a browser' \
		'  make test        Run host-side C and Python unit tests' \
		'  make ci          Run the local CI quality gate' \
		'  make build-debug Configure/build an inspectable Debug image' \
		'  make build-ble   Configure/build the bare-metal Bluetooth image' \
		'  make flash-ble   Program the Bluetooth image through J-Link' \
		'  make gdbserver   Start the J-Link GDB server' \
		'  make gdb         Attach arm-none-eabi-gdb in another terminal' \
		'  make hil-test    Flash and require a passing SWO heartbeat' \
		'  make ble-hil-test Flash, prove advertising startup, and exercise encrypted GATT' \
		'  make probes      List connected J-Link probes' \
		'  make size        Report and enforce firmware memory budgets' \
		'  make stack-usage Report and enforce static stack-frame budgets' \
		'  make coverage    Run host tests with line/branch coverage' \
		'  make hooks       Install the checked-in pre-commit/pre-push hooks' \
		'  make clean       Clean compiled objects' \
		'  make distclean   Remove the board build directory' \
		'' \
		'Optional: JOBS=8 PROBE=<serial>'

doctor:
	$(PYTHON) tools/check_versions.py

check-versions:
	$(PYTHON) tools/check_versions.py

check-dev-tools: dev-tools
	$(PYTHON) tools/check_versions.py --dev-tools

check-hardware:
	JLINK_ROOT='$(JLINK_ROOT)' ARM_PACK_ROOT='$(ARM_PACK_ROOT)' \
		$(PYTHON) tools/check_versions.py --hardware

setup: doctor check-dev-tools sync configure

setup-hardware: setup check-hardware

bootstrap-macos:
	tools/bootstrap_macos.sh

dev-tools flash-tools: $(DEV_TOOLS_STAMP)

$(DEV_TOOLS_STAMP): requirements-dev.txt
	$(PYTHON) -m venv .venv
	$(FLASH_PYTHON) -m pip install --require-hashes -r requirements-dev.txt
	@touch $@

lock-check:
	$(NSX_ENV) $(NSX) lock $(APP_ARGS) --check

sync: lock-check
	$(NSX_ENV) $(NSX) sync $(APP_ARGS)

ble-sync:
	$(PYTHON) tools/sync_ble_deps.py

sketch: $(WASM)

sketches/starter/sketch.wasm: sketches/starter/sketch.c platform/wasm/player_api.h
	$(WASM_CC) --target=wasm32 -Oz -nostdlib \
		-Wl,--no-entry -Wl,--allow-undefined \
		-Iplatform/wasm $< -o $@

wasm-reload: $(WASM) build dev-tools
	JLINK_ROOT='$(JLINK_ROOT)' $(FLASH_PYTHON) tools/wasm_hot_reload.py \
		--elf $(FLASH_ELF) $(if $(strip $(PROBE)),--serial $(PROBE),) $(WASM)

ui-preview: build dev-tools
	JLINK_ROOT='$(JLINK_ROOT)' $(FLASH_PYTHON) tools/ui_preview.py \
		--elf $(FLASH_ELF) $(if $(strip $(PROBE)),--serial $(PROBE),)

update-lock:
	$(NSX_ENV) $(NSX) lock $(APP_ARGS) --update
	$(NSX_ENV) $(NSX) sync $(APP_ARGS)
	$(NSX_ENV) $(NSX) configure $(APP_ARGS) --build-dir $(BUILD_DIR) $(PROBE_ARGS) --frozen

update-python-lock: dev-tools
	$(FLASH_PYTHON) -m piptools compile --generate-hashes --allow-unsafe --strip-extras \
		--output-file requirements-dev.txt requirements-dev.in

configure:
	$(NSX_ENV) $(NSX) configure $(APP_ARGS) --build-dir $(BUILD_DIR) $(PROBE_ARGS) --frozen

configure-debug:
	cmake --preset gcc-debug

configure-release:
	cmake --preset gcc-release

build compile:
	$(NSX_ENV) $(NSX) build $(APP_ARGS) --build-dir $(BUILD_DIR) $(JOB_ARGS) --frozen

build-debug: configure-debug
	cmake --build --preset gcc-debug $(if $(strip $(JOBS)),--parallel $(JOBS),)

build-release: configure-release
	cmake --build --preset gcc-release $(if $(strip $(JOBS)),--parallel $(JOBS),)

flash: build dev-tools
	JLINK_ROOT='$(JLINK_ROOT)' ARM_PACK_ROOT='$(ARM_PACK_ROOT)' \
		$(FLASH_PYTHON) -u tools/ap510l_flash.py \
		$(FLASH_PROBE_ARGS) $(FLASH_BINARY)

view logs:
	JLINK_ROOT='$(JLINK_ROOT)' $(PYTHON) tools/run_jlink.py swo -- \
		-device Cortex-M55 -cpufreq $(TPIU_FREQ) \
		-swofreq 1000000 -swoattach 1 -itmport 0 $(JLINK_PROBE_ARGS)

run: flash
	JLINK_ROOT='$(JLINK_ROOT)' $(PYTHON) tools/run_jlink.py swo -- \
		-device Cortex-M55 -cpufreq $(TPIU_FREQ) \
		-swofreq 1000000 -swoattach 1 -itmport 0 $(JLINK_PROBE_ARGS)

hil-test: flash
	JLINK_ROOT='$(JLINK_ROOT)' $(PYTHON) tools/hil_swo_test.py \
		--cpu-frequency $(TPIU_FREQ) $(HIL_PROBE_ARGS)

# AP510_ENABLE_BLE selects the bare-metal Cordio application and excludes the
# creative runtime, so the Bluetooth image needs its own configured tree. The
# default build/ tree stays on the creative-platform configuration.
configure-ble:
	cmake -S . -B $(BLE_BUILD_DIR) -G Ninja \
		-DCMAKE_TOOLCHAIN_FILE='$(BLE_TOOLCHAIN_FILE)' \
		-DCMAKE_BUILD_TYPE=Release \
		-DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
		-DAP510_ENABLE_BLE=ON

build-ble: configure-ble
	cmake --build $(BLE_BUILD_DIR) $(if $(strip $(JOBS)),--parallel $(JOBS),)

flash-ble: build-ble dev-tools
	JLINK_ROOT='$(JLINK_ROOT)' ARM_PACK_ROOT='$(ARM_PACK_ROOT)' \
		$(FLASH_PYTHON) -u tools/ap510l_flash.py \
		$(FLASH_PROBE_ARGS) $(BLE_FLASH_BINARY)

ble-hil-test: flash-ble
	JLINK_ROOT='$(JLINK_ROOT)' $(PYTHON) tools/hil_swo_test.py \
		--cpu-frequency $(TPIU_FREQ) $(HIL_PROBE_ARGS)
	UV_CACHE_DIR='$(abspath build/uv-cache)' \
		$(UV) run --no-project --with bleak==3.0.2 python tools/ble_gatt_test.py

probes:
	$(NSX) probes

ble-controller-check: flash-tools
	JLINK_ROOT='$(JLINK_ROOT)' ARM_PACK_ROOT='$(ARM_PACK_ROOT)' \
		$(FLASH_PYTHON) tools/ap510l_radio.py $(FLASH_PROBE_ARGS) check

ble-controller-install: flash-tools
	@test -n '$(BLE_CONTROLLER_OTA)' || \
		{ echo 'Set BLE_CONTROLLER_OTA=/path/to/cm4_ble_v1p2_ota.bin'; exit 2; }
	JLINK_ROOT='$(JLINK_ROOT)' ARM_PACK_ROOT='$(ARM_PACK_ROOT)' \
		$(FLASH_PYTHON) tools/ap510l_radio.py $(FLASH_PROBE_ARGS) install \
		--confirm-radio-update '$(BLE_CONTROLLER_OTA)'

commands:
	$(NSX_ENV) $(NSX) commands

# What the linker actually kept. make test compiles a hand-maintained source list
# into host binaries and never links the image, so a green test run says nothing
# about whether a subsystem reached the firmware at all. Twice it did not:
# catalog_mount (listed in no firmware target) and the AIC3204/I2S HAL (host fakes
# only, am_hal_i2s never linked). config/image-symbols.json is the contract.
symbols: build
	$(PYTHON) tools/check_symbols.py $(FLASH_ELF) --manifest config/image-symbols.json

size: build
	$(PYTHON) tools/check_memory.py $(FLASH_ELF) $(FLASH_BINARY)

stack-usage: build
	$(PYTHON) tools/check_stack_usage.py $(BUILD_DIR) \
		--budgets config/memory-budgets.json

sbom:
	mkdir -p build/artifacts
	$(NSX_ENV) $(NSX) sbom $(APP_ARGS) --format spdx \
		--output build/artifacts/nsx.spdx.json

test: test-c test-python

test-c: dev-tools
	cmake -S tests/host -B $(HOST_BUILD_DIR) -G Ninja \
		-DCMAKE_BUILD_TYPE=Debug -DENABLE_SANITIZERS=ON \
		-DCMAKE_C_COMPILER=$(HOST_CC)
	cmake --build $(HOST_BUILD_DIR)
	ctest --test-dir $(HOST_BUILD_DIR) --output-on-failure

test-python: dev-tools
	$(FLASH_PYTHON) -m unittest discover -s tests -p 'test_*.py' -v

coverage: dev-tools
	cmake -S tests/host -B $(COVERAGE_BUILD_DIR) -G Ninja \
		-DCMAKE_BUILD_TYPE=Debug -DENABLE_COVERAGE=ON -DCMAKE_C_COMPILER=$(HOST_CC)
	cmake --build $(COVERAGE_BUILD_DIR)
	ctest --test-dir $(COVERAGE_BUILD_DIR) --output-on-failure
	$(GCOVR) --root . --filter src --exclude-unreachable-branches \
		--txt --xml $(COVERAGE_BUILD_DIR)/coverage.xml --fail-under-line 100

format: dev-tools
	$(CLANG_FORMAT) -i src/*.c src/*.h ports/cordio/*.c ports/cordio/*.h tests/*.c
	$(RUFF) check --fix tools tests
	$(RUFF) format tools tests

format-check: dev-tools
	$(CLANG_FORMAT) --dry-run --Werror src/*.c src/*.h ports/cordio/*.c ports/cordio/*.h tests/*.c

python-lint: dev-tools
	$(RUFF) check tools tests
	$(RUFF) format --check tools tests

static-analysis: build dev-tools
	CLANG_TIDY=$(CLANG_TIDY) $(PYTHON) tools/static_analysis.py \
		--compile-commands $(BUILD_DIR)

lint: format-check python-lint static-analysis
	$(FLASH_PYTHON) -m compileall -q tools tests

hooks: dev-tools
	$(PRE_COMMIT) install --install-hooks

ci: check-versions check-dev-tools lock-check lint test build symbols size stack-usage

gdbserver: build
	JLINK_ROOT='$(JLINK_ROOT)' $(PYTHON) tools/run_jlink.py gdbserver -- \
		-device Cortex-M55 -if SWD -speed 1000 \
		$(JLINK_PROBE_ARGS) -port 2331

gdb: build
	arm-none-eabi-gdb $(FLASH_ELF) -ex 'target remote localhost:2331'

clean:
	$(NSX_ENV) $(NSX) clean $(APP_ARGS) --build-dir $(BUILD_DIR)

distclean:
	$(NSX_ENV) $(NSX) clean $(APP_ARGS) --build-dir $(BUILD_DIR) --full

# ---- KIN creative SDK browser host (no hardware) ----
# Edit a sketch, compile it, preview it against the same player ABI the
# device implements. The generic rule lets WASM point at any sketch dir;
# the existing starter rule above keeps precedence for its own path.
#   make WASM_CC=/opt/homebrew/bin/wasm32-clang WASM=sketches/blank/sketch.wasm sketch
#   make web-preview WEB_WASM=sketches/blank/sketch.wasm
# Point the host at an arbitrary sketch with ?wasm=/path/to/sketch.wasm.
WEB_WASM ?= sketches/blank/sketch.wasm
WEB_PORT ?= 8123

sketches/%/sketch.wasm: sketches/%/sketch.c platform/wasm/player_api.h
	$(WASM_CC) --target=wasm32 -Oz -nostdlib \
		-Wl,--no-entry -Wl,--allow-undefined \
		-Iplatform/wasm $< -o $@

.PHONY: web-preview web-test

web-preview: $(WEB_WASM)
	node platform/web/serve.mjs --port $(WEB_PORT) --wasm /$(WEB_WASM)

web-test:
	node --test platform/web/host.test.mjs
