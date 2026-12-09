# Test suites — the one convention

Status: **in force**, 2026-11-02. Every engine in this repository exposes its
host test suite behind a CMake option named after itself, defaulting **ON**.
This page is the only place the convention is written down; the engine
`CMakeLists.txt` files carry the option and a one-line pointer here, not a
paragraph each.

## 1. The convention

```cmake
option(<ENGINE>_BUILD_TESTS "Build CTest suite" ON)
```

| Engine | Option | Wraps | `ctest -N` entries at default | preset |
|---|---|---|---|---|
| gyrfalcon | `GYRFALCON_BUILD_TESTS` | colour runner, kin-emu, bench, the per-property gates, `library-purity`, `ops-stream` | 24 | `host-debug` |
| noctilio | `NOCTILIO_BUILD_TESTS` | `tests/`, `spectro_bench`, the link-all gate (host-only; §5) | 38 | `host-tests` |
| nautilus | `NAUTILUS_BUILD_TESTS` | `tests/` | 19 | `host-debug` |
| pica | `PICA_BUILD_TESTS` | the four `pica-test-*` binaries, `library-purity`, `pack-layout` (includes the packer selftest), the Python gates | 9 | `host-debug` |
| weaver | `WEAVER_BUILD_TESTS` | the four `weaver-test-*` binaries, `library-purity` | 5 | `host-debug` |
| morpho | `MORPHO_BUILD_TESTS` | `tests/` (2 entries; the rest are gyrfalcon's, §4) | 26 | `host-debug` |
| arachnid | `ARACHNID_BUILD_TESTS` | `arachnid-log-tests`, `arachnid-disabled-tests`, `library-purity` | 3 | `host-debug` |
| sepia | `SEPIA_BUILD_TESTS` | `sepia-runtime-tests`, `library-purity` | 10 | `host-debug` |
| catalog | — (required, no option) | one Python `unittest discover` gate | 1 | `host-debug` |

**This is the one measured gate-count table.** Counts are `ctest -N` on macOS
arm64, every option at its default: `c3b1456` (2026-12-07 audit) for every
engine except pica, re-measured at `1bedb5d` after the cleanup below;
`docs/CI.md` §1 points here instead of keeping a second copy. kdp is
deliberately absent:
its lane was active during the audit, so measure it in its own tree rather than
quoting a number from a moving target.

pica's 9 is that re-measurement: `ctest --preset host-debug -N` in `pica`
lists nine rows. The packer's `picapack.py --selftest` has exactly one runner,
`tests/test_pack.py::PackTest.setUpClass`, registered with CTest by the
`pack-layout` row; `PackTest.test_selftest_names_every_refusal` asserts the
names of every refusal. There is no `pack-determinism` row: a second row would
run the same selftest subprocess twice, not cover it twice. Direct
`python3 -m unittest test_pack` runs that same single selftest.

What the option wraps, exactly:

* every `add_executable` whose purpose is testing, benchmarking or previewing a
  frame (`*-tests`, `*-test-*`, `kin-emu`, `*-bench`);
* every `add_test` row, including the script-driven ones with no target
  (`library-purity` via `cmake -P`, `pack-layout` via `python3`, which itself
  runs the packer selftest in `test_pack.py`);
* `enable_testing()` itself, so an option-OFF build tree contains no
  `CTestTestfile.cmake` at all and `ctest` reports *No tests were found* rather
  than a list of entries it cannot build;
* the configure-time `file(WRITE ...)` that generates a purity script into the
  binary dir (weaver), because that script exists only to be a test.

What it must **not** wrap: the library target, its include directories, its
compile definitions and options, `install(...)`, the CMake package export, and
any generated source that the library itself compiles. Turning the option off
must leave a complete, installable library — only the hosted executables go.

Two invariants:

1. **A default is never changed.** `ON` everywhere, so an existing host build
   configures exactly as before. The switch exists for configurations that
   cannot link a hosted binary, not to make the suite optional for people who
   find it slow.
2. **An option turns a suite off; it never deletes one.** No test source is
   removed, no `add_test` row is commented out. `-D<ENGINE>_BUILD_TESTS=ON`
   brings every entry back, unchanged.

## 2. Why the option exists

Every test binary in this repository is a **hosted** executable. It links
against a libc, it prints with `printf`, several read a clock with
`clock_gettime` (directly, or inside the sanitizer runtime), and the purity
gates shell out to `nm` and `python3`. None of that exists in a cross
configuration — an `arm` or `wasm32` preset has no libc to resolve `printf`, no
`clock_gettime` symbol, no host `nm`, and no process to run a Python
interpreter in. Before the option existed, a cross configure of one of these
engines either failed at link or produced a suite that could only be "run" on
the build machine, which is worse: the failure arrives at the end of a long
cross build instead of at configure time.

The library itself is unaffected. It is freestanding by charter (see
`AGENTS.md` §2 and each engine's README), so with the option off a cross build
compiles exactly the same `src/` objects it always did, minus targets it could
never have linked.

## 3. What a consumer passes

Each engine is its own CMake root, so the flags go to that engine's configure
step. A consumer building for a cross target with every engine's suite off
passes all eight:

```bash
cmake -S <engine> -B build/<preset> \
  -DGYRFALCON_BUILD_TESTS=OFF \
  -DNOCTILIO_BUILD_TESTS=OFF \
  -DNAUTILUS_BUILD_TESTS=OFF \
  -DPICA_BUILD_TESTS=OFF \
  -DWEAVER_BUILD_TESTS=OFF \
  -DMORPHO_BUILD_TESTS=OFF \
  -DARACHNID_BUILD_TESTS=OFF \
  -DSEPIA_BUILD_TESTS=OFF
```

A consumer that pulls engines in with `add_subdirectory` rather than by
`find_package` sets the same variables as ordinary cache entries before the
`add_subdirectory` call (`set(GYRFALCON_BUILD_TESTS OFF CACHE BOOL "" FORCE)`),
for the same reason: a cache entry set after the subdirectory has been
processed arrives too late.

Nothing else changes. The installed package, the headers, the archive and the
pkg-config/CMake config are identical with the option on or off.

## 4. One engine can host another's suite

morpho builds gyrfalcon from the sibling checkout by default
(`MORPHO_GYRFALCON_DIR`, `morpho/CMakeLists.txt`), so gyrfalcon's 24 entries
land in morpho's `ctest` run. That is deliberate — the vendored dependency
proves itself first — but it means morpho's count is not morpho's alone:

| morpho configure | `ctest -N` at the morpho root | gyrfalcon's 24 entries and executables |
|---|---|---|
| default | 26 | built and registered |
| `-DGYRFALCON_BUILD_TESTS=OFF` | 2 | not built, not registered |
| `-DMORPHO_BUILD_TESTS=OFF` | 0 | **still built and registered**, but only under `build/<preset>/gyrfalcon/` |
| both OFF | 0 | not built, not registered |

The third row is the trap. With morpho's own option off, morpho never calls
`enable_testing()`, so the root of the build tree gets no `CTestTestfile.cmake`
and a root `ctest` reports *No tests were found* — while gyrfalcon's 24
executables were still compiled into `ALL` and their entries still sit in
`build/<preset>/gyrfalcon/CTestTestfile.cmake`. A cross configure therefore
needs **both** flags; the root count alone does not tell you the suite is gone.

`EXCLUDE_FROM_ALL` is **not** the way to get the last row: it keeps the
dependency's executables out of `ALL` while still registering their CTest
entries, which turns every one of them into a "Not Run" failure. The option is
the knob, because it removes the entries from registration as well.

## 5. noctilio's extra guard, and why it is not the convention

`noctilio/CMakeLists.txt` guards its suite with
`if(NOCTILIO_BUILD_TESTS AND NOT CMAKE_CROSSCOMPILING)`. The second half is older
than this convention and means a noctilio cross build has an empty suite even with the
option left at its default — silently, with no configure-time message.

**A second engine deviates and this page used to claim otherwise.** gyrfalcon's entire
test/bench/preview block sits inside the `else()` of `if(GYRFALCON_WASM)`
(`gyrfalcon/CMakeLists.txt:82,92,105`), so under the wasm32 configuration
`GYRFALCON_BUILD_TESTS` is not consulted at all: `ON` there registers nothing. The
earlier sentence here — "everywhere else `ON` means the suite is registered" — was
false, and it was false for exactly the configuration this convention exists to serve.

Both deviations are left as they are (changing either would change an existing cross
build's behaviour, which this page forbids). What a consumer should do instead of
trusting the flag: pass `-D<ENGINE>_BUILD_TESTS=OFF` for all eight, then read
`ctest -N` in the tree you are about to trust. A flag states an intent; `ctest -N`
states the suite.

## 6. Proving it

### The repository root runs all ten

There is one more entry point, and it is the one a reviewer runs: the root
`CMakeLists.txt` + `CMakePresets.json` execute the per-engine triple inside each
engine's own source directory.

```bash
cd kin-engines
cmake --preset host-debug && cmake --build --preset host-debug && ctest --preset host-debug
```

(`host-tests` is the same test preset under its older name.) The nested `ctest`
passes `--no-tests=error`, so an engine whose suite is OFF fails the root gate
instead of reporting zero tests and greening it.

`ctest` prints one entry per engine, named after it. It is a gate runner, not a
superbuild: nothing is `add_subdirectory`-ed, so no engine's `CMAKE_SOURCE_DIR`
moves and every engine keeps its own presets, build tree and
`compile_commands.json`. It runs the **default** configuration (every option
`ON`); the `-D` flags in §3 go to an engine's own configure, which is what a
cross build does.

For any engine, with `<engine>`, `<OPT>` and a test target `<target>`:

```bash
cmake -S <engine> -B /tmp/off -G Ninja -D<OPT>=OFF
cmake --build /tmp/off                       # the library still builds
ls /tmp/off/lib<engine>.a                    # ...and is there
cd /tmp/off && ctest -N                      # Total Tests: 0
find /tmp/off -name CTestTestfile.cmake      # nothing
cmake --build /tmp/off --target <target>     # ninja: error: unknown target
```

The third and fifth lines are the ones that matter: "absent", not "present and
failing". A suite that configures but cannot run is the failure mode this
option exists to remove.

With the option at its default, the suite must be **identical** to what it was
before the option existed. That is checked the same way as any other change:
configure, build, `ctest` the whole preset, and compare the entry count against
the previous number. For the four engines that gained an option here
(gyrfalcon, pica, weaver and kestrel, since retired) the count did not move:
7, 7, 5 and 3, the same numbers as before the change; nautilus (20) and morpho (9) were untouched
because they already had theirs. Those are historical 2026-11-02 counts; §1 is
the current measured authority.
