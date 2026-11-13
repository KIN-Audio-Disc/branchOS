# Noctilio — the combined RAM budget gate (worklist P0.5 + owner decision).
#
# THE gate. It is the only place where both halves of the device SRAM
# budget are visible at once:
#
#   static RAM   data + bss of every library object, cross-compiled for the
#                device profile (cortex-m55, -Os, MVE backend)
#   buffers      the seven configured buffers of the DEV spectrogram preset,
#                reported by the host binary noc_footprint_query (which uses
#                the SAME preset as test_spectro_footprint.c)
#
#   assert: static RAM + buffers <= NOC_RAM_BUDGET_BYTES (tests/noc_budget.cmake)
#
# Before this, test_size_budget asserted the static half against 190 KiB and
# test_spectro_footprint asserted the buffer half against its own 190 KiB.
# Neither saw the sum, which was ~246 KiB — over budget all along. Both
# halves are still asserted individually (a half that grows past the whole
# budget must fail even if the other half shrinks), but the sum is the gate.
#
# .text is deliberately NOT charged to the budget: it is flash-resident on
# the device. It is printed so the reader can see it is not being hidden.
#
# The device objects are cross-compiled here rather than sized from the host
# build, because a host Debug/ASan archive is 853 KB of instrumentation and
# means nothing on the panel. Skips cleanly — not fails — when the ARM
# toolchain or a size tool is missing.
#
# Inputs (from tests/CMakeLists.txt):
#   SRC_DIR      noctilio/src
#   SRC_LIST     file with the library source list, one path per line
#   ARM_CC       arm-none-eabi-gcc
#   ARM_SIZE     arm-none-eabi-size
#   HOST_LIB     this build's libnoctilio.a (reported, not asserted)
#   HOST_SIZE    size tool for the host archive (reported, not asserted)
#   QUERY_BIN    host binary that prints the DEV preset buffer footprint
#   WORK_DIR     scratch directory for the device objects
#   BUDGET_BYTES optional override; defaults to tests/noc_budget.cmake

if(NOT DEFINED BUDGET_BYTES)
    set(BUDGET_BYTES "")
endif()
include("${CMAKE_CURRENT_LIST_DIR}/noc_budget.cmake")
if(NOT BUDGET_BYTES STREQUAL "")
    # Override hook for exercising the failure path; tests/noc_budget.cmake
    # remains the authority for the shipped gate.
    set(NOC_RAM_BUDGET_BYTES "${BUDGET_BYTES}")
else()
    set(BUDGET_BYTES "${NOC_RAM_BUDGET_BYTES}")
endif()

if(NOT ARM_CC OR NOT EXISTS "${ARM_CC}" OR NOT ARM_SIZE OR NOT EXISTS "${ARM_SIZE}")
    message(STATUS "SIZE_GATE_SKIPPED: arm-none-eabi-gcc/arm-none-eabi-size "
                   "not found; the device footprint is unmeasurable here")
    return()
endif()
if(NOT EXISTS "${SRC_LIST}")
    message(FATAL_ERROR "size gate: source list ${SRC_LIST} missing")
endif()
if(NOT QUERY_BIN OR NOT EXISTS "${QUERY_BIN}")
    message(FATAL_ERROR
        "size gate: the buffer half of the budget is unmeasurable — "
        "noc_footprint_query was not built (looked for '${QUERY_BIN}'). "
        "The combined gate must not pass on the static half alone.")
endif()

file(STRINGS "${SRC_LIST}" _sources)
file(MAKE_DIRECTORY "${WORK_DIR}")

# ── Device-profile compile: all library sources + the MVE backend ─────────
# The host build's backend is whatever preset it is (usually scalar); the
# DEVICE ships MVE, so the backend is substituted rather than inherited.
set(_cflags -Os -mthumb -mcpu=cortex-m55 -mfloat-abi=hard -std=c11
            -fno-omit-frame-pointer -DNOCTILIO_SIMD_mve=1
            "-I${SRC_DIR}/../include" "-I${SRC_DIR}")

set(_objs "")
foreach(_src ${_sources})
    if(_src MATCHES "platform/.*/dsp_backend\\.c")
        continue() # replaced by the MVE backend below
    endif()
    get_filename_component(_name "${_src}" NAME_WE)
    if(NOT _name)
        message(FATAL_ERROR "size gate: empty object name for ${_src}")
    endif()
    file(RELATIVE_PATH _rel "${SRC_DIR}" "${_src}")
    string(REPLACE "/" "_" _tag "${_rel}")
    set(_obj "${WORK_DIR}/${_tag}.o")
    execute_process(
        COMMAND "${ARM_CC}" ${_cflags} -c "${_src}" -o "${_obj}"
        RESULT_VARIABLE _rc OUTPUT_VARIABLE _cc_out ERROR_VARIABLE _cc_err)
    if(_rc)
        message(FATAL_ERROR "size gate: ${ARM_CC} failed on ${_src}\n${_cc_err}")
    endif()
    list(APPEND _objs "${_obj}")
