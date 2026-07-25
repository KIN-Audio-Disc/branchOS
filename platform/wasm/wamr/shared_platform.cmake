set(PLATFORM_SHARED_DIR "${CMAKE_CURRENT_LIST_DIR}")

add_definitions(-DBH_PLATFORM_AP510)
include_directories(
    "${PLATFORM_SHARED_DIR}"
    "${WAMR_ROOT_DIR}/core/shared/platform/include"
)

set(PLATFORM_SHARED_SOURCE
    "${PLATFORM_SHARED_DIR}/wamr_platform.c"
)
