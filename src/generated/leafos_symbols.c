/* SPDX-License-Identifier: BSD-3-Clause */
/* GENERATED from tools/check_generated.py - do not edit by hand.
 *
 * Provenance: third_party/leafos/tools/sketch-api.json, the door surface of
 * leafos v0.40.1 at commit 1e5a97f58f4d40ac027d235bebd25696bebf2d2f
 * (third_party/PINS.json), with every signature cross-checked against
 * third_party/leafos/src/generated/sketch.generated.ts (what the guest
 * compiled against) and third_party/leafos/include/leafos/leafos_wasm.h
 * (the C function WAMR calls).
 *
 * 85 doors: 79 core imports (leafos's own lk_wasm_* wire doors,
 * compiled into leafos_core) plus
 * 6 HOST HELPERS this device implements (src/creative_guest.c),
 * because a guest cannot read the core's memory: the two copy-out doors and
 * the three recorder doors a sketch calls to read the core's state and the
 * frame it just drew.
 *
 * abi 524373: the low half IS this count, so a door added or removed
 * moves the handshake number in the same edit.
 *
 * ONE WRAPPER PER DOOR. WAMR's native ABI puts the exec_env pointer first
 * and the signature string describes the WASM parameters only, so a door
 * registered bare would read exec_env as its first argument. The wrappers
 * below are that one-argument shift, generated from the same signatures.
 *
 * The array is WRITABLE static storage, not const:
 * wasm_runtime_register_natives qsorts it in place and keeps the pointer for
 * the runtime's life.
 *
 * Regenerate: python3 tools/check_generated.py --write
 * Verify:     python3 tools/check_generated.py
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <wasm_export.h>

#include <leafos/leafos_wasm.h>

#include "creative_guest.h"

#define LEAFOS_DOOR_MODULE "leafos"
#define LEAFOS_DOOR_COUNT 85U
#define LEAFOS_REFUSED_COUNT 9U

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_style(wasm_exec_env_t exec_env, uint32_t arg0, uint32_t arg1, uint32_t arg2, uint32_t arg3, uint32_t arg4, uint32_t arg5, uint32_t arg6, uint32_t arg7, uint32_t arg8, uint32_t arg9, uint32_t arg10, uint32_t arg11, uint32_t arg12, uint32_t arg13, uint32_t arg14, uint32_t arg15, uint32_t arg16, uint32_t arg17) {
    (void)exec_env;
    return lk_wasm_style((int32_t)arg0, (int32_t)arg1, (int32_t)arg2, (int32_t)arg3, (int32_t)arg4, (int32_t)arg5, (int32_t)arg6, (int32_t)arg7, (int32_t)arg8, (int32_t)arg9, (int32_t)arg10, (int32_t)arg11, (int32_t)arg12, (int32_t)arg13, (int32_t)arg14, (int32_t)arg15, (int32_t)arg16, (int32_t)arg17);
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_box(wasm_exec_env_t exec_env, uint32_t arg0, uint32_t arg1, uint32_t arg2, uint32_t arg3) {
    (void)exec_env;
    return lk_wasm_box((int32_t)arg0, (int32_t)arg1, (int32_t)arg2, (int32_t)arg3);
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_sketch_flush(wasm_exec_env_t exec_env) {
    (void)exec_env;
    return lk_wasm_sketch_flush();
}

/* leafos_wasm.h */
static uint32_t wasm_door_lk_wasm_sketch_color(wasm_exec_env_t exec_env, uint32_t arg0, uint32_t arg1, uint32_t arg2, uint32_t arg3) {
    (void)exec_env;
    return lk_wasm_sketch_color((int32_t)arg0, (int32_t)arg1, (int32_t)arg2, (int32_t)arg3);
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_rect_mode(wasm_exec_env_t exec_env, uint32_t arg0) {
    (void)exec_env;
    return lk_wasm_rect_mode((int32_t)arg0);
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_ellipse_mode(wasm_exec_env_t exec_env, uint32_t arg0) {
    (void)exec_env;
    return lk_wasm_ellipse_mode((int32_t)arg0);
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_image_mode(wasm_exec_env_t exec_env, uint32_t arg0) {
    (void)exec_env;
    return lk_wasm_image_mode((int32_t)arg0);
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_colour_mode(wasm_exec_env_t exec_env, uint32_t arg0) {
    (void)exec_env;
    return lk_wasm_colour_mode((int32_t)arg0);
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_text_font(wasm_exec_env_t exec_env, uint32_t arg0) {
    (void)exec_env;
    return lk_wasm_text_font((int32_t)arg0);
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_text_size(wasm_exec_env_t exec_env, uint32_t arg0) {
    (void)exec_env;
    return lk_wasm_text_size((int32_t)arg0);
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_text_align(wasm_exec_env_t exec_env, uint32_t arg0) {
    (void)exec_env;
    return lk_wasm_text_align((int32_t)arg0);
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_text_slot(wasm_exec_env_t exec_env, uint32_t arg0) {
    (void)exec_env;
    return lk_wasm_text_slot((int32_t)arg0);
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_tint(wasm_exec_env_t exec_env, uint32_t arg0, uint32_t arg1, uint32_t arg2, uint32_t arg3) {
    (void)exec_env;
    return lk_wasm_tint((int32_t)arg0, (int32_t)arg1, (int32_t)arg2, (int32_t)arg3);
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_push(wasm_exec_env_t exec_env) {
    (void)exec_env;
    return lk_wasm_push();
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_pop(wasm_exec_env_t exec_env) {
    (void)exec_env;
    return lk_wasm_pop();
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_transform(wasm_exec_env_t exec_env, uint32_t arg0, uint32_t arg1) {
    (void)exec_env;
    return lk_wasm_transform((int32_t)arg0, (int32_t)arg1);
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_transform_reset(wasm_exec_env_t exec_env) {
    (void)exec_env;
    return lk_wasm_transform_reset();
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_ring(wasm_exec_env_t exec_env, uint32_t arg0, uint32_t arg1, uint32_t arg2) {
    (void)exec_env;
    return lk_wasm_ring((int32_t)arg0, (int32_t)arg1, (int32_t)arg2);
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_arc(wasm_exec_env_t exec_env, uint32_t arg0, uint32_t arg1, uint32_t arg2, uint32_t arg3, uint32_t arg4) {
    (void)exec_env;
    return lk_wasm_arc((int32_t)arg0, (int32_t)arg1, (int32_t)arg2, (int32_t)arg3, (int32_t)arg4);
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_arc_p5(wasm_exec_env_t exec_env, uint32_t arg0, uint32_t arg1, uint32_t arg2, uint32_t arg3, uint32_t arg4, uint32_t arg5) {
    (void)exec_env;
    return lk_wasm_arc_p5((int32_t)arg0, (int32_t)arg1, (int32_t)arg2, (int32_t)arg3, (int32_t)arg4, (int32_t)arg5);
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_ellipse(wasm_exec_env_t exec_env, uint32_t arg0, uint32_t arg1, uint32_t arg2, uint32_t arg3) {
    (void)exec_env;
    return lk_wasm_ellipse((int32_t)arg0, (int32_t)arg1, (int32_t)arg2, (int32_t)arg3);
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_circle(wasm_exec_env_t exec_env, uint32_t arg0, uint32_t arg1, uint32_t arg2) {
    (void)exec_env;
    return lk_wasm_circle((int32_t)arg0, (int32_t)arg1, (int32_t)arg2);
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_rect(wasm_exec_env_t exec_env, uint32_t arg0, uint32_t arg1, uint32_t arg2, uint32_t arg3, uint32_t arg4) {
    (void)exec_env;
    return lk_wasm_rect((int32_t)arg0, (int32_t)arg1, (int32_t)arg2, (int32_t)arg3, (int32_t)arg4);
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_line(wasm_exec_env_t exec_env, uint32_t arg0, uint32_t arg1, uint32_t arg2, uint32_t arg3) {
    (void)exec_env;
    return lk_wasm_line((int32_t)arg0, (int32_t)arg1, (int32_t)arg2, (int32_t)arg3);
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_triangle(wasm_exec_env_t exec_env, uint32_t arg0, uint32_t arg1, uint32_t arg2, uint32_t arg3, uint32_t arg4, uint32_t arg5) {
    (void)exec_env;
    return lk_wasm_triangle((int32_t)arg0, (int32_t)arg1, (int32_t)arg2, (int32_t)arg3, (int32_t)arg4, (int32_t)arg5);
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_clear(wasm_exec_env_t exec_env, uint32_t arg0, uint32_t arg1, uint32_t arg2, uint32_t arg3) {
    (void)exec_env;
    return lk_wasm_clear((int32_t)arg0, (int32_t)arg1, (int32_t)arg2, (int32_t)arg3);
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_line_rgba(wasm_exec_env_t exec_env, uint32_t arg0, uint32_t arg1, uint32_t arg2, uint32_t arg3, uint32_t arg4, uint32_t arg5, uint32_t arg6, uint32_t arg7) {
    (void)exec_env;
    return lk_wasm_line_rgba((int32_t)arg0, (int32_t)arg1, (int32_t)arg2, (int32_t)arg3, (int32_t)arg4, (int32_t)arg5, (int32_t)arg6, (int32_t)arg7);
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_point(wasm_exec_env_t exec_env, uint32_t arg0, uint32_t arg1, uint32_t arg2, uint32_t arg3, uint32_t arg4, uint32_t arg5) {
    (void)exec_env;
    return lk_wasm_point((int32_t)arg0, (int32_t)arg1, (int32_t)arg2, (int32_t)arg3, (int32_t)arg4, (int32_t)arg5);
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_rect_outline(wasm_exec_env_t exec_env, uint32_t arg0, uint32_t arg1, uint32_t arg2, uint32_t arg3, uint32_t arg4) {
    (void)exec_env;
    return lk_wasm_rect_outline((int32_t)arg0, (int32_t)arg1, (int32_t)arg2, (int32_t)arg3, (int32_t)arg4);
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_coverage(wasm_exec_env_t exec_env, uint32_t arg0, uint32_t arg1, uint32_t arg2, uint32_t arg3, uint32_t arg4, uint32_t arg5, uint32_t arg6, uint32_t arg7, uint32_t arg8, uint32_t arg9, uint32_t arg10, uint32_t arg11) {
    (void)exec_env;
    return lk_wasm_coverage((int32_t)arg0, (int32_t)arg1, (int32_t)arg2, (int32_t)arg3, (int32_t)arg4, (int32_t)arg5, (int32_t)arg6, (int32_t)arg7, (int32_t)arg8, (int32_t)arg9, (int32_t)arg10, (int32_t)arg11);
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_text_p5(wasm_exec_env_t exec_env, uint32_t arg0, uint32_t arg1, uint32_t arg2, uint32_t arg3, uint32_t arg4, uint32_t arg5, uint32_t arg6, uint32_t arg7, uint32_t arg8, uint32_t arg9, uint32_t arg10, uint32_t arg11, uint32_t arg12) {
    (void)exec_env;
    return lk_wasm_text_p5((int32_t)arg0, (int32_t)arg1, (int32_t)arg2, (int32_t)arg3, (int32_t)arg4, (int32_t)arg5, (int32_t)arg6, (int32_t)arg7, (int32_t)arg8, (int32_t)arg9, (int32_t)arg10, (int32_t)arg11, (int32_t)arg12);
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_font_face(wasm_exec_env_t exec_env, uint32_t arg0, uint32_t arg1, uint32_t arg2, uint32_t arg3, uint32_t arg4, uint32_t arg5) {
    (void)exec_env;
    return lk_wasm_font_face((int32_t)arg0, (int32_t)arg1, (int32_t)arg2, (int32_t)arg3, (int32_t)arg4, (int32_t)arg5);
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_res_declare(wasm_exec_env_t exec_env, uint32_t arg0, uint32_t arg1, uint32_t arg2, uint32_t arg3, uint32_t arg4, uint32_t arg5, uint32_t arg6) {
    (void)exec_env;
    return lk_wasm_res_declare((int32_t)arg0, (int32_t)arg1, (int32_t)arg2, (int32_t)arg3, (int32_t)arg4, (int32_t)arg5, (int32_t)arg6);
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_res_chunk(wasm_exec_env_t exec_env, uint32_t arg0, uint32_t arg1, uint32_t arg2, uint32_t arg3) {
    (void)exec_env;
    return lk_wasm_res_chunk((int32_t)arg0, (int32_t)arg1, (int32_t)arg2, (int32_t)arg3);
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_res_commit(wasm_exec_env_t exec_env, uint32_t arg0, uint32_t arg1) {
    (void)exec_env;
    return lk_wasm_res_commit((int32_t)arg0, (int32_t)arg1);
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_res_evict(wasm_exec_env_t exec_env, uint32_t arg0) {
    (void)exec_env;
    return lk_wasm_res_evict((int32_t)arg0);
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_shape_begin(wasm_exec_env_t exec_env) {
    (void)exec_env;
    return lk_wasm_shape_begin();
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_shape_vertex(wasm_exec_env_t exec_env, uint32_t arg0, uint32_t arg1) {
    (void)exec_env;
    return lk_wasm_shape_vertex((int32_t)arg0, (int32_t)arg1);
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_shape_end(wasm_exec_env_t exec_env, uint32_t arg0) {
    (void)exec_env;
    return lk_wasm_shape_end((int32_t)arg0);
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_image(wasm_exec_env_t exec_env, uint32_t arg0, uint32_t arg1, uint32_t arg2, uint32_t arg3, uint32_t arg4, uint32_t arg5, uint32_t arg6, uint32_t arg7, uint32_t arg8) {
    (void)exec_env;
    return lk_wasm_image((int32_t)arg0, (int32_t)arg1, (int32_t)arg2, (int32_t)arg3, (int32_t)arg4, (int32_t)arg5, (int32_t)arg6, (int32_t)arg7, (int32_t)arg8);
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_nav_event(wasm_exec_env_t exec_env, uint32_t arg0) {
    (void)exec_env;
    return lk_wasm_nav_event((int32_t)arg0);
}

/* leafos_wasm.h */
static void wasm_door_lk_wasm_event(wasm_exec_env_t exec_env, uint32_t arg0, uint32_t arg1, uint32_t arg2, uint32_t arg3) {
    (void)exec_env;
    lk_wasm_event((int32_t)arg0, (int32_t)arg1, (int32_t)arg2, (int32_t)arg3);
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_liked_toggle(wasm_exec_env_t exec_env, uint32_t arg0) {
    (void)exec_env;
    return lk_wasm_liked_toggle((int32_t)arg0);
}

/* leafos_wasm.h */
static void wasm_door_lk_wasm_seek_set(wasm_exec_env_t exec_env, uint32_t arg0) {
    (void)exec_env;
    lk_wasm_seek_set((int32_t)arg0);
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_seek(wasm_exec_env_t exec_env) {
    (void)exec_env;
    return lk_wasm_seek();
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_selection(wasm_exec_env_t exec_env) {
    (void)exec_env;
    return lk_wasm_selection();
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_playing(wasm_exec_env_t exec_env) {
    (void)exec_env;
    return lk_wasm_playing();
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_motion_ease(wasm_exec_env_t exec_env, uint32_t arg0, uint32_t arg1, uint32_t arg2, uint32_t arg3, uint32_t arg4) {
    (void)exec_env;
    return lk_wasm_motion_ease((int32_t)arg0, (int32_t)arg1, (int32_t)arg2, (int32_t)arg3, (int32_t)arg4);
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_motion_to(wasm_exec_env_t exec_env, uint32_t arg0, uint32_t arg1, uint32_t arg2, uint32_t arg3) {
    (void)exec_env;
    return lk_wasm_motion_to((int32_t)arg0, (int32_t)arg1, (int32_t)arg2, (int32_t)arg3);
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_motion_spring(wasm_exec_env_t exec_env, uint32_t arg0, uint32_t arg1, uint32_t arg2, uint32_t arg3) {
    (void)exec_env;
    return lk_wasm_motion_spring((int32_t)arg0, (int32_t)arg1, (int32_t)arg2, (int32_t)arg3);
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_motion_cancel(wasm_exec_env_t exec_env, uint32_t arg0) {
    (void)exec_env;
    return lk_wasm_motion_cancel((int32_t)arg0);
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_volume(wasm_exec_env_t exec_env) {
    (void)exec_env;
    return lk_wasm_volume();
}

/* leafos_wasm.h */
static void wasm_door_lk_wasm_volume_set(wasm_exec_env_t exec_env, uint32_t arg0) {
    (void)exec_env;
    lk_wasm_volume_set((int32_t)arg0);
}

/* leafos_wasm.h */
static void wasm_door_lk_wasm_media_set(wasm_exec_env_t exec_env, uint32_t arg0, uint32_t arg1) {
    (void)exec_env;
    lk_wasm_media_set((int32_t)arg0, (int32_t)arg1);
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_media_duration(wasm_exec_env_t exec_env) {
    (void)exec_env;
    return lk_wasm_media_duration();
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_media_position(wasm_exec_env_t exec_env) {
    (void)exec_env;
    return lk_wasm_media_position();
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_playback_advance(wasm_exec_env_t exec_env, uint32_t arg0, uint32_t arg1) {
    (void)exec_env;
    return lk_wasm_playback_advance((int32_t)arg0, (int32_t)arg1);
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_record_current(wasm_exec_env_t exec_env) {
    (void)exec_env;
    return lk_wasm_record_current();
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_playing_liked(wasm_exec_env_t exec_env, uint32_t arg0) {
    (void)exec_env;
    return lk_wasm_playing_liked((int32_t)arg0);
}

/* leafos_wasm.h */
static uint32_t wasm_door_lk_wasm_playing_liked_mask(wasm_exec_env_t exec_env) {
    (void)exec_env;
    return lk_wasm_playing_liked_mask();
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_screen(wasm_exec_env_t exec_env) {
    (void)exec_env;
    return lk_wasm_screen();
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_last_reason(wasm_exec_env_t exec_env) {
    (void)exec_env;
    return lk_wasm_last_reason();
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_audio_asset(wasm_exec_env_t exec_env) {
    (void)exec_env;
    return lk_wasm_audio_asset();
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_queue_count(wasm_exec_env_t exec_env) {
    (void)exec_env;
    return lk_wasm_queue_count();
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_queue_index(wasm_exec_env_t exec_env) {
    (void)exec_env;
    return lk_wasm_queue_index();
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_queue_track(wasm_exec_env_t exec_env) {
    (void)exec_env;
    return lk_wasm_queue_track();
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_queue_release(wasm_exec_env_t exec_env) {
    (void)exec_env;
    return lk_wasm_queue_release();
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_queue_next(wasm_exec_env_t exec_env) {
    (void)exec_env;
    return lk_wasm_queue_next();
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_queue_prev(wasm_exec_env_t exec_env) {
    (void)exec_env;
    return lk_wasm_queue_prev();
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_queue_repeat(wasm_exec_env_t exec_env) {
    (void)exec_env;
    return lk_wasm_queue_repeat();
}

/* leafos_wasm.h */
static void wasm_door_lk_wasm_queue_set_repeat(wasm_exec_env_t exec_env, uint32_t arg0) {
    (void)exec_env;
    lk_wasm_queue_set_repeat((int32_t)arg0);
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_playing_scrub(wasm_exec_env_t exec_env) {
    (void)exec_env;
    return lk_wasm_playing_scrub();
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_seek_take(wasm_exec_env_t exec_env) {
    (void)exec_env;
    return lk_wasm_seek_take();
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_toggle_play(wasm_exec_env_t exec_env) {
    (void)exec_env;
    return lk_wasm_toggle_play();
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_screen_req(wasm_exec_env_t exec_env, uint32_t arg0) {
    (void)exec_env;
    return lk_wasm_screen_req((int32_t)arg0);
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_text_shadow_set(wasm_exec_env_t exec_env, uint32_t arg0, uint32_t arg1, uint32_t arg2, uint32_t arg3, uint32_t arg4, uint32_t arg5, uint32_t arg6) {
    (void)exec_env;
    return lk_wasm_text_shadow_set((int32_t)arg0, (int32_t)arg1, (int32_t)arg2, (int32_t)arg3, (int32_t)arg4, (int32_t)arg5, (int32_t)arg6);
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_text_shadow_get(wasm_exec_env_t exec_env, uint32_t arg0) {
    (void)exec_env;
    return lk_wasm_text_shadow_get((int32_t)arg0);
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_setting_get(wasm_exec_env_t exec_env, uint32_t arg0) {
    (void)exec_env;
    return lk_wasm_setting_get((int32_t)arg0);
}

/* leafos_wasm.h */
static int32_t wasm_door_lk_wasm_setting_set(wasm_exec_env_t exec_env, uint32_t arg0, uint32_t arg1) {
    (void)exec_env;
    return lk_wasm_setting_set((int32_t)arg0, (int32_t)arg1);
}

/* src/creative_guest.c */
static int32_t wasm_door_lk_wasm_sketch_begin(wasm_exec_env_t exec_env) {
    (void)exec_env;
    return lk_wasm_sketch_begin();
}

/* src/creative_guest.c */
static int32_t wasm_door_lk_wasm_sketch_frame(wasm_exec_env_t exec_env, uint32_t arg0, uint32_t arg1) {
    (void)exec_env;
    return lk_wasm_sketch_frame((int32_t)arg0, (int32_t)arg1);
}

/* src/creative_guest.c */
static int32_t wasm_door_lk_wasm_sketch_capture_open(wasm_exec_env_t exec_env) {
    (void)exec_env;
    return lk_wasm_sketch_capture_open();
}

/* src/creative_guest.c */
static int32_t wasm_door_lk_wasm_sketch_stream(wasm_exec_env_t exec_env, uint32_t arg0, uint32_t arg1) {
    (void)exec_env;
    return lk_wasm_sketch_stream((int32_t)arg0, (int32_t)arg1);
}

/* src/creative_guest.c */
static int32_t wasm_door_lk_wasm_state_read(wasm_exec_env_t exec_env, uint32_t arg0, uint32_t arg1) {
    (void)exec_env;
    return lk_wasm_state_read((int32_t)arg0, (int32_t)arg1);
}

/* src/creative_guest.c */
static int32_t wasm_door_lk_wasm_state_read_lane(wasm_exec_env_t exec_env, uint32_t arg0, uint32_t arg1, uint32_t arg2) {
    (void)exec_env;
    return lk_wasm_state_read_lane((int32_t)arg0, (int32_t)arg1, (int32_t)arg2);
}

/* One row per door, in the pin's own order so a diff shows a door moving.
 * WAMR sorts this array itself. */
/*
 * NOLINTBEGIN(performance-no-int-to-ptr): NativeSymbol.func_ptr is a void *
 * and a function pointer reaches it through uintptr_t, because a direct
 * function-to-object pointer cast is not ISO C and the device build compiles
 * with -Wpedantic -Werror. One of the two has to be waived; this is the one
 * that leaves the standard C conversion visible, and WAMR's own
 * EXPORT_WASM_API macro waives the same thing the other way round.
 */
static NativeSymbol g_leafos_doors[LEAFOS_DOOR_COUNT] = {
    {"lk_wasm_style", (void *)(uintptr_t)wasm_door_lk_wasm_style, "(iiiiiiiiiiiiiiiiii)i", NULL},
    {"lk_wasm_box", (void *)(uintptr_t)wasm_door_lk_wasm_box, "(iiii)i", NULL},
    {"lk_wasm_sketch_flush", (void *)(uintptr_t)wasm_door_lk_wasm_sketch_flush, "()i", NULL},
    {"lk_wasm_sketch_color", (void *)(uintptr_t)wasm_door_lk_wasm_sketch_color, "(iiii)i", NULL},
    {"lk_wasm_rect_mode", (void *)(uintptr_t)wasm_door_lk_wasm_rect_mode, "(i)i", NULL},
    {"lk_wasm_ellipse_mode", (void *)(uintptr_t)wasm_door_lk_wasm_ellipse_mode, "(i)i", NULL},
    {"lk_wasm_image_mode", (void *)(uintptr_t)wasm_door_lk_wasm_image_mode, "(i)i", NULL},
    {"lk_wasm_colour_mode", (void *)(uintptr_t)wasm_door_lk_wasm_colour_mode, "(i)i", NULL},
    {"lk_wasm_text_font", (void *)(uintptr_t)wasm_door_lk_wasm_text_font, "(i)i", NULL},
    {"lk_wasm_text_size", (void *)(uintptr_t)wasm_door_lk_wasm_text_size, "(i)i", NULL},
    {"lk_wasm_text_align", (void *)(uintptr_t)wasm_door_lk_wasm_text_align, "(i)i", NULL},
    {"lk_wasm_text_slot", (void *)(uintptr_t)wasm_door_lk_wasm_text_slot, "(i)i", NULL},
    {"lk_wasm_tint", (void *)(uintptr_t)wasm_door_lk_wasm_tint, "(iiii)i", NULL},
    {"lk_wasm_push", (void *)(uintptr_t)wasm_door_lk_wasm_push, "()i", NULL},
    {"lk_wasm_pop", (void *)(uintptr_t)wasm_door_lk_wasm_pop, "()i", NULL},
    {"lk_wasm_transform", (void *)(uintptr_t)wasm_door_lk_wasm_transform, "(ii)i", NULL},
    {"lk_wasm_transform_reset", (void *)(uintptr_t)wasm_door_lk_wasm_transform_reset, "()i", NULL},
    {"lk_wasm_ring", (void *)(uintptr_t)wasm_door_lk_wasm_ring, "(iii)i", NULL},
    {"lk_wasm_arc", (void *)(uintptr_t)wasm_door_lk_wasm_arc, "(iiiii)i", NULL},
    {"lk_wasm_arc_p5", (void *)(uintptr_t)wasm_door_lk_wasm_arc_p5, "(iiiiii)i", NULL},
    {"lk_wasm_ellipse", (void *)(uintptr_t)wasm_door_lk_wasm_ellipse, "(iiii)i", NULL},
    {"lk_wasm_circle", (void *)(uintptr_t)wasm_door_lk_wasm_circle, "(iii)i", NULL},
    {"lk_wasm_rect", (void *)(uintptr_t)wasm_door_lk_wasm_rect, "(iiiii)i", NULL},
    {"lk_wasm_line", (void *)(uintptr_t)wasm_door_lk_wasm_line, "(iiii)i", NULL},
    {"lk_wasm_triangle", (void *)(uintptr_t)wasm_door_lk_wasm_triangle, "(iiiiii)i", NULL},
    {"lk_wasm_clear", (void *)(uintptr_t)wasm_door_lk_wasm_clear, "(iiii)i", NULL},
    {"lk_wasm_line_rgba", (void *)(uintptr_t)wasm_door_lk_wasm_line_rgba, "(iiiiiiii)i", NULL},
    {"lk_wasm_point", (void *)(uintptr_t)wasm_door_lk_wasm_point, "(iiiiii)i", NULL},
    {"lk_wasm_rect_outline", (void *)(uintptr_t)wasm_door_lk_wasm_rect_outline, "(iiiii)i", NULL},
    {"lk_wasm_coverage", (void *)(uintptr_t)wasm_door_lk_wasm_coverage, "(iiiiiiiiiiii)i", NULL},
    {"lk_wasm_text_p5", (void *)(uintptr_t)wasm_door_lk_wasm_text_p5, "(iiiiiiiiiiiii)i", NULL},
    {"lk_wasm_font_face", (void *)(uintptr_t)wasm_door_lk_wasm_font_face, "(iiiiii)i", NULL},
    {"lk_wasm_res_declare", (void *)(uintptr_t)wasm_door_lk_wasm_res_declare, "(iiiiiii)i", NULL},
    {"lk_wasm_res_chunk", (void *)(uintptr_t)wasm_door_lk_wasm_res_chunk, "(iiii)i", NULL},
    {"lk_wasm_res_commit", (void *)(uintptr_t)wasm_door_lk_wasm_res_commit, "(ii)i", NULL},
    {"lk_wasm_res_evict", (void *)(uintptr_t)wasm_door_lk_wasm_res_evict, "(i)i", NULL},
    {"lk_wasm_shape_begin", (void *)(uintptr_t)wasm_door_lk_wasm_shape_begin, "()i", NULL},
    {"lk_wasm_shape_vertex", (void *)(uintptr_t)wasm_door_lk_wasm_shape_vertex, "(ii)i", NULL},
    {"lk_wasm_shape_end", (void *)(uintptr_t)wasm_door_lk_wasm_shape_end, "(i)i", NULL},
    {"lk_wasm_image", (void *)(uintptr_t)wasm_door_lk_wasm_image, "(iiiiiiiii)i", NULL},
    {"lk_wasm_nav_event", (void *)(uintptr_t)wasm_door_lk_wasm_nav_event, "(i)i", NULL},
    {"lk_wasm_event", (void *)(uintptr_t)wasm_door_lk_wasm_event, "(iiii)", NULL},
    {"lk_wasm_liked_toggle", (void *)(uintptr_t)wasm_door_lk_wasm_liked_toggle, "(i)i", NULL},
    {"lk_wasm_seek_set", (void *)(uintptr_t)wasm_door_lk_wasm_seek_set, "(i)", NULL},
    {"lk_wasm_seek", (void *)(uintptr_t)wasm_door_lk_wasm_seek, "()i", NULL},
    {"lk_wasm_selection", (void *)(uintptr_t)wasm_door_lk_wasm_selection, "()i", NULL},
    {"lk_wasm_playing", (void *)(uintptr_t)wasm_door_lk_wasm_playing, "()i", NULL},
    {"lk_wasm_motion_ease", (void *)(uintptr_t)wasm_door_lk_wasm_motion_ease, "(iiiii)i", NULL},
    {"lk_wasm_motion_to", (void *)(uintptr_t)wasm_door_lk_wasm_motion_to, "(iiii)i", NULL},
    {"lk_wasm_motion_spring", (void *)(uintptr_t)wasm_door_lk_wasm_motion_spring, "(iiii)i", NULL},
    {"lk_wasm_motion_cancel", (void *)(uintptr_t)wasm_door_lk_wasm_motion_cancel, "(i)i", NULL},
    {"lk_wasm_volume", (void *)(uintptr_t)wasm_door_lk_wasm_volume, "()i", NULL},
    {"lk_wasm_volume_set", (void *)(uintptr_t)wasm_door_lk_wasm_volume_set, "(i)", NULL},
    {"lk_wasm_media_set", (void *)(uintptr_t)wasm_door_lk_wasm_media_set, "(ii)", NULL},
    {"lk_wasm_media_duration", (void *)(uintptr_t)wasm_door_lk_wasm_media_duration, "()i", NULL},
    {"lk_wasm_media_position", (void *)(uintptr_t)wasm_door_lk_wasm_media_position, "()i", NULL},
    {"lk_wasm_playback_advance", (void *)(uintptr_t)wasm_door_lk_wasm_playback_advance, "(ii)i", NULL},
    {"lk_wasm_record_current", (void *)(uintptr_t)wasm_door_lk_wasm_record_current, "()i", NULL},
    {"lk_wasm_playing_liked", (void *)(uintptr_t)wasm_door_lk_wasm_playing_liked, "(i)i", NULL},
    {"lk_wasm_playing_liked_mask", (void *)(uintptr_t)wasm_door_lk_wasm_playing_liked_mask, "()i", NULL},
    {"lk_wasm_screen", (void *)(uintptr_t)wasm_door_lk_wasm_screen, "()i", NULL},
    {"lk_wasm_last_reason", (void *)(uintptr_t)wasm_door_lk_wasm_last_reason, "()i", NULL},
    {"lk_wasm_audio_asset", (void *)(uintptr_t)wasm_door_lk_wasm_audio_asset, "()i", NULL},
    {"lk_wasm_queue_count", (void *)(uintptr_t)wasm_door_lk_wasm_queue_count, "()i", NULL},
    {"lk_wasm_queue_index", (void *)(uintptr_t)wasm_door_lk_wasm_queue_index, "()i", NULL},
    {"lk_wasm_queue_track", (void *)(uintptr_t)wasm_door_lk_wasm_queue_track, "()i", NULL},
    {"lk_wasm_queue_release", (void *)(uintptr_t)wasm_door_lk_wasm_queue_release, "()i", NULL},
    {"lk_wasm_queue_next", (void *)(uintptr_t)wasm_door_lk_wasm_queue_next, "()i", NULL},
    {"lk_wasm_queue_prev", (void *)(uintptr_t)wasm_door_lk_wasm_queue_prev, "()i", NULL},
    {"lk_wasm_queue_repeat", (void *)(uintptr_t)wasm_door_lk_wasm_queue_repeat, "()i", NULL},
    {"lk_wasm_queue_set_repeat", (void *)(uintptr_t)wasm_door_lk_wasm_queue_set_repeat, "(i)", NULL},
    {"lk_wasm_playing_scrub", (void *)(uintptr_t)wasm_door_lk_wasm_playing_scrub, "()i", NULL},
    {"lk_wasm_seek_take", (void *)(uintptr_t)wasm_door_lk_wasm_seek_take, "()i", NULL},
    {"lk_wasm_toggle_play", (void *)(uintptr_t)wasm_door_lk_wasm_toggle_play, "()i", NULL},
    {"lk_wasm_screen_req", (void *)(uintptr_t)wasm_door_lk_wasm_screen_req, "(i)i", NULL},
    {"lk_wasm_text_shadow_set", (void *)(uintptr_t)wasm_door_lk_wasm_text_shadow_set, "(iiiiiii)i", NULL},
    {"lk_wasm_text_shadow_get", (void *)(uintptr_t)wasm_door_lk_wasm_text_shadow_get, "(i)i", NULL},
    {"lk_wasm_setting_get", (void *)(uintptr_t)wasm_door_lk_wasm_setting_get, "(i)i", NULL},
    {"lk_wasm_setting_set", (void *)(uintptr_t)wasm_door_lk_wasm_setting_set, "(ii)i", NULL},
    {"lk_wasm_sketch_begin", (void *)(uintptr_t)wasm_door_lk_wasm_sketch_begin, "()i", NULL},
    {"lk_wasm_sketch_frame", (void *)(uintptr_t)wasm_door_lk_wasm_sketch_frame, "(ii)i", NULL},
    {"lk_wasm_sketch_capture_open", (void *)(uintptr_t)wasm_door_lk_wasm_sketch_capture_open, "()i", NULL},
    {"lk_wasm_sketch_stream", (void *)(uintptr_t)wasm_door_lk_wasm_sketch_stream, "(ii)i", NULL},
    {"lk_wasm_state_read", (void *)(uintptr_t)wasm_door_lk_wasm_state_read, "(ii)i", NULL},
    {"lk_wasm_state_read_lane", (void *)(uintptr_t)wasm_door_lk_wasm_state_read_lane, "(iii)i", NULL},
};
/* NOLINTEND(performance-no-int-to-ptr) */

/* LK_WASM_EXPORT C symbols a guest must NOT be handed. Four RETAIN a guest
 * offset (cover_bind, text_bind, atlas_bind, pack_bind) and WAMR may move
 * linear memory on growth, so the offset can go stale; sketch_capture_set
 * stages into bridge statics and has no device consumer. Refusing them by
 * name BEFORE instantiate is what keeps a device-incompatible guest out of
 * the image instead of drawing a wrong picture. */
static const char *const g_leafos_refused[LEAFOS_REFUSED_COUNT] = {
    "lk_wasm_cover_bind",
    "lk_wasm_text_bind",
    "lk_wasm_atlas_bind",
    "lk_wasm_pack_bind",
    "lk_wasm_sketch_capture_set",
    "lk_wasm_fill",
    "lk_wasm_no_fill",
    "lk_wasm_stroke",
    "lk_wasm_no_stroke",
};

NativeSymbol *leafos_door_table(size_t *count) {
    if (count != NULL) {
        *count = (size_t)LEAFOS_DOOR_COUNT;
    }
    return g_leafos_doors;
}

const char *leafos_door_module(void) { return LEAFOS_DOOR_MODULE; }

int32_t leafos_door_abi(void) { return 524373; }

size_t leafos_refused_count(void) { return (size_t)LEAFOS_REFUSED_COUNT; }

const char *leafos_refused_name(size_t index) {
    if (index >= (size_t)LEAFOS_REFUSED_COUNT) {
        return NULL;
    }
    return g_leafos_refused[index];
}

bool leafos_door_refused(const char *name) {
    size_t i;

    if (name == NULL) {
        return false;
    }
    for (i = 0U; i < (size_t)LEAFOS_REFUSED_COUNT; ++i) {
        if (strcmp(g_leafos_refused[i], name) == 0) {
            return true;
        }
    }
    return false;
}
