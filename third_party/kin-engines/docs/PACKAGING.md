# Packaging — consuming the kin-engines libraries

Each library is two things at once: a directory you can drop into a tree with
`add_subdirectory` (the original vendoring path), and — since the packaging
pass — an installable CMake package with an exported target, a `*Config.cmake`,
and a `*ConfigVersion.cmake`. `find_package` is the supported way to consume an
engine you did not vendor; it resolves nothing from this source tree, so a
missing prefix is a loud configure error rather than a silent pick-up of
whatever happens to be checked out next door.

| Library  | `find_package` | Imported target         | Public include  | Version source                               |
|----------|----------------|-------------------------|-----------------|----------------------------------------------|
| gyrfalcon| `gyrfalcon`    | `gyrfalcon::gyrfalcon`  | `<gyrfalcon_color.h>`, `<gyrfalcon.h>`, `<gyrfalcon_version.h>` | `include/gyrfalcon_version.h` |
| noctilio | `noctilio`     | `noctilio::noctilio`    | `<noctilio/noctilio.h>`, `<noctilio/noctilio_tiles.h>`, … | `include/noctilio/noctilio_version.h` |
| nautilus | `nautilus`     | `nautilus::nautilus`    | `<nautilus/nautilus.h>`, `<nautilus/nt_cursor.h>`, … | `include/nautilus/nautilus.h` |
| morpho   | `morpho`       | `morpho::morpho`        | `<morpho/morpho.h>`, `<morpho/mg_cd_effect.h>` | `include/morpho/morpho_version.h` |

Versions are read from those headers at configure time and passed to
`project(VERSION)`; nothing is restated in CMake, and the installed
`*ConfigVersion.cmake` uses `COMPATIBILITY SameMajorVersion`. See
[`VERSIONING.md`](VERSIONING.md).

`morpho` is the one library with a **public dependency**: its header includes
`gyrfalcon_color.h` and its target links `gyrfalcon` publicly. It therefore ships
a wrapper `morphoConfig.cmake` (`find_dependency(gyrfalcon)`, then include the
generated `morphoTargets.cmake`) instead of exporting the package config
directly, and gyrfalcon must be installed in the same (or another reachable)
prefix before `find_package(morpho)` can resolve. Building morpho from a source
tree takes either path: the sibling checkout by default
(`MORPHO_GYRFALCON_DIR`, `add_subdirectory`) or
`-DMORPHO_GYRFALCON_DIR=` with `CMAKE_PREFIX_PATH` for an installed engine — see
[`../morpho/README.md`](../morpho/README.md).

## Install

```sh
cd gyrfalcon                   # or noctilio / nautilus / morpho
cmake --preset host-release
cmake --build build/host-release
cmake --install build/host-release --prefix /opt/kin
```

Each library exposes a `host-release` preset (`nautilus` gains its
`CMakePresets.json` in this same pass); if a tree predates it,
`cmake -S . -B build/host-release -DCMAKE_BUILD_TYPE=Release` produces the same
build. gyrfalcon's wasm32 configure (`GYRFALCON_WASM=ON` with
`cmake/wasm32-toolchain.cmake`) installs nothing by design.

The layout is the standard `GNUInstallDirs` one, relocatable (no absolute
source paths are recorded):

```
<prefix>/include/gyrfalcon.h
<prefix>/include/gyrfalcon_color.h
<prefix>/include/gyrfalcon_version.h
<prefix>/lib/libgyrfalcon.a
<prefix>/lib/cmake/gyrfalcon/gyrfalconConfig.cmake
<prefix>/lib/cmake/gyrfalcon/gyrfalconConfig-release.cmake
<prefix>/lib/cmake/gyrfalcon/gyrfalconConfigVersion.cmake
```

`morpho` installs one directory down (`<prefix>/include/morpho/…`) and, because
it has a dependency, its config is a wrapper plus a separate targets file:

```
<prefix>/include/morpho/morpho.h
<prefix>/include/morpho/morpho_version.h
<prefix>/include/morpho/mg_cd_effect.h
<prefix>/lib/libmorpho.a
<prefix>/lib/cmake/morpho/morphoConfig.cmake
<prefix>/lib/cmake/morpho/morphoConfigVersion.cmake
<prefix>/lib/cmake/morpho/morphoTargets.cmake
<prefix>/lib/cmake/morpho/morphoTargets-release.cmake
```

`noctilio` installs its headers one directory down (`<prefix>/include/noctilio/…`)
because its headers include each other with that prefix, and `nautilus` likewise
(`<prefix>/include/nautilus/…`).

## Consumer

