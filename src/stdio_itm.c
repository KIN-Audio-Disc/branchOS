/* SPDX-License-Identifier: BSD-3-Clause */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>

#include "am_util_stdio.h"

/*
 * Retarget the standard C printf() API to the transport selected by
 * nsx_itm_printf_enable() or nsx_uart_printf_enable(). Ambiq's formatter is
 * already linked by nsx::runtime_core, so this adds no second printf engine.
 */
int printf(const char *restrict format, ...) {
    va_list arguments;
    uint32_t characters;

    va_start(arguments, format);
    characters = am_util_stdio_vprintf(format, arguments);
    va_end(arguments);

    return (int)characters;
}
