cmake_minimum_required(VERSION 3.20)
project(kin-sync VERSION 2.0 LANGUAGES C)

find_package(PkgConfig REQUIRED)
pkg_check_modules(RAYLIB REQUIRED raylib)

set(APP_NAME "KIN Sync")
set(APP_BUNDLE_ID "com.kin.music.sync")

# KDP v2 wire decoder: pure wire -> render-command translation, freestanding
# C11 (no raylib, no heap). Strict warning set so the length table and the
# frame walk cannot drift.
add_library(kdp-v2-decoder OBJECT kdp_v2_decoder.c)
target_include_directories(kdp-v2-decoder PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_features(kdp-v2-decoder PRIVATE c_std_11)
target_compile_options(kdp-v2-decoder PRIVATE -Wall -Wextra -Wpedantic -Werror)

# KDP v2 mirror client runtime: transport reassembly, checkpoint/resync
# recovery, retained state, the Gyrfalcon-mapped software rasteriser and the
# uplink encoder. Freestanding C11 like the decoder.
add_library(kdp-v2-client OBJECT kdp_v2_client.c)
target_include_directories(kdp-v2-client PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_features(kdp-v2-client PRIVATE c_std_11)
target_compile_options(kdp-v2-client PRIVATE -Wall -Wextra -Wpedantic -Werror)

# Headless replay tool: plays a raw v2 byte stream from tests/fixtures/kdp_v2/
# through the decoder + client and dumps the framebuffer as PPM. No raylib.
add_executable(kin-replay kin_replay.c $<TARGET_OBJECTS:kdp-v2-decoder>
                                   $<TARGET_OBJECTS:kdp-v2-client>)
target_include_directories(kin-replay PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_features(kin-replay PRIVATE c_std_11)
target_compile_options(kin-replay PRIVATE -Wall -Wextra -Wpedantic -Werror)

# The Mirror tab (raylib): renders the client's canvas with the round mask,
# 30 Hz pacing and the virtual input surface.
add_library(kin-mirror OBJECT kin_mirror.c)
target_include_directories(kin-mirror PRIVATE ${RAYLIB_INCLUDE_DIRS}
                                              ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_features(kin-mirror PRIVATE c_std_11)
target_compile_options(kin-mirror PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_compile_definitions(kin-mirror PRIVATE
    KIN_LIVE_BRIDGE="${CMAKE_CURRENT_SOURCE_DIR}/../tools/kdp_ble_bridge.py")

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
    # Custom Info.plist: CMake's generated one has no way to add
    # NSBluetoothAlwaysUsageDescription, without which CoreBluetooth is
    # silently denied for the app AND the BLE bridge it spawns (Mirror tab
    # scans forever). See desktop/Info.plist.
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/Info.plist"
)

target_include_directories(kin-sync PRIVATE ${RAYLIB_INCLUDE_DIRS}
                                            ${CMAKE_CURRENT_SOURCE_DIR})
target_link_directories(kin-sync PRIVATE ${RAYLIB_LIBRARY_DIRS})
target_link_libraries(kin-sync PRIVATE kin-mirror kdp-v2-client kdp-v2-decoder
                                      ${RAYLIB_LIBRARIES})

# The live mirror spawns tools/kdp_ble_bridge.py; resolve it relative to the
# repo root so the .app works from anywhere.
target_compile_definitions(kin-sync PRIVATE
    KIN_LIVE_BRIDGE="${CMAKE_CURRENT_SOURCE_DIR}/../tools/kdp_ble_bridge.py")
# Fixtures are resolved from the repo too. When the app is launched from
# Finder, getcwd() is "/" and a CWD walk-up finds nothing — bake the absolute
# path so the Developer section (and demo mode) work from anywhere.
target_compile_definitions(kin-sync PRIVATE
    KIN_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../tests/fixtures/kdp_v2")
# The bridge needs `bleak`, which lives in the repo venv — NOT in the bare
# `python3` on PATH (when launched from Finder, PATH is minimal and the
# Homebrew/system python has no bleak, so the bridge dies instantly and the
# socket never binds). Bake the venv interpreter in, same as the bridge path.
set(_kin_venv_python "${CMAKE_CURRENT_SOURCE_DIR}/../.venv/bin/python")
if(EXISTS "${_kin_venv_python}")
    target_compile_definitions(kin-sync PRIVATE
        KIN_LIVE_PYTHON="${_kin_venv_python}")
endif()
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
