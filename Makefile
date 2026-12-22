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
UVX ?= .venv/bin/uvx
CARGO ?= cargo
RTIC_TARGET_DIR ?= $(abspath build/rtic)
# The Rust host tools (catalog-ingest, kin-provision, provision-emmc) live in
# rust/tools with their own committed Cargo.lock; build products go under
# build/host-tools-rust, never into the tracked tree.
HOST_TOOLS_TARGET_DIR ?= $(abspath build/host-tools-rust)
HOST_TOOLS_MANIFEST := rust/tools/Cargo.toml
HOST_TOOLS_BIN := $(HOST_TOOLS_TARGET_DIR)/debug
JLINK_ROOT ?=
ARM_PACK_ROOT ?=
BUILD_DIR ?= build/gcc-debug
HOST_BUILD_DIR ?= build/host-tests
COVERAGE_BUILD_DIR ?= build/coverage
BLE_CONTROLLER_OTA ?=
# Integration 1: there is ONE scheduled image. The `*-ble` names survive only
# as aliases onto the default build tree so existing gate names do not break;
# no second ELF, toolchain configure or fallback image exists.
BLE_BUILD_DIR ?= $(BUILD_DIR)
# preflight fans its four arms out to this many parallel jobs. The arms touch
# disjoint build dirs (lint reads compile DBs, test-c and test-c-gcc build
# host-tests vs host-tests-gcc), so this is pure wall-clock win, not
# over-subscription. Set to 1 for a strictly sequential, log-linear run.
PREFLIGHT_JOBS ?= 4
WASI_SDK_PATH ?=
# Prefer a wasm32-capable clang on PATH; a bare `clang` is not one on macOS.
# This is discovery, not a new pin: host.test.mjs still fails loudly when the
# resolved compiler cannot target wasm32.
WASM_CC ?= $(if $(strip $(WASI_SDK_PATH)),$(WASI_SDK_PATH)/bin/clang,$(shell command -v wasm32-clang 2>/dev/null || command -v clang))
WASM ?= sketches/starter/sketch.wasm
AOT_MODEL ?= models/audio_cmd_int8.tflite
AOT_GOLDEN ?= models/audio_cmd_golden.npz
AOT_MODULE_NAME ?= audio_cmd_aot
AOT_PLATFORM ?= apollo510_evb
HELIA_AOT_VERSION ?= 0.18.0

export PATH := $(abspath .venv/bin):$(PATH)
# The Arm release string and its checksums live only in config/tool-versions.json.
# Deriving the local toolchain glob from that pin keeps `make` and CI from
# disagreeing about which toolchain is the verified one.
ARM_GCC_RELEASE := $(shell $(PYTHON) -c 'import json; print(json.load(open("config/tool-versions.json"))["arm_gcc_release"])')
LOCAL_TOOLCHAIN := $(wildcard .toolchains/arm-gnu-toolchain-$(ARM_GCC_RELEASE)-*-arm-none-eabi/bin)
ifneq ($(strip $(LOCAL_TOOLCHAIN)),)
export PATH := $(abspath $(firstword $(LOCAL_TOOLCHAIN))):$(PATH)
HAVE_TOOLCHAIN := 1
else ifneq ($(shell which arm-none-eabi-gcc 2>/dev/null),)
HAVE_TOOLCHAIN := 1
else
HAVE_TOOLCHAIN := 0
endif

FLASH_PYTHON := .venv/bin/python
DEV_TOOLS_STAMP := .venv/.dev-tools
FLASH_BINARY := $(BUILD_DIR)/branchos.bin
FLASH_ELF := $(BUILD_DIR)/branchos
BLE_FLASH_BINARY := $(BLE_BUILD_DIR)/branchos.bin
BLE_FLASH_ELF := $(BLE_BUILD_DIR)/branchos
BLE_TOOLCHAIN_FILE := $(abspath cmake/nsx/toolchains/arm-none-eabi-gcc.cmake)

ifneq ($(strip $(JOBS)),)
JOB_ARGS := --parallel $(JOBS)
endif

ifneq ($(strip $(PROBE)),)
# THREE tools, TWO spellings: tools/ap510l_flash.py takes --serial, while
# tools/rtt_log.py and tools/hil_test.py both take --probe-serial. One variable
# for all three is how `make view`, `make run` and `make hil-test` came to fail
# with "unrecognized arguments" the first time anybody named a probe.
FLASH_PROBE_ARGS := --serial $(PROBE)
PYLINK_PROBE_ARGS := --probe-serial $(PROBE)
JLINK_PROBE_ARGS := -SelectEmuBySN $(PROBE)
endif

