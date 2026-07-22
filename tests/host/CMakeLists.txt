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
target_compile_features(test_cmsis_nn_result PRIVATE c_std_11)
target_compile_options(test_cmsis_nn_result PRIVATE
    -Wall
    -Wextra
    -Wpedantic
    -Werror
)

if(ENABLE_SANITIZERS)
    if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
        target_compile_options(test_cmsis_nn_result PRIVATE
            -fno-omit-frame-pointer
            -fsanitize=address,undefined
        )
        target_link_options(test_cmsis_nn_result PRIVATE -fsanitize=address,undefined)
    else()
        message(FATAL_ERROR "Sanitizers require Clang or GCC")
    endif()
endif()

if(ENABLE_COVERAGE)
    if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
        target_compile_options(test_cmsis_nn_result PRIVATE -O0 -g --coverage)
        target_link_options(test_cmsis_nn_result PRIVATE --coverage)
    else()
        message(FATAL_ERROR "Coverage requires Clang or GCC")
    endif()
endif()

add_test(NAME cmsis_nn_result COMMAND test_cmsis_nn_result)
