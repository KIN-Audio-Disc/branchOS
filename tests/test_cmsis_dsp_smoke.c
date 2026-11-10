/* SPDX-License-Identifier: BSD-3-Clause */
/* Host test for the CMSIS-DSP FIR smoke test. */
#include <assert.h>

#include "cmsis_dsp_smoke.h"

int main(void) {
    assert(cmsis_dsp_smoke_test());
    return 0;
}
