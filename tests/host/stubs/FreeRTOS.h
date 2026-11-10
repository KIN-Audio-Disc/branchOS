/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Host stub for FreeRTOS.h — used only when compiling src/audio_player.c on
 * the host test bench. audio_player.c includes FreeRTOS.h/task.h but calls no
 * RTOS APIs, so the real headers (which drag in FreeRTOSConfig.h, portmacro,
 * etc.) are replaced with empty stubs. Keep this file shadowed by adding
 * tests/host/stubs/ to the include path BEFORE any vendor FreeRTOS include
 * directory.
 */
#ifndef TEST_FREERTOS_H
#define TEST_FREERTOS_H

#endif /* TEST_FREERTOS_H */
