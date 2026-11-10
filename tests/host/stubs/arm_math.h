/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Host stub for CMSIS-DSP arm_math.h — used only when compiling
 * src/audio_player.c on the host test bench. audio_player.c uses just the
 * float32_t type and arm_scale_f32(); the full CMSIS-DSP header (which drags
 * in cmsis_compiler.h and vendor paths) is replaced with this minimal
 * declaration, and the host test provides a reference implementation of
 * arm_scale_f32().
 */
#ifndef TEST_ARM_MATH_H
#define TEST_ARM_MATH_H

#include <stdint.h>

typedef float float32_t;

void arm_scale_f32(const float32_t *pSrc, float32_t scale, float32_t *pDst, uint32_t blockSize);

#endif /* TEST_ARM_MATH_H */