.DEFAULT_GOAL := build

.PHONY: help check-versions check-dev-tools check-pins check-ble-artifacts check-hardware setup \
	setup-hardware bootstrap-macos dev-tools flash-tools \
	ble-controller-check ble-controller-install \
	sketch wasm-reload ui-preview \
	model-aot kdp-fixtures catalog-ingest host-tools \
	update-python-lock lock-check \
	configure configure-debug configure-release build-debug build compile \
	build-release configure-ble build-ble build-ble-miniBLE flash-ble desktop \
	flash view run hil-test ble-hil-test probes size size-ble \
	arachnid arachnid-ble stack-usage \
	test test-c test-c-gcc test-python test-rust test-host-tools test-suite coverage preflight \
	ci-software check-generated \
	format format-check python-lint \
	static-analysis lint hooks ci gdbserver gdb clean distclean

help:
	@printf '%s\n' \
		'AP510D Lite development commands' \
		'' \
		'  make setup       Install dev tools, configure Ninja' \
		'  make setup-hardware  Also validate J-Link, GDB, and Apollo DFP' \
		'  make bootstrap-macos Install open-source prerequisites, then run setup' \
		'  make             Incremental compile/link (same as make build)' \
		'  make flash       Build and program through J-Link' \
		'  make ble-controller-check  Validate installed CM4 BLE firmware' \
		'  make BLE_CONTROLLER_OTA=... ble-controller-install  Install signed BLE OTA' \
		'  make view        Stream RTT output without resetting (observe a live device)' \
		'  make run         Flash, reset, and open the RTT console (resets on attach)' \
		'  make sketch      Compile the editable C UI sketch to WebAssembly' \
		'  make wasm-reload Hot-reload WASM=<file> over the attached J-Link' \
		'  make model-aot   Regenerate models/audio_cmd_int8.tflite and compile it to modules/audio_cmd_aot via heliaAOT' \
		'  make ui-preview  Mirror the live 240x240 framebuffer to a browser' \
		'  make catalog-ingest MUSIC=<dir> OUT=<dir>' \
		'                    Audio folder -> pica pack + catalog.assets.json + audio/' \
		'                    -> a provisionable image (MUSIC and OUT are required)' \
		'  make test        Run host-side C and Python unit tests' \
		'  make test-suite  Categorised test suite with timing and summary' \
		'    SUITE_ARGS: --quick, --full, --audio, --ble, --kdp, --core' \
		'  make ci          Run the local CI quality gate' \
		'  make build-debug Configure/build an inspectable Debug image' \
		'  make build-ble   Alias: build/check the one scheduled image (BLE included)' \
		'  make flash-ble   Program the Bluetooth image through J-Link' \
		'  make gdbserver   Start the J-Link GDB server' \
		'  make gdb         Attach arm-none-eabi-gdb in another terminal' \
		'  make hil-test    Flash and require a passing RTT heartbeat' \
		'  make ble-hil-test Flash, prove advertising startup, and exercise encrypted GATT' \
		'  make probes      List connected J-Link probes' \
		'  make size        Report and enforce firmware memory budgets' \
		'  make stack-usage Report and enforce static stack-frame budgets' \
		'  make hooks       Install the checked-in pre-commit/pre-push hooks' \
		'  make clean       Clean compiled objects' \
		'  make distclean   Remove the board build directory' \
		'' \
		'Optional: JOBS=8 PROBE=<serial>'


check-versions:
	$(PYTHON) tools/check_versions.py

check-dev-tools: dev-tools
	$(PYTHON) tools/check_versions.py --dev-tools

# leafos (the deterministic OS core) and kin-engines (the colour rasteriser and
# the KDP op table) are consumed as vendored copies at a pinned commit, not as
# submodules -- see docs/PINS.md. Nothing in src/ names either library yet, so
# without this leg a green `make ci` says nothing about whether the platform has
# drifted from the tree it claims to consume. The check is offline and needs no
# git: it recomputes each vendored file's git blob sha against
# third_party/PINS.json, then re-renders the marked fields in docs/PINS.md from
# that manifest and the pin identity in tools/check_pins.py. It fails on a
# modified, missing or extra file and on a stale generated doc value; the fix
# is never to hand-edit third_party/ or docs/PINS.md -- change it upstream,
# re-vendor and run `python3 tools/check_pins.py --write`. The second leg is a
# negative control: a one-byte drift in a scratch doc must be rejected.
check-pins:
	$(PYTHON) tools/check_pins.py
	$(PYTHON) tools/check_pins.py --selftest

