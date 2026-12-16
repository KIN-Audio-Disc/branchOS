set(AP510_NEMAGFX_ROOT "${CMAKE_CURRENT_LIST_DIR}/../third_party/ThinkSi")
set(AP510_NEMAGFX_SDK "${AP510_NEMAGFX_ROOT}/NemaGFX_SDK")
set(AP510_NEMAGFX_PORT "${AP510_NEMAGFX_ROOT}/config/apollo510_nemagfx")
set(AP510_NEMAGFX_ARCHIVE
    "${AP510_NEMAGFX_PORT}/gcc/bin/lib_nema_apollo510_nemagfx.a")

foreach(_required
    "${AP510_NEMAGFX_SDK}/include/tsi/NemaGFX/nema_graphics.h"
    "${AP510_NEMAGFX_PORT}/nema_hal.c"
    "${AP510_NEMAGFX_ARCHIVE}")
    if(NOT EXISTS "${_required}")
        message(FATAL_ERROR "Incomplete ThinkSi/NemaGFX vendor drop: ${_required}")
    endif()
endforeach()

add_library(ap510_nemagfx STATIC
    "${AP510_NEMAGFX_PORT}/nema_hal.c"
    "${AP510_NEMAGFX_PORT}/nema_utils.c"
)

target_include_directories(ap510_nemagfx PUBLIC
    "${CMAKE_CURRENT_LIST_DIR}/../src"
    "${AP510_NEMAGFX_SDK}/NemaDC"
    "${AP510_NEMAGFX_SDK}/NemaGFX"
    "${AP510_NEMAGFX_SDK}/NemaGFX/Nema"
    "${AP510_NEMAGFX_SDK}/common/mem"
    "${AP510_NEMAGFX_SDK}/include/tsi/NemaDC"
    "${AP510_NEMAGFX_SDK}/include/tsi/NemaGFX"
    "${AP510_NEMAGFX_SDK}/include/tsi/NemaVG"
    "${AP510_NEMAGFX_SDK}/include/tsi/common"
    "${AP510_NEMAGFX_PORT}"
)

target_compile_definitions(ap510_nemagfx PRIVATE
    NEMA_PLATFORM=apollo510_nemagfx
    NEMA_USE_CUSTOM_MALLOC
    NEMA_CUSTOM_MALLOC_INCLUDE="nema_custom_malloc.h"
    # Step 7: take the vendored port's existing bare-metal guard. It skips
    # its legacy scheduler includes and notification/tick calls without editing
    # third_party/**; WAIT_IRQ_POLL becomes the polling wait path.
    BAREMETAL
)
target_compile_options(ap510_nemagfx PRIVATE -w)
target_link_libraries(ap510_nemagfx PUBLIC
    "${AP510_NEMAGFX_ARCHIVE}"
    # Step 7: NEMA_CUSTOM_MALLOC is the bounded nsx-core newlib heap, not
    # pvPortMalloc; no scheduler archive is linked into the RTIC image.
    nsx::board_flags
    nsx::ambiq_hal
    nsx::ambiq_bsp
)
