# SPDX-License-Identifier: BSD-3-Clause
# One authority for the branchOS streetpass adapter target, shared by the host
# test build (tests/host is its own CMake root) and the firmware build. The
# portable kin-streetpass/1 engine lives in ../kin-wireless/streetpass (single C
# implementation, golden-vector tested there); this adapter adds no RF, HCI, pin
# or wire access. On the installed BTDM v1.4.0 (docs/STATUS.md:179-187: NO PAwR)
# PaWr entry points return PAWR_TRANSPORT_UNSUPPORTED (2).
#
# Callers set _STREETPASS_ADAPTER_ROOT to the branchOS repository root before
# including this file.
if(NOT DEFINED _STREETPASS_ADAPTER_ROOT OR NOT EXISTS "${_STREETPASS_ADAPTER_ROOT}/src/streetpass_adapter.c")
    message(FATAL_ERROR "StreetpassAdapter.cmake requires _STREETPASS_ADAPTER_ROOT (branchOS root)")
endif()
# The vendored kin-wireless pin is the self-contained source for pinned commit
# views (CI/integration); the workspace sibling is the same commit on a desk.
# tools/check_pins.py proves the vendored bytes equal the pinned kin-wireless
# commit, so this never introduces a second hand-maintained implementation.
set(_STREETPASS_ENGINE_ROOT "${_STREETPASS_ADAPTER_ROOT}/third_party/kin-wireless/streetpass")
if(NOT EXISTS "${_STREETPASS_ENGINE_ROOT}/include/streetpass/streetpass_abi.h")
    set(_STREETPASS_ENGINE_ROOT "${_STREETPASS_ADAPTER_ROOT}/../kin-wireless/streetpass")
endif()
if(NOT EXISTS "${_STREETPASS_ENGINE_ROOT}/include/streetpass/streetpass_abi.h")
    message(FATAL_ERROR
        "portable streetpass engine not found at the vendored pin or sibling; "
        "this target consumes the single C implementation from kin-wireless")
endif()
add_library(streetpass_adapter STATIC
    "${_STREETPASS_ADAPTER_ROOT}/src/streetpass_adapter.c"
    "${_STREETPASS_ENGINE_ROOT}/src/streetpass_codec.c"
    "${_STREETPASS_ENGINE_ROOT}/src/streetpass_encounter.c"
    "${_STREETPASS_ENGINE_ROOT}/src/streetpass_store.c"
)
target_include_directories(streetpass_adapter PUBLIC
    "${_STREETPASS_ADAPTER_ROOT}/src"
    "${_STREETPASS_ENGINE_ROOT}/include"
    "${_STREETPASS_ENGINE_ROOT}"
)
