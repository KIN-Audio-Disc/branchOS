# minible — the portable BLE engine (v0.1.0).
#
# One CMake root => one compile_commands.json, like every other KIN engine.
# Host-first: the same C11 sources build into a static library and are proven
# by CTest here. abi.json is the authority; the generated header/inc and the
# golden fixtures are checked by two dedicated CTest rows.
cmake_minimum_required(VERSION 3.20)

file(READ "${CMAKE_CURRENT_SOURCE_DIR}/include/minible_version.h" MINIBLE_VERSION_H)
foreach(_part MAJOR MINOR PATCH)
  string(REGEX MATCH "#define MINIBLE_VERSION_${_part} +([0-9]+)" _m "${MINIBLE_VERSION_H}")
  set(MINIBLE_VERSION_${_part} "${CMAKE_MATCH_1}")
endforeach()
project(minible VERSION ${MINIBLE_VERSION_MAJOR}.${MINIBLE_VERSION_MINOR}.${MINIBLE_VERSION_PATCH}
        LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

add_compile_options(-Wall -Wextra -Werror)

add_library(minible STATIC
  src/minible_abi.c
  src/minible_lifecycle.c
  src/minible_hci.c
  src/minible_att.c
  src/minible_bond.c
  src/minible_recovery.c)
target_include_directories(minible PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>)

enable_testing()

add_executable(minible-lifecycle-tests tests/test_connection_lifecycle.c)
target_link_libraries(minible-lifecycle-tests PRIVATE minible)
add_test(NAME connection-lifecycle COMMAND minible-lifecycle-tests)

add_executable(minible-att-tests tests/test_att.c)
target_link_libraries(minible-att-tests PRIVATE minible)
add_test(NAME att COMMAND minible-att-tests)

add_executable(minible-hci-tests tests/test_hci_demux.c)
target_link_libraries(minible-hci-tests PRIVATE minible)
add_test(NAME hci-demux COMMAND minible-hci-tests
         ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/hci.golden.txt)

add_executable(minible-bond-tests tests/test_bond_events.c)
target_link_libraries(minible-bond-tests PRIVATE minible)
add_test(NAME bond-events COMMAND minible-bond-tests)

add_executable(minible-recovery-tests tests/test_recovery.c)
target_link_libraries(minible-recovery-tests PRIVATE minible)
add_test(NAME recovery COMMAND minible-recovery-tests)

add_executable(minible-abi-tests tests/test_abi.c)
target_link_libraries(minible-abi-tests PRIVATE minible)
add_test(NAME abi COMMAND minible-abi-tests)

add_executable(minible-golden-tests tests/test_golden.c)
target_link_libraries(minible-golden-tests PRIVATE minible)
add_test(NAME golden COMMAND minible-golden-tests ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures)

find_package(Python3 COMPONENTS Interpreter REQUIRED)
add_test(NAME abi-authority
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_abi.py --check)
add_test(NAME golden-authority
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_golden.py --check)
add_test(NAME abi-enum-negative
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_gen_abi_negative.py)
