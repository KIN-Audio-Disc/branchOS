cmake_minimum_required(VERSION 3.15)
include(GNUInstallDirs)

if(NOT DEFINED NSX_BOARD_FLAGS_TARGET)
    message(FATAL_ERROR
        "Board must define NSX_BOARD_FLAGS_TARGET before nsx-cmsis-dsp is added.")
endif()

set(NS_CMSIS_DSP_ROOT "${CMAKE_CURRENT_LIST_DIR}/..")

# --- Delegate to the upstream CMSIS-DSP Source/ build ---
set(DSP "${NS_CMSIS_DSP_ROOT}")

set(HELIUM ON CACHE BOOL "Helium acceleration (MVEF and MVEI supported)" FORCE)
set(MVEF ON CACHE BOOL "MVEF intrinsics supported" FORCE)
set(MVEI ON CACHE BOOL "MVEI intrinsics supported" FORCE)
set(MVEFLOAT16 ON CACHE BOOL "Float16 MVE intrinsics supported" FORCE)
set(LOOPUNROLL ON CACHE BOOL "Loop unrolling" FORCE)
set(ROUNDING ON CACHE BOOL "Rounding" FORCE)
set(MATRIXCHECK OFF CACHE BOOL "Matrix Checks" FORCE)
set(DISABLEFLOAT16 OFF CACHE BOOL "Disable float16" FORCE)
set(LAXVECTORCONVERSIONS ON CACHE BOOL "Lax vector conversions" FORCE)
set(FASTBUILD OFF CACHE BOOL "Aggregate source files" FORCE)
set(HOST OFF)
set(AUTOVECTORIZE OFF)
set(NEON OFF)
set(NEONEXPERIMENTAL OFF)
set(CMSISDSP_INSTALL OFF CACHE BOOL "Install CMSIS-DSP" FORCE)

# Point CMSISCORE at the CMSIS-Core include directory so DSP source can
# find cmsis_compiler.h, core_cm55.h etc. during compilation. The vendored
# Ambiq SDK 5.2.0 carries the ARM CMSIS headers.
find_path(_nsx_cmsis_core_inc cmsis_compiler.h
    PATHS
        "${CMAKE_CURRENT_LIST_DIR}/../../../vendor/ambiq-sdk-5.2.0/CMSIS/ARM/Include"
        "${PROJECT_SOURCE_DIR}/vendor/ambiq-sdk-5.2.0/CMSIS/ARM/Include"
    NO_DEFAULT_PATH
)
if(_nsx_cmsis_core_inc)
    set(CMSISCORE "${_nsx_cmsis_core_inc}/.."
        CACHE PATH "CMSIS-Core path" FORCE)
endif()

# Upstream Source/CMakeLists.txt creates the CMSISDSP target and includes
# every function group. Unused functions are eliminated at link time by
# -ffunction-sections / --gc-sections set globally.
add_subdirectory("${NS_CMSIS_DSP_ROOT}/Source"
    "${CMAKE_CURRENT_BINARY_DIR}/cmsis-dsp-source")



# --- Alias to NSX conventions ---
set_target_properties(CMSISDSP PROPERTIES EXPORT_NAME cmsis_dsp)
add_library(nsx::cmsis_dsp ALIAS CMSISDSP)

# Inherit board/toolchain flags (MVE, FPU, ABI).
target_link_libraries(CMSISDSP PUBLIC ${NSX_BOARD_FLAGS_TARGET})

# --- Install ---
install(DIRECTORY ${NS_CMSIS_DSP_ROOT}/Include
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/nsx/modules/nsx-cmsis-dsp)
install(TARGETS CMSISDSP EXPORT nsxTargets)
