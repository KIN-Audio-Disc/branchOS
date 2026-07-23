cmake_minimum_required(VERSION 3.24)
project(ap510dl_host_tests LANGUAGES C)

include(CTest)

option(ENABLE_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(ENABLE_COVERAGE "Enable gcov-compatible coverage instrumentation" OFF)

get_filename_component(PROJECT_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)

add_executable(test_cmsis_nn_result
    "${PROJECT_ROOT}/src/cmsis_nn_result.c"
    "${PROJECT_ROOT}/tests/test_cmsis_nn_result.c"
)
target_include_directories(test_cmsis_nn_result PRIVATE "${PROJECT_ROOT}/src")
add_executable(test_bond_store_format
    "${PROJECT_ROOT}/src/bond_store_format.c"
    "${PROJECT_ROOT}/tests/test_bond_store_format.c"
)
target_include_directories(test_bond_store_format PRIVATE "${PROJECT_ROOT}/src")
set(CORDIO_WSF_ROOT
    "${PROJECT_ROOT}/modules/nsx-ambiq-sdk/modules/nsx-cordio/sdk/third_party/cordio/wsf")
add_executable(test_wsf_timer
    "${PROJECT_ROOT}/ports/cordio/wsf_timer.c"
    "${PROJECT_ROOT}/tests/test_wsf_timer.c"
    "${CORDIO_WSF_ROOT}/sources/port/freertos/wsf_queue.c"
)
target_include_directories(test_wsf_timer PRIVATE
    "${PROJECT_ROOT}/tests/host/stubs"
    "${CORDIO_WSF_ROOT}/include"
    "${CORDIO_WSF_ROOT}/sources/port/freertos"
)
add_executable(test_wsf_os
    "${PROJECT_ROOT}/ports/cordio/wsf_os.c"
    "${PROJECT_ROOT}/tests/test_wsf_os.c"
)
target_include_directories(test_wsf_os PRIVATE
    "${PROJECT_ROOT}/tests/host/stubs"
    "${CORDIO_WSF_ROOT}/include"
    "${CORDIO_WSF_ROOT}/sources"
    "${CORDIO_WSF_ROOT}/sources/port/freertos"
)

set(HOST_TEST_TARGETS test_cmsis_nn_result test_bond_store_format test_wsf_timer test_wsf_os)
foreach(_target IN LISTS HOST_TEST_TARGETS)
    target_compile_features(${_target} PRIVATE c_std_11)
    target_compile_options(${_target} PRIVATE
        -Wall
        -Wextra
        -Wpedantic
        -Werror
    )
endforeach()

if(ENABLE_SANITIZERS)
    if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
        foreach(_target IN LISTS HOST_TEST_TARGETS)
            target_compile_options(${_target} PRIVATE
                -fno-omit-frame-pointer
                -fsanitize=address,undefined
            )
            target_link_options(${_target} PRIVATE -fsanitize=address,undefined)
        endforeach()
    else()
        message(FATAL_ERROR "Sanitizers require Clang or GCC")
    endif()
endif()

if(ENABLE_COVERAGE)
    if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
        foreach(_target IN LISTS HOST_TEST_TARGETS)
            target_compile_options(${_target} PRIVATE -O0 -g --coverage)
            target_link_options(${_target} PRIVATE --coverage)
        endforeach()
    else()
        message(FATAL_ERROR "Coverage requires Clang or GCC")
    endif()
endif()

add_test(NAME cmsis_nn_result COMMAND test_cmsis_nn_result)
add_test(NAME bond_store_format COMMAND test_bond_store_format)
add_test(NAME wsf_timer COMMAND test_wsf_timer)
add_test(NAME wsf_os COMMAND test_wsf_os)
