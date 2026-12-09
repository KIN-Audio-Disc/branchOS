# Thin adapter over the pinned kin-engines miniUWB engine.
#
# No SR1120 SPI/pin code lives here: the board radio driver (src/sr1120.c)
# performs the CSN/SPI transfers and translates radio events into mu_action_t;
# this port only links the host-neutral engine and exposes its call seam.
cmake_minimum_required(VERSION 3.20)

get_filename_component(AP510_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(MINIUWB_ENGINE_DIR "${AP510_ROOT}/third_party/kin-engines/miniuwb")

add_library(miniuwb_engine STATIC
    "${MINIUWB_ENGINE_DIR}/src/miniuwb_abi.c"
    "${MINIUWB_ENGINE_DIR}/src/miniuwb_frame.c"
    "${MINIUWB_ENGINE_DIR}/src/miniuwb_lifecycle.c"
    "${MINIUWB_ENGINE_DIR}/src/miniuwb_range.c"
    "${MINIUWB_ENGINE_DIR}/src/miniuwb_recovery.c"
)
target_include_directories(miniuwb_engine PUBLIC
    "${MINIUWB_ENGINE_DIR}/include"
    "${MINIUWB_ENGINE_DIR}/abi/generated"
)

add_library(miniuwb_adapter STATIC miniuwb_adapter.c)
target_link_libraries(miniuwb_adapter PUBLIC miniuwb_engine)
