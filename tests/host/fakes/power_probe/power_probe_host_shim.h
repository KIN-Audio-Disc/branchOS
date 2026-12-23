/* power_probe_host_shim.h — force-included into both TUs of test_psram_pasr
 * so the firmware's quoted includes resolve to the same deterministic host
 * timing and RTT shims. CMake's compile-options list de-duplicates a repeated
 * `-include`, so the two headers are included from one shim. */
#include "as_timing.h"
#include "segger_rtt.h"
