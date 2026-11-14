# Toolchain: arm-none-eabi (the `arm` preset).
#
# WHY THIS FILE EXISTS
# --------------------
# CMakePresets.json has named this path since the presets were written, and the file
# did not exist: `cmake --preset arm` could not configure at all. A dangling preset is
# worse than no preset, because it reads as "supported" in the preset list.
#
# WHAT IT IS NOT
# --------------
# This does not make leafOS firmware. The device build lives in AP510DL_TEMPLATE,
# which owns the Apollo510 startup, the linker script and the BSP. This compiles the
# CORE for the target CPU so the core can be checked on its own — that is why it uses
# a generic system name and no libc assumptions.
#
# The core is integer-only (no float, no heap, no RNG, no clock in core paths), so the
# FPU settings below are about matching the device's ABI, not about using it.

set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR arm)

# No OS to link a test executable against: compile-only probes are the only way
# CMake can ask this toolchain questions.
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

find_program(_ARM_GCC NAMES arm-none-eabi-gcc)
find_program(_ARM_GXX NAMES arm-none-eabi-g++)
find_program(_ARM_AR NAMES arm-none-eabi-ar)
find_program(_ARM_RANLIB NAMES arm-none-eabi-ranlib)
find_program(_ARM_OBJCOPY NAMES arm-none-eabi-objcopy)
if(NOT _ARM_GCC)
  message(FATAL_ERROR
    "arm-none-eabi-gcc not found. Install the Arm GNU toolchain (`brew install "
    "arm-none-eabi-gcc`, or the Arm download) or point PATH at it.")
endif()

set(CMAKE_C_COMPILER   "${_ARM_GCC}")
set(CMAKE_CXX_COMPILER "${_ARM_GXX}")
set(CMAKE_AR           "${_ARM_AR}"      CACHE FILEPATH "" FORCE)
# ranlib is NOT ar: pointing this at ar passes `ar` an option it rejects, and the
# failure surfaces as "The C compiler is not able to compile a simple test program".
set(CMAKE_RANLIB       "${_ARM_RANLIB}" CACHE FILEPATH "" FORCE)
set(CMAKE_OBJCOPY      "${_ARM_OBJCOPY}" CACHE FILEPATH "" FORCE)

# Apollo510 = Cortex-M55 with MVE and FPv5. The device build pins the same core flags;
# a core compiled with different ones would be a different program.
#
# No -D_DEFAULT_SOURCE. This preset carried one until the nt_ring.c PI-constant fix
# in kin-engines, so newlib would expose M_PI for nautilus/src/nt_ring.c:28 under -ffreestanding, and the comment
# claimed "the device build's toolchain gets it from the SDK's own flags" — it does not:
# no AP510DL_TEMPLATE or AmbiqSDK file defines _DEFAULT_SOURCE. That claim is why the
# ring's non-compile looked like an open design decision for a session. The pin now
# defines its own PI constant, so strict ANSI is what this preset compiles under, which
# is also the only way the flag would not be hiding a real hosted-C-library dependency
# in a freestanding build.
set(_LEAFOS_ARM_FLAGS "-mcpu=cortex-m55 -mthumb -mfloat-abi=hard -mfpu=fpv5-d16 -ffreestanding")
set(CMAKE_C_FLAGS_INIT   "${_LEAFOS_ARM_FLAGS}")
set(CMAKE_ASM_FLAGS_INIT "${_LEAFOS_ARM_FLAGS}")

# Never search the host for headers or libraries: a host libm or libc leaking into a
# bare-metal build is the classic way these builds lie.
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
