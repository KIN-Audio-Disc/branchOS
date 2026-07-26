# MicroZip-SVDF v1.1 -- target build (§11).
#
# Add to the firmware build with:
#   add_subdirectory(microzip)
#   target_link_libraries(<app> PRIVATE microzip)
#
# The host tests do not use this file; see tests/host/Makefile.

cmake_minimum_required(VERSION 3.20)

set(MZ_NS_CMSIS_NN "${CMAKE_CURRENT_SOURCE_DIR}/../modules/ns-cmsis-nn"
    CACHE PATH "Vendored Ambiq ns-cmsis-nn / heliaCORE tree")

add_library(microzip STATIC
    src/frontend/frontend.c
    src/frontend/frontend_tables.c
    src/executor/executor.c
    src/model/model_weights.c
    src/model/model_graph.c
    src/decoder/prefix_beam.c
    src/decoder/tokenizer.c
    src/app/microzip_app.c
)

target_include_directories(microzip PUBLIC
    src/app src/executor src/model src/frontend src/decoder
    "${MZ_NS_CMSIS_NN}/Include"
)

# §11 build configuration. ARM_NN_ENABLE_F32/F16 stay off: the model is integer
# only, and the float kernels are pure image size.
target_compile_definitions(microzip PRIVATE
    ARM_MATH_MVEI=1
    ARM_MATH_DSP=1
)

target_compile_options(microzip PRIVATE
    -Wall -Wextra -Wvla -Werror=vla
    -ffunction-sections -fdata-sections
    $<$<CONFIG:Release>:-Ofast>
    $<$<CONFIG:RelWithDebInfo>:-O2>
)

# §8.1: link with gc-sections and LTO so unused kernel groups leave the image.
target_link_options(microzip INTERFACE -Wl,--gc-sections)
set_property(TARGET microzip PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)

# Regenerating the model is explicit, never part of an incremental build --
# generated weights are checked in so a build is reproducible without Python.
add_custom_target(microzip-export
    COMMAND ${CMAKE_COMMAND} -E env PYTHONPATH=${CMAKE_CURRENT_SOURCE_DIR}/python
            python3 -m export.build
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/python
    COMMENT "Regenerating MicroZip weights, graph, tables and reports"
)

add_custom_target(microzip-check
    COMMAND make -C ${CMAKE_CURRENT_SOURCE_DIR}/tests/host check
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tools/ci_no_alloc.sh
    COMMENT "Host bit-exactness, decoder, stream and no-alloc checks"
)
