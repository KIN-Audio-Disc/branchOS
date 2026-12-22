/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * ui_source.h — the UI layer's ONE seam: "produce this frame".
 *
 * WHO OWNS THE FRAME: THE SOURCE DOES, NOT THE PANEL. A UI source decides what
 * is on screen and hands the finished frame to the display service's present
 * entry point; the panel never asks a source what to draw, and nothing above
 * this seam reaches into a source's pixels, its arena or its runtime. Both
 * implementations below honour that literally:
 *
 *   src/ui_source_as.c      the pure-WAMR host (default): the pinned leafOS
 *                           CORE wasm and the pinned creative GUEST wasm are
 *                           both instantiated in WAMR (src/creative_guest.c);
 *                           two core ticks per panel frame at 60 Hz, the guest
 *                           presents at 30 Hz, gyrfalcon's own writer packs
 *                           the panel frame. No native C leafOS core exists.
 *   src/ui_source_legacy.c  the legacy WASM sketch runtime. Creates the KDP
 *                           frame, lets the sketch draw into it or paints the
 *                           fallback scene, presents.
 *
 * WHAT IS DELIBERATELY NOT HERE: no frame-number return value, no "has the
 * source anything to draw", no per-source geometry, no start/stop. Those would
 * each be a second thing the two implementations have to agree about, and the
 * two do not agree about them — the legacy source owns a WASM module and a hot
 * reload mailbox, the leafOS source owns a 307,712 B arena. One init, one tick,
 * and the frame is the source's problem.
 *
 * PACING IS NOT HERE EITHER. The 30 Hz frame period belongs to the task loop
 * that calls ui_source_tick() (src/creative_runtime.c), so a source cannot
 * disagree with the scheduler about how often it is asked for a frame.
 */
#ifndef AP510_UI_SOURCE_H
#define AP510_UI_SOURCE_H

#include <stdbool.h>
#include <stdint.h>

/*
 * Bring the source up. Returns false when it cannot produce a frame at all —
 * after printing why, in the same [ERROR] form the legacy runtime printed
 * before this seam existed. Called once, from the boot entry, before the UI
 * task is created; the scheduler does not start if it fails.
 */
bool ui_source_init(void);

/*
 * Produce one frame: everything from "a frame begins" to "the frame is
 * presented", inclusive. `frame_number` counts from 0 and is the same counter
 * the UI task has always kept; the legacy source uses it for the fallback
 * scene's motion, the leafOS source ignores it (its clock is its own tick
 * index) and says so.
 *
 * Called from the UI task only. It returns before the frame period elapses —
 * the caller delays.
 */
void ui_source_tick(uint32_t frame_number);

#endif /* AP510_UI_SOURCE_H */
