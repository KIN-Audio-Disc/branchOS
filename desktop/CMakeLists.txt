cmake_minimum_required(VERSION 3.20)
project(kin-sync VERSION 1.0 LANGUAGES C)

find_package(PkgConfig REQUIRED)
pkg_check_modules(RAYLIB REQUIRED raylib)

set(APP_NAME "KIN Sync")
set(APP_BUNDLE_ID "com.kin.music.sync")

# KDP mirror decoder/renderer. It is freestanding C11 and includes the
# firmware's own wire sources (../src/kdp_protocol.h, ../src/kdp_transport.c)
# so the desktop client is byte-exact by construction. Built as its own object
# library so it gets the strict warning set without disturbing the legacy
# main.c/kin_sync.c code.
add_library(kin-mirror OBJECT kin_mirror.c)
target_include_directories(kin-mirror PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)
target_compile_features(kin-mirror PRIVATE c_std_11)
target_compile_options(kin-mirror PRIVATE -Wall -Wextra -Wpedantic -Werror)

add_executable(kin-sync MACOSX_BUNDLE
    main.c
    kin_sync.c
    kin_live.c
)

set_target_properties(kin-sync PROPERTIES
    MACOSX_BUNDLE_GUI_IDENTIFIER "${APP_BUNDLE_ID}"
    MACOSX_BUNDLE_BUNDLE_NAME "${APP_NAME}"
    MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
    MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
    MACOSX_BUNDLE_INFO_STRING "${APP_NAME} ${PROJECT_VERSION}"
    MACOSX_BUNDLE_ICON_FILE "AppIcon"
    OUTPUT_NAME "KIN Sync"
)

target_include_directories(kin-sync PRIVATE ${RAYLIB_INCLUDE_DIRS} ${CMAKE_CURRENT_SOURCE_DIR}/../src)
target_link_directories(kin-sync PRIVATE ${RAYLIB_LIBRARY_DIRS})
target_link_libraries(kin-sync PRIVATE kin-mirror ${RAYLIB_LIBRARIES})

# The live mirror spawns tools/kdp_ble_bridge.py; resolve it relative to the
# repo root so the .app works from anywhere.
target_compile_definitions(kin-sync PRIVATE
    KIN_LIVE_BRIDGE="${CMAKE_CURRENT_SOURCE_DIR}/../tools/kdp_ble_bridge.py")
find_package(Threads REQUIRED)
target_link_libraries(kin-sync PRIVATE Threads::Threads)

set(ICON_SRC "${CMAKE_CURRENT_SOURCE_DIR}/build/AppIcon.icns")
set(ICON_DST "${CMAKE_CURRENT_BINARY_DIR}/${APP_NAME}.app/Contents/Resources/AppIcon.icns")

add_custom_command(TARGET kin-sync POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory
        "${CMAKE_CURRENT_BINARY_DIR}/${APP_NAME}.app/Contents/Resources"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${ICON_SRC}" "${ICON_DST}"
    COMMENT "Copying AppIcon.icns into .app bundle"
)

# Copy to /Applications after build
add_custom_target(install-app
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_BINARY_DIR}/${APP_NAME}.app"
        "/Applications/${APP_NAME}.app"
    COMMAND echo "✅ Installed ${APP_NAME}.app to /Applications"
    DEPENDS kin-sync
)