endforeach()
execute_process(
    COMMAND "${ARM_CC}" ${_cflags} -c "${SRC_DIR}/platform/mve/dsp_backend.c"
            -o "${WORK_DIR}/platform_mve_dsp_backend.o"
    RESULT_VARIABLE _rc ERROR_VARIABLE _cc_err)
if(_rc)
    message(FATAL_ERROR "size gate: MVE backend failed to compile\n${_cc_err}")
endif()
list(APPEND _objs "${WORK_DIR}/platform_mve_dsp_backend.o")

# ── Parse the size tool's own columns, by header name ────────────────────
# GNU size prints   text data bss dec hex filename
# Apple size prints __TEXT __DATA __OBJC others dec hex
# so the column ORDER differs between hosts; the NAMES do not. Look up "dec"
# (and data/bss when present) in the header line instead of assuming layout.
function(noc_size_totals tool)
    execute_process(COMMAND "${tool}" ${ARGN}
        OUTPUT_VARIABLE _out RESULT_VARIABLE _rc)
    if(_rc)
        message(FATAL_ERROR "size gate: ${tool} failed (rc=${_rc})")
    endif()
    string(REPLACE "\r" "" _out "${_out}")
    string(REPLACE "\n" ";" _lines "${_out}")

    set(_header "")
    foreach(_line ${_lines})
        if(_line MATCHES "dec")
            set(_header "${_line}")
            break()
        endif()
    endforeach()
    if(NOT _header)
        message(FATAL_ERROR "size gate: no 'dec' column in:\n${_out}")
    endif()
    string(REGEX MATCHALL "[A-Za-z_]+" _cols "${_header}")
    list(FIND _cols "dec" _dec_i)
    list(FIND _cols "text" _text_i)
    list(FIND _cols "__TEXT" _TEXT_i)
    list(FIND _cols "data" _data_i)
    list(FIND _cols "__DATA" _DATA_i)
    list(FIND _cols "bss" _bss_i)

    set(_tot_dec 0)
    set(_tot_text 0)
    set(_tot_data 0)
    set(_tot_bss 0)
    foreach(_line ${_lines})
        if(NOT _line MATCHES "^[ \t]*[0-9]")
            continue()
        endif()
        separate_arguments(_nums UNIX_COMMAND "${_line}")
        if(_dec_i GREATER -1)
            list(GET _nums ${_dec_i} _v)
            math(EXPR _tot_dec "${_tot_dec} + ${_v}")
        endif()
        if(_text_i GREATER -1)
            list(GET _nums ${_text_i} _v)
            math(EXPR _tot_text "${_tot_text} + ${_v}")
        elseif(_TEXT_i GREATER -1)
            list(GET _nums ${_TEXT_i} _v)
            math(EXPR _tot_text "${_tot_text} + ${_v}")
        endif()
        if(_data_i GREATER -1)
            list(GET _nums ${_data_i} _v)
            math(EXPR _tot_data "${_tot_data} + ${_v}")
        elseif(_DATA_i GREATER -1)
            list(GET _nums ${_DATA_i} _v)
            math(EXPR _tot_data "${_tot_data} + ${_v}")
        endif()
        if(_bss_i GREATER -1)
            list(GET _nums ${_bss_i} _v)
            math(EXPR _tot_bss "${_tot_bss} + ${_v}")
        endif()
    endforeach()

    set(NOC_SIZE_TOTAL ${_tot_dec} PARENT_SCOPE)
    set(NOC_SIZE_TEXT  ${_tot_text} PARENT_SCOPE)
    set(NOC_SIZE_DATA  ${_tot_data} PARENT_SCOPE)
    set(NOC_SIZE_BSS   ${_tot_bss} PARENT_SCOPE)
endfunction()

file(MAKE_DIRECTORY "${WORK_DIR}")
list(LENGTH _objs _n_objs)
noc_size_totals("${ARM_SIZE}" ${_objs})
set(_dev_total ${NOC_SIZE_TOTAL})
set(_dev_text  ${NOC_SIZE_TEXT})
set(_dev_data  ${NOC_SIZE_DATA})
set(_dev_bss   ${NOC_SIZE_BSS})
math(EXPR _static_ram "${_dev_data} + ${_dev_bss}")