# check-ble-artifacts pins the first-party BLE transport bytes and the vendor
# controller descriptor. The controller .bin is a gitignored board extraction;
# when it is absent the descriptor hash is pinned but byte verification is
# explicitly reported as not performed.
check-ble-artifacts:
	$(PYTHON) tools/check_ble_artifacts.py

# check-pins proves the vendored trees are the pinned commits. This proves the
# artefacts this repo COPIES out of them are still those bytes: the frozen KDP
# wire table (src/kdp_protocol_table.inc), the guest sketch ABI
# (platform/wasm/player_api.h) and both conformance vectors. They were hand-held
# copies once and all three had drifted from the pin (a v0.5.0 vector, a 24-op
# table against the pin's 40, an ABI header claiming a generator that did not
# exist here); now each is DERIVED, and this fails by name when a committed copy
# stops matching its derivation. Rewrite them from the pin with
# `python3 tools/check_generated.py --write`.
check-generated:
	$(PYTHON) tools/check_generated.py

check-hardware:
	JLINK_ROOT='$(JLINK_ROOT)' ARM_PACK_ROOT='$(ARM_PACK_ROOT)' \
		$(PYTHON) tools/check_versions.py --hardware

setup: check-versions check-dev-tools configure

setup-hardware: setup check-hardware

bootstrap-macos:
	tools/bootstrap_macos.sh

dev-tools flash-tools: $(DEV_TOOLS_STAMP)

$(DEV_TOOLS_STAMP): requirements-dev.txt
	$(PYTHON) -m venv .venv
	$(FLASH_PYTHON) -m pip install --require-hashes -r requirements-dev.txt
	@touch $@

sketch: $(WASM)

sketches/starter/sketch.wasm: sketches/starter/sketch.c platform/wasm/player_api.h
	$(WASM_CC) --target=wasm32 -Oz -nostdlib \
		-Wl,--no-entry -Wl,--allow-undefined \
		-Iplatform/wasm $< -o $@

wasm-reload: $(WASM) build dev-tools
	JLINK_ROOT='$(JLINK_ROOT)' $(FLASH_PYTHON) tools/wasm_hot_reload.py \
		--elf $(FLASH_ELF) $(if $(strip $(PROBE)),--serial $(PROBE),) $(WASM)

# heliaAOT: compile the .tflite fixture to deterministic static C
# (modules/audio_cmd_aot). Runs on the host; the generated module is what
# the firmware links, so this only needs to happen when the model changes.
# Pin the compiler version so generated code stays byte-reproducible.
model-aot: dev-tools
	cd models && \
		$(abspath $(UV)) run --no-project --python 3.12 --with 'helia-aot==$(HELIA_AOT_VERSION)' \
			python generate_audio_cmd_model.py
	$(abspath $(UVX)) --from 'helia-aot==$(HELIA_AOT_VERSION)' helia-aot convert \
		--model.path $(AOT_MODEL) \
		--module.path modules \
		--module.name $(AOT_MODULE_NAME) \
		--module.type nsx \
		--module.prefix aot \
		--platform.name $(AOT_PLATFORM) \
		--test.enabled \
		--test.golden-data $(AOT_GOLDEN) \
		--force

ui-preview: build dev-tools
	JLINK_ROOT='$(JLINK_ROOT)' $(FLASH_PYTHON) tools/ui_preview.py \
		--elf $(FLASH_ELF) $(if $(strip $(PROBE)),--serial $(PROBE),)

# KDP conformance corpus: re-encode with the real C encoder/transport and
# regenerate tests/fixtures/kdp/ (frames, streams, dumps, JSON oracles).
kdp-fixtures: dev-tools
	$(FLASH_PYTHON) tools/kdp_fixtures.py

# Audio folder -> pack + manifest + audio tree -> provisionable image.
#
# This is the surviving ingest path, and it is Rust over the owned kin-lib
# rlibs (rust/tools): catalog-ingest derives the picauthor JSONL master from
# the FOLDER (the only part no pica tool can do), runs the vendored Rust
# picauthor (import/check/pack/manifest) from third_party/kin-audio/pica, and
# builds the littlefs image with kin-provision (the firmware's own formatter
# and writer compiled for the host). No SQLite, no --db, no Python in the
# chain. docs/CATALOG.md §9 has the pipeline and what is still unproven.
#
#   make catalog-ingest MUSIC=~/Music OUT=build/catalog
#   make catalog-ingest MUSIC=~/Music OUT=build/catalog TRANSCODE=1
MUSIC ?=
OUT ?= build/catalog
TRANSCODE ?=
IMG_BYTES ?=

