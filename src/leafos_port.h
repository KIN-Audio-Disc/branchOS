/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * leafos_port.h — the leafOS host entry point, behind AP510_ENABLE_LEAFOS.
 *
 * One verb for now, and deliberately not a task: `leafos_port_init()` is called
 * once from main() so the arena, the frame and the hash appear in a `make size`
 * report and on RTT. The 60 Hz task, the wheel→lk_event mapping and the panel
 * blit are the port proper and land when this measurement has answered the only
 * question that can cancel them (does 307,712 B fit beside audio, BLE and the
 * existing runtime).
 */
#pragma once

/* Returns 0 when leafOS initialised and drew its first frame, -1 when lk_init
 * refused the arena. Never called unless AP510_ENABLE_LEAFOS is on. */
int leafos_port_init(void);