```cmake
cmake_minimum_required(VERSION 3.24)
project(app LANGUAGES C)

find_package(gyrfalcon REQUIRED)
find_package(noctilio 0.2 REQUIRED)
find_package(nautilus REQUIRED)

add_executable(app main.c)
target_link_libraries(app PRIVATE
  gyrfalcon::gyrfalcon
  noctilio::noctilio
  nautilus::nautilus)
```

```sh
cmake -S . -B build -DCMAKE_PREFIX_PATH=/opt/kin
cmake --build build && ./build/app
```

Pointing at one library's directory instead of the prefix works too:
`-Dgyrfalcon_DIR=/opt/kin/lib/cmake/gyrfalcon`.

### The four `find_package` spellings

```cmake
find_package(gyrfalcon REQUIRED)                  # unversioned, any compatible
find_package(gyrfalcon 0.2 REQUIRED)              # minimum, same major accepted
find_package(noctilio 0.2.0 EXACT CONFIG REQUIRED)# exact, config mode only
find_package(nautilus CONFIG REQUIRED)            # never a Find module
```

All four are config-mode: these libraries ship no `Find<Lib>.cmake`, so
`MODULE` mode can only ever fail, and `REQUIRED` makes that failure happen at
configure time.

## What is not installed

`gyrfalcon_wasm` (an `OBJECT` library, build-tree only — a wasm32 configure
installs nothing at all), the golden-frame runner, `kin-emu`, `gyrfalcon-bench`,
`noctilio`'s `noc_link_all` link gate, `tests/`, `tools/`, the op-table spec and
the cross-toolchain files. `gyrfalcon_internal.h` stays in the build tree: it is
engine plumbing that declares itself "not installed, not part of the public
contract", and the library's own translation units find it through the
`BUILD_INTERFACE` include directory.

Imported include directories arrive as `SYSTEM` includes, which is why the
consumer above is not affected by the engines' own `-Wall -Wextra -Werror`
discipline — that applies to building the library, not to including its headers.

## Link requirements carried by the target

`noctilio` and `nautilus` call `sinf`/`cosf`/`powf`; a `STATIC` archive cannot
resolve those in its own link step, so both targets carry `m` as an `INTERFACE`
dependency on `UNIX` and the exported config adds it for the consumer. On the
bare-metal toolchain (`CMAKE_SYSTEM_NAME=Generic`, so `UNIX` is false) nothing
is added — the firmware link supplies its own libm. `gyrfalcon` is
`-ffreestanding` integer-only and needs no math library.

`morpho` is integer-only and inherits gyrfalcon's "no math library" property:
its target adds nothing to the link line beyond `gyrfalcon`.

`noctilio` also exports its build-time backend define
(`NOCTILIO_SIMD_scalar=1`, `…_sse`, `…_neon`, `…_mve`). It is part of the ABI:
link a `scalar` package into a program whose other objects assume `neon` and the
backend kernels disagree, so install and consume one preset's package per build.

## Vendoring is still supported

`add_subdirectory(third_party/gyrfalcon)` keeps working; the include directories
are split (`$<BUILD_INTERFACE:…/include>`, `$<INSTALL_INTERFACE:include>`) so one
target serves both modes. Note that vendoring also registers the library's
install rules in the parent project — if the parent must not ship the engine
into its own prefix, guard the `add_subdirectory` call or consume the installed
package instead.

## Negative path

There is deliberately no config file in the source tree, so

```sh
cmake -S . -B build          # no -DCMAKE_PREFIX_PATH
```

fails with *"Could not find a package configuration file provided by
'gyrfalcon'"* instead of resolving `../gyrfalcon/include` by accident. That is
the property the packaging gate asserts: `-DCMAKE_PREFIX_PATH=<prefix>` builds
and runs, its absence errors.

## Implementation note


Each `install(TARGETS … EXPORT <Lib>Targets)` lists `INCLUDES DESTINATION
${CMAKE_INSTALL_INCLUDEDIR}` *and* the target carries
`$<INSTALL_INTERFACE:include>`. Both name the same directory, so the generated
export lists `${_IMPORT_PREFIX}/include` twice. The duplicate is cosmetic:
CMake de-duplicates include directories at use time, so the consumer's compile
line carries exactly one `-isystem <prefix>/include`. It is kept because the two
mechanisms document intent at different levels (install rule vs. target usage
requirement).

The `$<INSTALL_INTERFACE:…>` spelling is the literal `include` (the same one
`noctilio` already used), not `${CMAKE_INSTALL_INCLUDEDIR}`: the exported path
is baked at install time, so relocating the include directory via
`CMAKE_INSTALL_INCLUDEDIR` is not supported, and the default `include` is
assumed for the package to be correct.