# Build the three Rust host binaries. --locked: the path deps are the sibling
# kin-lib rlibs (../../../kin-lib) and the workspace has zero third-party
# crates, so Cargo.lock is the whole dependency set.
host-tools:
	CARGO_TARGET_DIR=$(HOST_TOOLS_TARGET_DIR) $(CARGO) build --locked \
		--manifest-path $(HOST_TOOLS_MANIFEST)

catalog-ingest: host-tools
	@test -n "$(MUSIC)" || { printf '%s\n' 'set MUSIC=<directory of audio files>'; exit 2; }
	$(HOST_TOOLS_BIN)/catalog-ingest --music "$(MUSIC)" --out "$(OUT)" \
		$(if $(strip $(TRANSCODE)),--transcode,) \
		$(if $(strip $(IMG_BYTES)),--bytes $(IMG_BYTES),)

# --upgrade refreshes unpinned transitive deps; direct tool pins (==) are
# fixed by requirements-dev.in and never move.
update-python-lock: dev-tools
	$(FLASH_PYTHON) -m piptools compile --generate-hashes --allow-unsafe --strip-extras \
		--upgrade --output-file requirements-dev.txt requirements-dev.in

LOCK_CHECK_OUT ?= build/lock-check-requirements.txt

# Verify requirements-dev.txt is still the output of pip-compile against
# requirements-dev.in.
#
# THE OUTPUT FILE IS SEEDED WITH THE LOCK, AND THAT IS THE WHOLE CHECK. pip-tools
# preserves the versions already pinned in its --output-file unless --upgrade is
# passed; compiling into a scratch path instead (which this target did until
# 2026-11-13) re-resolves every transitive dependency from scratch, so the diff
# went red the day after ANY upstream release. It had been failing on
# identify 2.6.19 -> 2.6.20 for weeks, which meant `make ci` — and therefore CI —
# could never be green, and the usual response to it (regenerate the lock) is
# exactly the treadmill it looks like: refresh today, red again next week.
#
# Seeded, the check asks the question a lock check can actually answer: is this
# file the compile output of THIS .in, with its pins held? A new or changed
# requirement, or a hand-edited lock, still fails it. A dependency that released
# overnight does not, because the lock is allowed to say "this is the version I
# chose" — that is what a lock is for.
lock-check: dev-tools
	@mkdir -p $(dir $(LOCK_CHECK_OUT))
	@cp requirements-dev.txt $(LOCK_CHECK_OUT)
	$(FLASH_PYTHON) -m piptools compile --generate-hashes --allow-unsafe --strip-extras \
		--output-file $(LOCK_CHECK_OUT) requirements-dev.in >/dev/null
	@# Two lines are normalised away on BOTH sides before the diff, because neither
	@# is a property of the lock: our own output path, and the "autogenerated by
	@# pip-compile with Python X.Y" header, which records the interpreter of the
	@# machine that last ran the tool rather than anything about the pins. Without
	@# that, a developer on 3.14 compares a lock written on 3.12 and the check
	@# fails on the weather.
	@sed -e 's|$(LOCK_CHECK_OUT)|requirements-dev.txt|' \
		-e 's|^# This file is autogenerated by pip-compile with Python .*|# This file is autogenerated by pip-compile|' \
		$(LOCK_CHECK_OUT) > $(LOCK_CHECK_OUT).norm
	@sed -e 's|^# This file is autogenerated by pip-compile with Python .*|# This file is autogenerated by pip-compile|' \
		requirements-dev.txt > $(LOCK_CHECK_OUT).committed
	@if ! diff -q $(LOCK_CHECK_OUT).norm $(LOCK_CHECK_OUT).committed >/dev/null; then \
		echo "ERROR: requirements-dev.txt is out of sync with requirements-dev.in"; \
		echo "Run 'make update-python-lock' and commit the refreshed lock."; \
		diff $(LOCK_CHECK_OUT).norm $(LOCK_CHECK_OUT).committed | head -40; \
		exit 1; \
	fi
	@echo "lock-check: requirements-dev.txt is in sync"

configure: configure-debug

configure-debug:
	cmake --preset gcc-debug

configure-release:
	cmake --preset gcc-release

build compile: build-debug

build-debug: configure-debug
	MAKEFLAGS= cmake --build --preset gcc-debug $(JOB_ARGS)

DESKTOP_BUILD_DIR ?= build/desktop
desktop/build/AppIcon.icns: desktop/make_icon.py
	$(PYTHON) desktop/make_icon.py

