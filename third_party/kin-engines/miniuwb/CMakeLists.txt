cmake_minimum_required(VERSION 3.24)

# Version comes from the public header; abi.json is checked against it by
# tools/gen_abi.py --check. No version is restated here.
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/include/miniuwb/miniuwb_version.h" MINIUWB_VERSION_H)
foreach(_part MAJOR MINOR PATCH)
  string(REGEX MATCH "#define MINIUWB_VERSION_${_part} +([0-9]+)" _m "${MINIUWB_VERSION_H}")
  set(MINIUWB_VERSION_${_part} "${CMAKE_MATCH_1}")
endforeach()
project(miniuwb VERSION ${MINIUWB_VERSION_MAJOR}.${MINIUWB_VERSION_MINOR}.${MINIUWB_VERSION_PATCH} LANGUAGES C)

option(MINIUWB_BUILD_TESTS "Build the miniuwb CTest suite" ON)
option(MINIUWB_SANITIZERS "AddressSanitizer + UBSan for host-debug" OFF)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

if(NOT MSVC)
  add_compile_options(-Wall -Wextra -Wpedantic -Werror -Wshadow -Wstrict-prototypes)
endif()

if(MINIUWB_SANITIZERS AND NOT MSVC)
  add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
  add_link_options(-fsanitize=address,undefined)
endif()

add_library(miniuwb STATIC
  src/miniuwb_abi.c
  src/miniuwb_lifecycle.c
  src/miniuwb_frame.c
  src/miniuwb_range.c
  src/miniuwb_recovery.c
)
target_compile_definitions(miniuwb PUBLIC MINIUWB_SANITIZERS=$<BOOL:${MINIUWB_SANITIZERS}>)
target_include_directories(miniuwb PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/abi/generated"
)

if(MINIUWB_BUILD_TESTS)
  enable_testing()
  set(MINIUWB_TESTS
    test_abi test_init_reset test_role_switch test_session
    test_ranging test_recovery test_framing test_golden
  )
  foreach(_test IN LISTS MINIUWB_TESTS)
    add_executable(${_test} tests/${_test}.c)
    target_link_libraries(${_test} PRIVATE miniuwb)
    if(_test STREQUAL "test_golden")
      target_compile_definitions(${_test} PRIVATE
        MINIUWB_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
    endif()
  endforeach()

  # One CTest entry per ABI-named regression, plus the unit suites.
  foreach(_test IN LISTS MINIUWB_TESTS)
    if(NOT _test STREQUAL "test_golden")
      add_test(NAME ${_test} COMMAND ${_test})
    endif()
  endforeach()
  foreach(_golden IN ITEMS
      init_reset anchor_tag_switch session_start_stop
      integer_tick_convergence stale_timeout_refusal command_framing)
    add_test(NAME golden_${_golden} COMMAND test_golden ${_golden})
  endforeach()
endif()
