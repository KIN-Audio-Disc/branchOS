# streetpass — the portable kin-streetpass/1 engine (v0.1.0).
#
# One CMake root => one compile_commands.json, like every other KIN engine.
# Host-first: the same C11 sources build into a static library and are proven
# by CTest here. abi.json is the authority; the generated header/inc and the
# golden fixtures are checked by dedicated CTest rows. No radio, HAL, allocator
# or hardware claim.
cmake_minimum_required(VERSION 3.20)

file(READ "${CMAKE_CURRENT_SOURCE_DIR}/abi/abi.json" STREETPASS_ABI_JSON)
string(JSON STREETPASS_VERSION_MAJOR GET "${STREETPASS_ABI_JSON}" version major)
string(JSON STREETPASS_VERSION_MINOR GET "${STREETPASS_ABI_JSON}" version minor)
string(JSON STREETPASS_VERSION_PATCH GET "${STREETPASS_ABI_JSON}" version patch)
project(streetpass VERSION ${STREETPASS_VERSION_MAJOR}.${STREETPASS_VERSION_MINOR}.${STREETPASS_VERSION_PATCH}
        LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

add_compile_options(-Wall -Wextra -Werror)

add_library(streetpass STATIC
  src/streetpass_codec.c
  src/streetpass_encounter.c
  src/streetpass_store.c)
target_include_directories(streetpass PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>)

enable_testing()

add_executable(streetpass-abi-tests tests/test_abi.c)
target_link_libraries(streetpass-abi-tests PRIVATE streetpass)
add_test(NAME abi COMMAND streetpass-abi-tests)

add_executable(streetpass-golden-tests tests/test_golden.c)
target_link_libraries(streetpass-golden-tests PRIVATE streetpass)
add_test(NAME golden COMMAND streetpass-golden-tests ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures)

add_executable(streetpass-codec-tests tests/test_codec.c)
target_link_libraries(streetpass-codec-tests PRIVATE streetpass)
add_test(NAME codec COMMAND streetpass-codec-tests)

add_executable(streetpass-encounter-tests tests/test_encounter.c)
target_link_libraries(streetpass-encounter-tests PRIVATE streetpass)
add_test(NAME encounter COMMAND streetpass-encounter-tests)

add_executable(streetpass-store-tests tests/test_store.c)
target_link_libraries(streetpass-store-tests PRIVATE streetpass)
add_test(NAME store COMMAND streetpass-store-tests)

find_package(Python3 COMPONENTS Interpreter REQUIRED)
add_test(NAME abi-authority
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_abi.py --check)
add_test(NAME golden-authority
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_golden.py --check)
add_test(NAME generator-negative
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_gen_negative.py)