desktop: desktop/build/AppIcon.icns
	cmake -S desktop -B $(DESKTOP_BUILD_DIR) -G Ninja
	cmake --build $(DESKTOP_BUILD_DIR)
	cmake --build $(DESKTOP_BUILD_DIR) --target install-app

build-release: configure-release
	cmake --build --preset gcc-release $(if $(strip $(JOBS)),--parallel $(JOBS),)

flash: build dev-tools
	JLINK_ROOT='$(JLINK_ROOT)' ARM_PACK_ROOT='$(ARM_PACK_ROOT)' \
		$(FLASH_PYTHON) -u tools/ap510l_flash.py \
		$(FLASH_PROBE_ARGS) $(FLASH_BINARY)

view:
	JLINK_ROOT='$(JLINK_ROOT)' $(FLASH_PYTHON) tools/rtt_log.py --no-reset \
		--elf $(FLASH_ELF) $(PYLINK_PROBE_ARGS)

run: flash
	JLINK_ROOT='$(JLINK_ROOT)' $(FLASH_PYTHON) tools/rtt_log.py \
		--elf $(FLASH_ELF) $(PYLINK_PROBE_ARGS)

hil-test: flash
	JLINK_ROOT='$(JLINK_ROOT)' $(FLASH_PYTHON) tools/hil_test.py \
		--elf $(FLASH_ELF) $(PYLINK_PROBE_ARGS)

# Kept as an alias target name only: `AP510_ENABLE_BLE` no longer exists and
# there is no second configuration to set up. Use the one gcc-debug image.
configure-ble: configure-debug

# The linked image is the gate, not a source-list grep. These assertions
# prove miniBLE and CDC reached the ONE ELF, that no legacy-scheduler/Cordio runtime
# did, that there is exactly one KDP lock implementation, and that objcopy
# produced a flashable image. No assertion here is skippable.
build-ble-miniBLE: configure-ble
	cmake --build $(BLE_BUILD_DIR) $(if $(strip $(JOBS)),--parallel $(JOBS),)
	@echo 'one-image ELF symbols:'
	@for sym in g_mini_ble_health ble_mini_host_poll ble_mini_host_init \
		cdc_protocol_init usb_cdc_task system_tasks_ble_housekeeping \
		system_tasks_usb_poll ui_source_tick; do \
		arm-none-eabi-nm $(BLE_FLASH_ELF) | grep -Eq "[[:space:]]$${sym}$$" || \
			{ echo "FAIL: required symbol $${sym} missing from $(BLE_FLASH_ELF)"; exit 1; }; \
	done
	@if arm-none-eabi-nm $(BLE_FLASH_ELF) | grep -Eq '[[:space:]](xTask|vTask|pvPortMalloc|vPortFree|NSX_CORDIO|hciEvtStats)'; then \
		echo 'FAIL: legacy-scheduler/Cordio symbol in the image'; exit 1; \
	fi
	@lock_defs=$$(arm-none-eabi-nm --defined-only $(BLE_FLASH_ELF) | \
		grep -Ec '[[:space:]]kdp_lock_(init|acquire|release)$$'); \
		test "$$lock_defs" -eq 3 || \
			{ echo "FAIL: expected 3 kdp_lock_* definitions (one owner), got $$lock_defs"; exit 1; }
	@test -s '$(BLE_FLASH_BINARY)' || \
		{ echo 'FAIL: $(BLE_FLASH_BINARY) is missing or empty'; exit 1; }
	@echo 'one image: BLE + CDC + UI symbols present, no scheduler, one lock owner, .bin non-empty'

build-ble: build-ble-miniBLE

flash-ble: build-ble dev-tools
	JLINK_ROOT='$(JLINK_ROOT)' ARM_PACK_ROOT='$(ARM_PACK_ROOT)' \
		$(FLASH_PYTHON) -u tools/ap510l_flash.py \
		$(FLASH_PROBE_ARGS) $(BLE_FLASH_BINARY)

# The HIL gate exercises the shipping miniBLE image.
ble-hil-test: flash-ble
	JLINK_ROOT='$(JLINK_ROOT)' $(FLASH_PYTHON) tools/hil_test.py \
		$(HIL_PROBE_ARGS)
