set(WAMR_ROOT_DIR "${CMAKE_CURRENT_LIST_DIR}/../third_party/wamr")
if(NOT EXISTS "${WAMR_ROOT_DIR}/core/iwasm/include/wasm_export.h")
    message(FATAL_ERROR "WAMR is missing from third_party/wamr")
endif()

set(WAMR_BUILD_PLATFORM "ap510")
set(WAMR_BUILD_TARGET "THUMBV8M_VFP")
set(WAMR_BUILD_INTERP 1)
set(WAMR_BUILD_FAST_INTERP 1)
set(WAMR_BUILD_AOT 0)
set(WAMR_BUILD_FAST_JIT 0)
set(WAMR_BUILD_JIT 0)
set(WAMR_BUILD_LIBC_BUILTIN 1)
set(WAMR_BUILD_LIBC_WASI 0)
set(WAMR_BUILD_MULTI_MODULE 0)
set(WAMR_BUILD_LIB_PTHREAD 0)
set(WAMR_BUILD_THREAD_MGR 0)
set(WAMR_BUILD_SIMD 0)
set(WAMR_BUILD_REF_TYPES 0)
# The pinned AS module has a data-count section; WAMR 2.4.6 refuses it with bulk memory off.
set(WAMR_BUILD_BULK_MEMORY 1)
set(WAMR_BUILD_SHARED_MEMORY 0)
set(SHARED_PLATFORM_CONFIG
    "${CMAKE_CURRENT_LIST_DIR}/../platform/wasm/wamr/shared_platform.cmake")

include("${WAMR_ROOT_DIR}/build-scripts/runtime_lib.cmake")

add_library(ap510_wamr STATIC ${WAMR_RUNTIME_LIB_SOURCE})
target_include_directories(ap510_wamr PUBLIC
    "${WAMR_ROOT_DIR}/core/iwasm/include"
    # platform/wasm/wamr/wamr_platform.c is the KIN-v2 line's: it allocates the
    # WAMR heap from the NSX module's arena (nsx_mem.h) instead of the SDK's
    # malloc, so the module's API headers must be on this target's path. The
    # module is resolved through the NSX registry here (modules/), not the
    # KIN-v2 line's vendored vendor/ tree.
    "${CMAKE_CURRENT_LIST_DIR}/../modules/nsx-ambiq-sdk/modules/nsx-core/includes-api"
)
target_compile_options(ap510_wamr PRIVATE -w)
# Step 7: WAMR uses its own static arena and the bounded nsx-core heap; no
# scheduler archive is linked. nsx::ambiq_hal supplies the CMSIS/Apollo510L
# device headers for the bare-metal DWT tick and board flags only.
target_link_libraries(ap510_wamr PUBLIC nsx::ambiq_hal)
