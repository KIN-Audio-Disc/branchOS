cmake_minimum_required(VERSION 3.20)
project(kin-sync VERSION 1.0 LANGUAGES C)

find_package(PkgConfig REQUIRED)
pkg_check_modules(RAYLIB REQUIRED raylib)

add_executable(kin-sync
    main.c
    kin_sync.c
)

target_include_directories(kin-sync PRIVATE ${RAYLIB_INCLUDE_DIRS})
target_link_directories(kin-sync PRIVATE ${RAYLIB_LIBRARY_DIRS})
target_link_libraries(kin-sync PRIVATE ${RAYLIB_LIBRARIES})