# GATT-half central: tools/ble_trace.py (raw pyobjc CoreBluetooth), NOT bleak
# in the TCC bundle. Diagnosed 2026-08-16 (docs/MAC_BLE_HOST.md §4): the Mac
# stack intermittently accepts the LL link but never drives ATT — and the
# wedge is aggravated by the bundle identity (LSBackgroundOnly without a
# bluetooth-central background mode) while it also involves bleak. The raw
# pyobjc path (ble_liveness/ble_trace) has passed every good-window run, so
# the gate's central is the proven path; the verdict label is the pass/fail
# (--require att-fine -> exit 2 on any other verdict).
	$(FLASH_PYTHON) tools/ble_trace.py --require att-fine \
		--jsonl /tmp/ble-hil-trace.jsonl

probes:
	JLINK_ROOT='$(JLINK_ROOT)' $(FLASH_PYTHON) tools/list_probes.py

# ARACHNID — the consolidated debug framework (breakpoints, watchpoints,
# registers, memory, trace, CM4 probe, BLE radio health). One tool, one probe.
#   make arachnid ARGS="regs"
#   make arachnid ARGS="wp set s_advertising rw"
#   make arachnid ARGS="health --recover"
arachnid:
	JLINK_ROOT='$(JLINK_ROOT)' $(FLASH_PYTHON) -u tools/arachnid.py \
		--elf $(FLASH_ELF) $(if $(strip $(PROBE)),--serial $(PROBE),) $(ARGS)

# arachnid against the flashed BLE image:
#   make arachnid-ble ARGS="health" PROBE=1160003512
arachnid-ble:
	JLINK_ROOT='$(JLINK_ROOT)' $(FLASH_PYTHON) -u tools/arachnid.py \
		--elf $(BLE_FLASH_ELF) $(if $(strip $(PROBE)),--serial $(PROBE),) $(ARGS)

ble-controller-check: flash-tools
	JLINK_ROOT='$(JLINK_ROOT)' ARM_PACK_ROOT='$(ARM_PACK_ROOT)' \
		$(FLASH_PYTHON) tools/ap510l_radio.py $(FLASH_PROBE_ARGS) check

ble-controller-install: flash-tools
	@test -n '$(BLE_CONTROLLER_OTA)' || \
		{ echo 'Set BLE_CONTROLLER_OTA=/path/to/cm4_btdm_v1p4p0_ota.bin'; exit 2; }
	JLINK_ROOT='$(JLINK_ROOT)' ARM_PACK_ROOT='$(ARM_PACK_ROOT)' \
		$(FLASH_PYTHON) tools/ap510l_radio.py $(FLASH_PROBE_ARGS) install \
		--confirm-radio-update '$(BLE_CONTROLLER_OTA)'


	@echo "  make ci"

# What the linker actually kept. make test compiles a hand-maintained source list
# into host binaries and never links the image, so a green test run says nothing
# about whether a subsystem reached the firmware at all. Twice it did not:
# catalog_mount (listed in no firmware target) and the AIC3204/I2S HAL (host fakes
# only, am_hal_i2s never linked). config/image-symbols.json is the contract.
symbols: build
	$(PYTHON) tools/check_symbols.py $(FLASH_ELF) --manifest config/image-symbols.json

size: build
	$(PYTHON) tools/check_memory.py $(FLASH_ELF) $(FLASH_BINARY)

size-ble: build-ble
	$(PYTHON) tools/check_memory.py $(BLE_FLASH_ELF) $(BLE_FLASH_BINARY) \
		--budgets config/memory-budgets-ble.json

stack-usage: build
	$(PYTHON) tools/check_stack_usage.py $(BUILD_DIR) \
		--budgets config/memory-budgets.json --elf $(FLASH_ELF)

test: test-c test-python test-host-tools

# The Rust host tools: the ported test_audio_paths vectors, the ingest / index
# / geometry vectors and the CLI golden rows (including catalog-ingest end to
# end and the eMMC raw write against a stand-in LUN). --locked, build products
# under build/host-tools-rust; the vendored picauthor the CLI row invokes is
# built from third_party/kin-audio/pica/tools/rust on first use.
test-host-tools:
	CARGO_TARGET_DIR=$(HOST_TOOLS_TARGET_DIR) $(CARGO) test --locked \
		--manifest-path $(HOST_TOOLS_MANIFEST)

# CTest's `MAKEFLAGS` jobserver handshake breaks GNU make 3.81's pipe
# jobserver when `make ci` fans its legs out with -j. CTest still runs the same
# rows with -j 4; it just does not borrow make's tokens.
test-c: dev-tools
	cmake -S tests/host -B $(HOST_BUILD_DIR) -G Ninja \
		-DCMAKE_BUILD_TYPE=Debug -DENABLE_SANITIZERS=ON \
		-DCMAKE_C_COMPILER=$(HOST_CC)
	MAKEFLAGS= cmake --build $(HOST_BUILD_DIR)
	MAKEFLAGS= ctest --test-dir $(HOST_BUILD_DIR) --output-on-failure -j 4

