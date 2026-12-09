cmake_minimum_required(VERSION 3.24)

# Tests assert by contract. A Release build defines NDEBUG, which compiles
# every assert() in this suite away — leaving the test binaries with no
# checks at all, so "3/3 passed" in host-release was measuring nothing (45
# assertions across the three files compiled out). A test that cannot fail
# is not a test, so keep asserts live in every configuration. Same fix, and
# same reasoning, as noctilio/tests/CMakeLists.txt.
if(NOT MSVC)
  add_compile_options(-UNDEBUG)
else()
  add_compile_options(/UNDEBUG)
endif()

foreach(t test_cursor test_motion test_ring test_polar test_polar_i test_wheel test_scroll)
  add_executable(${t} ${t}.c)
  target_link_libraries(${t} PRIVATE nautilus m)
  add_test(NAME ${t} COMMAND ${t})
endforeach()

# ── nt_scroll: one binary per gate ────────────────────────────────────
# docs/NT_SCROLL.md §7 names eight gates and this module adds two more. Each is
# its own executable so the CTest name IS the gate name: `ctest -R
# scroll-hysteresis` runs the hysteresis gate, and a red run names the property
# that broke instead of "test_scroll failed". A gate that cannot be named
# cannot be blamed. Same -UNDEBUG rule as the rest of the suite: it is set
# directory-wide above, so these inherit it.
#
#   §7  scroll-gain-ladder  scroll-hysteresis  scroll-carries  scroll-superlinear
#       scroll-index-dwell  scroll-one-gear-per-push  scroll-click-cadence
#       scroll-determinism
#   +   scroll-no-alloc (runtime allocation gate)  scroll-contradiction-bounds
foreach(g scroll-gain-ladder scroll-hysteresis scroll-carries scroll-superlinear
          scroll-index-dwell scroll-one-gear-per-push scroll-click-cadence
          scroll-determinism scroll-contradiction-bounds)
  string(REPLACE "-" "_" _g "${g}")
  add_executable(test_${_g} test_${_g}.c)
  target_link_libraries(test_${_g} PRIVATE nautilus m)
  add_test(NAME ${g} COMMAND test_${_g})
endforeach()

# ── Allocation gate ─────────────────────────────────────────────────────
# The counting allocator is compiled into the *_no_alloc binaries only: it
# defines malloc/calloc/realloc/free forwarding to the real allocator (malloc
# zones on Apple, __libc_* on glibc), so a call from the statically linked
# library resolves to the counter at link time. Linking it into any other binary
# would intercept that binary's allocations too. The test proves the hook is live
# before it asserts a zero count, and exits 77 (SKIP) where no mechanism
# exists rather than passing without measuring.
foreach(t test_wheel_no_alloc test_polar_i_no_alloc)
  add_executable(${t} ${t}.c nt_alloc_hook.c)
  target_link_libraries(${t} PRIVATE nautilus m)
  add_test(NAME ${t} COMMAND ${t})
  set_tests_properties(${t} PROPERTIES
    SKIP_RETURN_CODE 77
    SKIP_REGULAR_EXPRESSION "NAUTILUS_ALLOC_GATE_SKIPPED")
endforeach()

# The spring's allocation gate travels with its behavioural test: nt_spring.c
# must not call malloc/calloc/realloc/free on any of the three damping branches,
# a retarget or a settle. The hook is compiled into this binary only, and the
# test proves the hook is live with a deliberate malloc first.
add_executable(test_spring test_spring.c nt_alloc_hook.c)
target_link_libraries(test_spring PRIVATE nautilus m)
add_test(NAME test_spring COMMAND test_spring)
set_tests_properties(test_spring PROPERTIES
  SKIP_RETURN_CODE 77
  SKIP_REGULAR_EXPRESSION "NAUTILUS_ALLOC_GATE_SKIPPED")

# nt_scroll's allocation gate: same mechanism (nt_alloc_hook.c is compiled into
# this binary only), registered under the gate name from docs/NT_SCROLL.md §7.
add_executable(test_scroll_no_alloc test_scroll_no_alloc.c nt_alloc_hook.c)
target_link_libraries(test_scroll_no_alloc PRIVATE nautilus m)
add_test(NAME scroll-no-alloc COMMAND test_scroll_no_alloc)
set_tests_properties(scroll-no-alloc PROPERTIES
  SKIP_RETURN_CODE 77
  SKIP_REGULAR_EXPRESSION "NAUTILUS_ALLOC_GATE_SKIPPED")