# ── The other half: the DEV preset's configured buffers ──────────────────
# Measured by the host, on the preset the device ships (noc_dev_preset.h).
execute_process(COMMAND "${QUERY_BIN}"
    OUTPUT_VARIABLE _q_out RESULT_VARIABLE _q_rc ERROR_VARIABLE _q_err)
if(_q_rc)
    message(FATAL_ERROR "size gate: noc_footprint_query failed (rc=${_q_rc})\n${_q_err}")
endif()
string(REPLACE "\n" ";" _q_lines "${_q_out}")
set(_buffers "")
set(_parts "")
foreach(_line ${_q_lines})
    if(_line MATCHES "^NOC_DEV_PRESET_BUFFERS=([0-9]+)$")
        set(_buffers "${CMAKE_MATCH_1}")
    elseif(_line MATCHES "^NOC_DEV_PRESET_PART ([a-z]+)=([0-9]+)$")
        list(APPEND _parts "${CMAKE_MATCH_1}=${CMAKE_MATCH_2}")
    endif()
endforeach()
if(_buffers STREQUAL "")
    message(FATAL_ERROR
        "size gate: noc_footprint_query printed no NOC_DEV_PRESET_BUFFERS "
        "line; the buffer half of the budget is unmeasurable.\n${_q_out}")
endif()

math(EXPR _sum "${_static_ram} + ${_buffers}")
math(EXPR _headroom "${BUDGET_BYTES} - ${_sum}")
math(EXPR _budget_kib "${BUDGET_BYTES} / 1024")

message(STATUS "")
message(STATUS "== device RAM budget (the combined gate) ==")
message(STATUS "  device profile      : cortex-m55, -Os, MVE backend (${ARM_CC})")
message(STATUS "  objects             : ${_n_objs} (every library source + MVE backend)")

# Host archive, informational only: a Debug/ASan archive is not a budget
# number, and a consumer's Release build differs from the device anyway.
if(HOST_SIZE AND HOST_LIB AND EXISTS "${HOST_LIB}")
    noc_size_totals("${HOST_SIZE}" "${HOST_LIB}")
    message(STATUS "  host archive (info) : ${NOC_SIZE_TOTAL} B for ${HOST_LIB}")
    message(STATUS "                        (this build's own type; NOT a budget number)")
endif()

message(STATUS "  HALF 1  static RAM  : data ${_dev_data} + bss ${_dev_bss} = ${_static_ram} B")
message(STATUS "  HALF 2  buffers     : ${_buffers} B  (DEV preset, seven parts)")
string(REPLACE ";" ", " _parts_str "${_parts}")
message(STATUS "                        ${_parts_str}")
message(STATUS "  -------")
message(STATUS "  SUM (peak RAM)      : ${_sum} B")
message(STATUS "  budget              : ${BUDGET_BYTES} B (${_budget_kib} KiB, tests/noc_budget.cmake)")
message(STATUS "  headroom            : ${_headroom} B")
message(STATUS "  .text (flash, NOT charged): ${_dev_text} B; text+data+bss = ${_dev_total} B")
message(STATUS "  note: the number to attack if this tightens is g_noc alone — 57.7 KB of .bss")

# Each half must fit on its own: a half that grows past the whole budget is
# a failure even if the other half would shrink to compensate.
if(_static_ram GREATER BUDGET_BYTES)
    message(FATAL_ERROR
        "RAM GATE FAILED: static RAM (data + bss) ${_static_ram} B alone exceeds "
        "the ${BUDGET_BYTES} B budget. Look at the size breakdown above; "
        "g_noc is the usual suspect.")
endif()
if(_buffers GREATER BUDGET_BYTES)
    message(FATAL_ERROR
        "RAM GATE FAILED: the DEV preset's configured buffers ${_buffers} B alone "
        "exceed the ${BUDGET_BYTES} B budget. test_spectro_footprint owns the "
        "seven-part breakdown.")
endif()
if(_sum GREATER BUDGET_BYTES)
    message(FATAL_ERROR
        "RAM GATE FAILED: static RAM ${_static_ram} B + configured buffers "
        "${_buffers} B = ${_sum} B exceeds the ${BUDGET_BYTES} B (${_budget_kib} KiB) "
        "budget by ${_sum} - ${BUDGET_BYTES} B. Neither half alone can see "
        "this — that is the hole this gate exists to close.")
endif()

message(STATUS "RAM_GATE_OK: ${_sum} <= ${BUDGET_BYTES} B (${_headroom} B headroom)")
noc_budget_summary("test_size_budget" "${_static_ram}" "${_buffers}")