# Compiler-parity host tests: CI builds the host suite with GCC while the
# local default is Apple clang, and the two genuinely differ (__int128
# pedantic, _Alignof(max_align_t), -Wpragmas strictness). Run this before
# pushing — it catches what `make ci` won't. -Wno-pragmas suppresses the
# gcc-15-only vendor-header pragma noise (gcc-13/CI doesn't emit it).
# NOTE: homebrew GCC has no libasan on macOS, so sanitizers are off here.
# GCC-parity compiler: prefer the pinned homebrew name (macOS), fall back to
# the platform default `gcc` — Ubuntu runners ship only `gcc`. The point is a
# second, independent compiler vs the default Apple Clang, not a version pin.
_GCC_15 := $(shell command -v gcc-15 >/dev/null 2>&1 && echo gcc-15 || echo gcc)
HOST_CC_GCC ?= $(_GCC_15)
GCC_HOST_BUILD_DIR ?= build/host-tests-gcc

test-c-gcc: dev-tools
	cmake -S tests/host -B $(GCC_HOST_BUILD_DIR) -G Ninja \
		-DCMAKE_BUILD_TYPE=Debug -DENABLE_SANITIZERS=OFF \
		-DCMAKE_C_COMPILER=$(HOST_CC_GCC) \
		-DCMAKE_C_FLAGS=-Wno-pragmas
	cmake --build $(GCC_HOST_BUILD_DIR)
	ctest --test-dir $(GCC_HOST_BUILD_DIR) --output-on-failure -j 4

# Local pre-push gate: full lint (incl. clang-tidy) + tests + GCC parity.
# `make ci` adds the build/size/size-ble legs; this is the fast honest gate.
preflight:
	+@$(MAKE) -j$(PREFLIGHT_JOBS) preflight-jobs

.PHONY: preflight-jobs
preflight-jobs: lint test test-c-gcc

test-python: dev-tools
	$(FLASH_PYTHON) -m unittest discover -s tests -p 'test_*.py' -v

# The Rust half of the RTIC runtime. Both legs are --locked: the exact
# dependency bytes are pinned by the Cargo.lock digest in the single pin
# authority (third_party/PINS.json, maintained by tools/check_pins.py).
# CARGO_TARGET_DIR keeps build products under build/, never in the tree.
test-rust:
	CARGO_TARGET_DIR=$(RTIC_TARGET_DIR) $(CARGO) check --locked \
		--target thumbv8m.main-none-eabihf \
		--manifest-path rust/rtic/Cargo.toml
	CARGO_TARGET_DIR=$(RTIC_TARGET_DIR) $(CARGO) test --locked \
		--manifest-path rust/rtic/Cargo.toml

test-suite: dev-tools
	tests/run_suite.sh $(SUITE_ARGS)

# Coverage floor: raised deliberately over time as host test coverage grows.
# The gcov negative-hits parse-error is a known GCC bug (#68080) — ignore it.
coverage: dev-tools
	rm -rf $(COVERAGE_BUILD_DIR)
	cmake -S tests/host -B $(COVERAGE_BUILD_DIR) -G Ninja \
		-DCMAKE_BUILD_TYPE=Debug -DENABLE_COVERAGE=ON -DCMAKE_C_COMPILER=$(HOST_CC)
	cmake --build $(COVERAGE_BUILD_DIR)
	ctest --test-dir $(COVERAGE_BUILD_DIR) --output-on-failure -j 4
	$(GCOVR) --root . --filter src --exclude-unreachable-branches \
		--gcov-ignore-parse-errors=negative_hits.warn_once_per_file \
		--txt --xml $(COVERAGE_BUILD_DIR)/coverage.xml --fail-under-line 75

format: dev-tools
	$(CLANG_FORMAT) -i src/*.c src/*.h ports/miniBLE/*.c ports/miniBLE/*.h tests/*.c
	$(RUFF) check --fix tools tests models
	$(RUFF) format tools tests models

format-check: dev-tools
	$(CLANG_FORMAT) --dry-run --Werror src/*.c src/*.h ports/miniBLE/*.c ports/miniBLE/*.h tests/*.c

python-lint: dev-tools
	$(RUFF) check tools tests models
	$(RUFF) format --check tools tests models

static-analysis: build dev-tools
	CLANG_TIDY=$(CLANG_TIDY) $(PYTHON) tools/static_analysis.py \
		--compile-commands $(BUILD_DIR)

lint: format-check python-lint static-analysis
	$(FLASH_PYTHON) -m compileall -q tools tests

hooks: dev-tools
	$(PRE_COMMIT) install --install-hooks

# The software gate always runs the SAME host build dir (build/host-tests):
# one configure, one build, one CTest pass, plus the Python suite. Neither the
# GCC-parity arm (build/host-tests-gcc, in `make preflight`) nor the instrumented
# coverage floor (build/coverage) is repeated here. `check-versions` is in the
# Arm leg only: that tool requires arm-none-eabi-gcc even to start, so including
# it here (or in `check-dev-tools`, which calls it) would abort before any host
# test could run. Both version checks stay in the Arm leg.
CI_SOFTWARE := check-pins check-ble-artifacts check-generated lock-check format-check python-lint test test-rust
ci-software: $(CI_SOFTWARE)

# The gate legs are independent readers except for the shared `dev-tools` and
# `build` prerequisites, which a single recursive make resolves ONCE. No two
# legs compile into the same build dir: test-c owns build/host-tests,
# test-rust owns build/rtic, lock-check owns build/lock-check-*, and the
# firmware build/symbols/size/stack-usage chain owns build/gcc-debug. Running
# them in one -j graph is wall-clock win without a writer race.
CI_JOBS ?= 4
CI_LEGS := check-versions check-dev-tools check-pins check-ble-artifacts check-generated lock-check lint test test-rust web-test build symbols size stack-usage

# ci: the full local gate. Without ARM gcc it still runs the entire software
# gate, then FAILS: a green `make ci` must never claim the firmware legs ran.
# `make ci-software` is the explicitly software-only opt-out.
ifeq ($(HAVE_TOOLCHAIN),1)
ci:
	+@$(MAKE) --no-print-directory -j$(CI_JOBS) $(CI_LEGS)
# ci-full: an alias of `ci` for callers that used the old name. Same legs,
# NO hardware: flash, hil-test and ble-hil-test are owner-only
# (constraints.json#hardware.flash), never a local make gate.
ci-full: ci
else
ci: ci-software
	@echo "ci: FAIL: ARM toolchain not found — host CTest and Python passed, but build/symbols/size/stack-usage/static-analysis did NOT run" >&2
	@echo "ci: use 'make ci-software' for a deliberately software-only gate, or install the pinned Arm GCC and rerun 'make ci'" >&2
	@exit 1
ci-full: check-versions check-dev-tools check-pins check-ble-artifacts check-generated lock-check lint test test-rust web-test build symbols size stack-usage
endif

# dev: fast iteration target — configure + build only, no gates, no checks.
# Use during active development for instant feedback. Not a substitute for ci.
dev: configure-debug
	cmake --build --preset gcc-debug $(JOB_ARGS)
	@echo "dev: build complete (no gates run — use 'make ci' before committing)" 

gdbserver: build
	JLINK_ROOT='$(JLINK_ROOT)' $(PYTHON) tools/run_jlink.py gdbserver -- \
		-device Cortex-M55 -if SWD -speed 1000 \
		$(JLINK_PROBE_ARGS) -port 2331

gdb: build
	arm-none-eabi-gdb $(FLASH_ELF) -ex 'target remote localhost:2331'

# Everything under build/, except the uv package cache (keeping it means the
# next HIL gate does not re-resolve bleak from the network; distclean removes
# that too). build/ has accumulated dirs no Makefile target produces anymore
# (ble-check, creative-check, gcc-nogfx, ...) and a fixed list kept missing
# them, so sweep by discovery instead of enumeration.
clean:
	find build -mindepth 1 -maxdepth 1 -type d ! -name uv-cache -exec rm -rf {} +

distclean:
	$(NSX_ENV) $(NSX) clean $(APP_ARGS) --build-dir $(BUILD_DIR) --full

# ---- KIN creative SDK browser host (no hardware) ----
# Edit a sketch, compile it, preview it against the same player ABI the
# device implements. The generic rule lets WASM point at any sketch dir;
# the existing starter rule above keeps precedence for its own path.
#   make WASM_CC=/opt/homebrew/bin/wasm32-clang WASM=sketches/blank/sketch.wasm sketch
#   make web-preview WEB_WASM=sketches/blank/sketch.wasm
# web-test is a CI leg: pass the same WASM_CC the sketch rule uses. The test
# file resolves WASI_SDK_PATH -> clang itself only when WASM_CC is unset, and
# fails loudly (never skips) when the compiler cannot be found.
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
	WASM_CC='$(WASM_CC)' node --test platform/web/host.test.mjs
