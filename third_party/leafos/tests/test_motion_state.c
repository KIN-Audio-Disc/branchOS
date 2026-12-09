/* test_motion_state.c — motion-gate: the core-owned registry and its third lane.
 *
 * The registry lives in the arena tail, not in lk_core and not in a global, so
 * two cores in one process must not share a tween. The state lane is the same
 * wire walk as the pin's motion_state record: repeated (id, width, value),
 * little-endian, with one record per active slot and one transition pseudo-slot.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <nautilus/nt_motion.h>
#include <nautilus/nt_spring.h>

#include "leafos_core.h"
#include "leafos_motion.h"
#include "leafos_pack.h"
#include "playback.h"
#include "weaver/weaver.h"
#include "gyrfalcon_ops.h"
#include "harness.h"

static uint8_t g_arena[LK_CORE_ARENA_BYTES];
#define Q 65536

static int field_bytes(const uint8_t *lane, uint8_t id, const uint8_t **value,
                       uint8_t *width_out) {
  gfx_record_reader r;
  const gfx_record_field *field = 0;
  const uint8_t *v = 0;
  uint8_t width = 0;

  if (gfx_record_open(&r, lane + 2, (size_t)lane[1]) != GFX_RECORD_OK)
    return 0;
  while (gfx_record_next(&r, gfx_record_motion_state_fields,
                         GFX_RECORD_MOTION_STATE_COUNT, &field, &v, &width) == 1) {
    if (field != 0 && field->id == id) {
      *value = v;
      if (width_out != 0)
        *width_out = width;
      return 1;
    }
  }
  return 0;
}

static uint32_t field_u(const uint8_t *lane, uint8_t id, uint8_t *width_out) {
  const uint8_t *v = 0;
  uint8_t width = 0;
  if (!field_bytes(lane, id, &v, &width))
    return 0xFFFFFFFFu;
  if (width_out != 0)
    *width_out = width;
  return gfx_record_get_u(v, width);
}

static int32_t field_i(const uint8_t *lane, uint8_t id, uint8_t *width_out) {
  const uint8_t *v = 0;
  uint8_t width = 0;
  if (!field_bytes(lane, id, &v, &width))
    return -1;
  if (width_out != 0)
    *width_out = width;
  return gfx_record_get_i(v, width);
}

static int count_id(const uint8_t *lane, uint8_t id) {
  gfx_record_reader r;
  const gfx_record_field *field = 0;
  const uint8_t *v = 0;
  uint8_t width = 0;
  int n = 0;

  if (gfx_record_open(&r, lane + 2, (size_t)lane[1]) != GFX_RECORD_OK)
    return -1;
  while (gfx_record_next(&r, gfx_record_motion_state_fields,
                         GFX_RECORD_MOTION_STATE_COUNT, &field, &v, &width) == 1)
    if (field != 0 && field->id == id)
      n++;
  return n;
}

/* Every motion_state record — one per active slot plus the transition
 * pseudo-slot — must carry the generation AND its target in the SAME record:
 * the two are one publication, not two independent patches. */
static int reset_pair_records(const uint8_t *lane, uint16_t gen,
                              int32_t target) {
  gfx_record_reader r;
  const gfx_record_field *field = 0;
  const uint8_t *v = 0;
  uint8_t width = 0;
  int records = 0;
  int have_gen = 0;
  int have_target = 0;

  if (gfx_record_open(&r, lane + 2, (size_t)lane[1]) != GFX_RECORD_OK)
    return -1;
  while (gfx_record_next(&r, gfx_record_motion_state_fields,
                         GFX_RECORD_MOTION_STATE_COUNT, &field, &v, &width) == 1) {
    if (field == 0)
      continue;
    if (field->id == GFX_OP_MOTION_STATE_ID_MOTION_SLOT && width == 1u) {
      if (records > 0 && (!have_gen || !have_target)) return -1;
      records++;
      have_gen = 0;
      have_target = 0;
    } else if (field->id ==
               GFX_OP_MOTION_STATE_ID_MOTION_CURSOR_RESET_GENERATION) {
      CHECK(width == 2u && gfx_record_get_u(v, width) == (uint32_t)gen,
            "record %d has generation %u, not %u", records,
            (unsigned)gfx_record_get_u(v, width), (unsigned)gen);
      have_gen = 1;
    } else if (field->id ==
               GFX_OP_MOTION_STATE_ID_MOTION_CURSOR_RESET_TARGET_Q16) {
      CHECK(width == 4u && gfx_record_get_i(v, width) == target,
            "record %d has target %d, not %d", records,
            (int)gfx_record_get_i(v, width), (int)target);
      have_target = 1;
    }
  }
  if (records == 0 || !have_gen || !have_target) return -1;
  return records;
}

/* Every motion_state record also carries the generation the core published. */
static int generation_records(const uint8_t *lane, uint16_t expected) {
  gfx_record_reader r;
  const gfx_record_field *field = 0;
  const uint8_t *v = 0;
  uint8_t width = 0;
  int n = 0;

  if (gfx_record_open(&r, lane + 2, (size_t)lane[1]) != GFX_RECORD_OK)
    return -1;
  while (gfx_record_next(&r, gfx_record_motion_state_fields,
                         GFX_RECORD_MOTION_STATE_COUNT, &field, &v, &width) == 1) {
    if (field != 0 && field->id == GFX_OP_MOTION_STATE_ID_MOTION_CURSOR_RESET_GENERATION) {
      CHECK(width == 2u, "the generation is the pin's u16 field");
      CHECK(gfx_record_get_u(v, width) == (uint32_t)expected,
            "the lane publishes generation %u (%u)",
            (unsigned)expected, (unsigned)gfx_record_get_u(v, width));
      n++;
    }
  }
  return n;
}

static void gate_curve_registry(lk_core *c) {
  lk_motion_slot_view view;
  int32_t v;

  CHECK(lk_motion_active_mask(c) == 0u, "init has no active slot");
  CHECK(lk_motion_to(c, 0, 4 * Q, 4, NT_MOTION_LINEAR) == 0, "start a tween");
  CHECK(lk_motion_view(c, 0, &view) == 0, "the slot view reads back");
  CHECK(view.kind == LK_MOTION_KIND_CURVE && view.active == 1u, "curve owns slot 0");
  CHECK(view.from_q16 == 0 && view.value_q16 == 0, "the tween starts at zero");
  CHECK(lk_motion_active_mask(c) == 1u, "slot 0 is active");

  lk_tick(c, 0, 0);
  v = lk_motion_value(c, 0);
  CHECK(v > 0 && v < 4 * Q, "one tick moves part of the way (%d)", (int)v);
  CHECK(lk_motion_velocity(c, 0) == v, "Q16 velocity is this tick's delta");

  CHECK(lk_motion_to(c, 0, 0, 4, NT_MOTION_LINEAR) == 0, "retarget the tween");
  CHECK(lk_motion_view(c, 0, &view) == 0, "the retarget reads back");
  CHECK(view.from_q16 == v && view.value_q16 == v,
        "a curve retarget starts from the CURRENT value, not its old origin");
  lk_tick(c, 0, 0);
  CHECK(lk_motion_value(c, 0) < v, "the new target moves the value back down");
  printf("curve: value/velocity/retarget from current value\n");
}

/* The PLAYING ring's NEXT/PREV gesture jumps slot 0 straight to zero: the
 * next 30 Hz present must see an idle slot at zero, not a one-tick tween and
 * not the old animated value. A cancel would HOLD the current value (proved
 * in gate_cancel_and_mask below), so the jump writes the fields directly. */
static void gate_instant_zero_reset(lk_core *c) {
  lk_motion_slot_view view;
  int32_t before;
  uint16_t gen = lk_motion_cursor_reset_generation(c);

  CHECK(lk_motion_to(c, 0, 40 * Q, 4, NT_MOTION_LINEAR) == 0,
        "start a non-zero tween for the reset");
  lk_tick(c, 0, 0);
  lk_tick(c, 0, 0);
  before = lk_motion_value(c, 0);
  CHECK(before > 0 && before < 40 * Q, "the tween is mid-flight (%d)", (int)before);

  CHECK(lk_motion_cursor_reset(c) == 0, "jump to zero directly");
  CHECK(lk_motion_value(c, 0) == 0, "the jump lands on this command, no tick");
  CHECK(lk_motion_view(c, 0, &view) == 0, "the jump reads back");
  CHECK(view.kind == (uint8_t)LK_MOTION_KIND_NONE && view.active == 0u &&
            view.duration_ticks == 0u && view.elapsed_ticks == 0u,
        "no curve or sampler survives the jump");
  CHECK(view.from_q16 == 0 && view.to_q16 == 0 && view.velocity_q16 == 0,
        "every visible Q16 field names the zero target");
  CHECK((lk_motion_active_mask(c) & 1u) == 0u, "the reset slot is inactive");
  CHECK(lk_motion_cursor_reset_generation(c) == (uint16_t)(gen + 1u),
        "the accepted zero wrapper bumps the generation once");
  lk_tick(c, 0, 0);
  CHECK(lk_motion_value(c, 0) == 0, "the idle slot holds zero on later ticks");
  printf("instant zero jump: %d -> 0 on the command, slot idle\n", (int)before);
}

/* The core's transport verbs own the jump: NEXT/PREV on an accepted entry
 * move land at zero; FF/REWIND on an in-range seek with a known duration move
 * the tab's position and land at the NEW seeked Q16 target. Each accepted
 * command publishes one generation; refusals publish nothing. */
static void gate_transport_generation(lk_core *c) {
  weaver_queue_t *q = lk_transport_queue(c);
  lk_motion_slot_view view;
  const uint8_t *lane;
  uint16_t gen;
  int track;
  int i;
  static const struct {
    int seek;
    int pos;
    int32_t target_q16;
  } seeks[] = {{25, 10, 36 * Q}, {75, 29, 104 * Q}};

  CHECK(q != 0, "the core exposes its transport queue");
  if (q == 0)
    return;
  weaver_clear(q);
  for (i = 1; i <= 3; i++)
    CHECK(weaver_append(q, 1u, (uint16_t)i) == WEAVER_OK,
          "the reset gate builds a three-track queue");
  CHECK(lk_queue_count(c) >= 2, "the accepted step has somewhere to go");

  gen = lk_motion_cursor_reset_generation(c);
  for (i = 0; i < 4; i++) {
    int32_t expected = 0;
    int before = lk_motion_value(c, 0);
    CHECK(lk_motion_to(c, 0, 40 * Q, 8, NT_MOTION_LINEAR) == 0,
          "arm a mid-flight ramp before command %d", i);
    lk_tick(c, 0, 0);
    lk_tick(c, 0, 0);
    CHECK(lk_motion_value(c, 0) > before || before == 0,
          "command %d interrupts a moving ramp", i);
    if (i < 2) {
      track = lk_queue_track(c);
      CHECK(lk_pb_step(c, i == 0 ? 1 : -1) == 0,
            "accepted NEXT/PREV %d moved the entry", i);
      CHECK(lk_queue_track(c) != track || lk_queue_release(c) != 0,
            "the entry actually changed on step %d", i);
      CHECK(lk_media_duration(c) == -1 && lk_media_position(c) == 0,
            "step %d retracked the timeline", i);
    } else {
      int k = i - 2;
      lk_media_set(c, 100, 0);
      lk_seek_set(c, seeks[k].seek);
      expected = seeks[k].target_q16;
      CHECK(lk_media_position(c) == seeks[k].pos,
            "seek %d moved the tab to %d s, not %d", i, seeks[k].pos,
            lk_media_position(c));
    }
    CHECK(lk_motion_cursor_reset_generation(c) == (uint16_t)(gen + 1u),
          "command %d bumped the generation once", i);
    gen = lk_motion_cursor_reset_generation(c);
    CHECK(lk_motion_view(c, 0, &view) == 0 && view.value_q16 == expected &&
              view.from_q16 == expected && view.to_q16 == expected &&
              view.duration_ticks == 0u && view.velocity_q16 == 0 &&
              view.kind == (uint8_t)LK_MOTION_KIND_NONE && view.active == 0u,
          "command %d wrote target %d directly, no curve", i, (int)expected);
    CHECK((lk_motion_active_mask(c) & 1u) == 0u,
          "command %d left the slot idle", i);
    lane = lk_state_mem(c) + lk_state_core_len(c);
    CHECK(generation_records(lane, gen) >= 1,
          "the state lane publishes the generation in its record");
    CHECK(reset_pair_records(lane, gen, expected) >= 1,
          "the command frame pairs generation and target in each record");
    CHECK(field_i(lane, GFX_OP_MOTION_STATE_ID_MOTION_CURSOR_RESET_TARGET_Q16,
                  0) == expected,
          "the command frame's motion record publishes target %d", (int)expected);
    lk_tick(c, 0, 0);
    CHECK(lk_motion_value(c, 0) == expected && (lk_motion_active_mask(c) & 1u) == 0u,
          "command %d holds the target on later ticks", i);
    lane = lk_state_mem(c) + lk_state_core_len(c);
    CHECK(reset_pair_records(lane, gen, expected) >= 1,
          "command %d keeps the pair readable in the pseudo-record", i);
  }

  CHECK(lk_motion_to(c, 0, 20 * Q, 8, NT_MOTION_LINEAR) == 0,
        "arm a ramp the refusals must not clear");
  lk_tick(c, 0, 0);
  gen = lk_motion_cursor_reset_generation(c);
  weaver_clear(q);
  CHECK(lk_pb_step(c, 1) == -1, "NEXT on an empty crate is refused");
  CHECK(lk_motion_cursor_reset_generation(c) == gen,
        "a refused step does not bump the generation");
  lk_seek_set(c, -1);
  lk_seek_set(c, 256);
  lk_pb_toggle(c);
  CHECK(lk_motion_cursor_reset_generation(c) == gen,
        "an out-of-range seek and a SELECT-style toggle bump nothing");
  lk_pb_retrack(c); /* UNKNOWN duration: no target to derive */
  lk_seek_set(c, 50);
  CHECK(lk_motion_cursor_reset_generation(c) == gen,
        "an unknown-duration seek is inert");
  CHECK(lk_motion_value(c, 0) > 0,
        "the refused commands left the accepted ramp intact");
  /* The next case starts from an unambiguous zero, as its comment says. */
  CHECK(lk_motion_cursor_reset(c) == 0, "clear the ramp for the retarget case");
  lk_tick(c, 0, 0);
  printf("core transport: 2 zero steps + 2 seeked jumps, generation %u, "
         "refusals inert\n", (unsigned)gen);
}

/* The 60-tick progress tween PLAYING commissions from one sampled position.
 * A retarget is a CURVE command: it keeps the live value, zeroes velocity at
 * the command, and reports the NEW per-tick delta once the registry ticks.
 * The spring's velocity-preserving retarget is a different case, below. */
static void gate_linear_retarget_60(lk_core *c) {
  lk_motion_slot_view view;
  int32_t before;
  int32_t delta;
  int i;

  /* The named reset case left slot 0 cleared at zero, so this fresh ramp
   * starts from an unambiguous origin. */
  CHECK(lk_motion_value(c, 0) == 0, "the slot starts at zero");
  CHECK(lk_motion_to(c, 0, 60 * Q, 60, NT_MOTION_LINEAR) == 0,
        "start a 60-tick LINEAR tween");
  for (i = 0; i < 60; i++)
    lk_tick(c, 0, 0);
  before = lk_motion_value(c, 0);
  CHECK(before == 60 * Q, "sixty LINEAR ticks land exactly on the endpoint (%d)",
        (int)before);

  CHECK(lk_motion_to(c, 0, 90 * Q, 60, NT_MOTION_LINEAR) == 0,
        "retarget the LINEAR tween");
  CHECK(lk_motion_view(c, 0, &view) == 0, "the 60-tick retarget reads back");
  CHECK(view.from_q16 == before && view.value_q16 == before,
        "a LINEAR retarget starts from the previous Q16 value, no snap");
  CHECK(view.velocity_q16 == 0 && lk_motion_velocity(c, 0) == 0,
        "a curve command reports zero velocity");

  lk_tick(c, 0, 0);
  delta = lk_motion_value(c, 0) - before;
  /* The sampler truncates elapsed<<16 / 60 to 1092 BEFORE it scales the
   * 30-Q16-degree delta, so the first tick advances 30*1092, not 30Q/60. */
  CHECK(delta > 0 && delta == 30 * (Q / 60),
        "the new per-tick delta follows the new target (%d)", (int)delta);
  CHECK(lk_motion_velocity(c, 0) == delta,
        "velocity reports that new delta after ticking");
  for (i = 0; i < 59; i++)
    lk_tick(c, 0, 0);
  CHECK(lk_motion_value(c, 0) == 90 * Q && lk_motion_velocity(c, 0) == 0,
        "60 ticks land exactly on the retargeted endpoint");
  printf("60-tick linear: previous value, zero command velocity, new delta\n");
}

static void gate_spring_retarget(lk_core *c) {
  lk_motion_slot_view view;
  int32_t value;
  int32_t velocity;
  int i;

  CHECK(lk_motion_spring(c, 1, 8 * Q, 24, 0) == 0, "start a spring");
  CHECK(lk_motion_view(c, 1, &view) == 0, "spring slot reads back");
  CHECK(view.kind == LK_MOTION_KIND_SPRING && view.branch == NT_SPRING_CRITICAL,
        "bounce 0 is critical damping");
  lk_tick(c, 0, 0);
  lk_tick(c, 0, 0);
  value = lk_motion_value(c, 1);
  velocity = lk_motion_velocity(c, 1);
  CHECK(value > 0 && velocity > 0, "an analytical spring has value and momentum");

  CHECK(lk_motion_spring(c, 1, 0, 24, 0) == 0, "retarget the spring");
  CHECK(lk_motion_view(c, 1, &view) == 0, "the new spring reads back");
  CHECK(view.from_q16 == value && view.value_q16 == value,
        "a spring retarget starts from the CURRENT value");
  CHECK(view.velocity_q16 == velocity,
        "a spring retarget keeps the CURRENT velocity (%d vs %d)",
        (int)view.velocity_q16, (int)velocity);
  for (i = 0; i < 30; i++)
    lk_tick(c, 0, 0);
  CHECK(lk_motion_value(c, 1) == 0 && lk_motion_velocity(c, 1) == 0,
        "the retargeted spring lands exactly on the new target");
  printf("spring: analytical value/velocity retarget from both\n");
}

static void gate_cancel_and_mask(lk_core *c) {
  uint8_t mask;
  int32_t held;

  lk_motion_to(c, 0, Q, 4, NT_MOTION_SMOOTH);
  lk_motion_spring(c, 1, Q, 12, 32768);
  mask = lk_motion_active_mask(c);
  CHECK(mask == 3u, "both slots active (mask %u)", (unsigned)mask);
  held = lk_motion_value(c, 0);

  CHECK(lk_motion_cancel(c, 0) == 0, "cancel a curve");
  CHECK(lk_motion_active_mask(c) == 2u, "only the spring remains active");
  CHECK(lk_motion_value(c, 0) == held, "cancel stops without rewinding the value");
  CHECK(lk_motion_velocity(c, 0) == 0, "a cancelled slot has no velocity");
  CHECK(lk_motion_cancel(c, 1) == 0, "cancel a spring");
  CHECK(lk_motion_active_mask(c) == 0u, "no slot is active");
  CHECK(lk_motion_cancel(c, 2) != 0, "a slot outside the bound is refused");
  printf("cancel: mask 3 -> 2 -> 0, value held\n");
}

/* A short track maps many seek steps onto ONE whole second. An in-range seek
 * that leaves the measured position unchanged is not a transport jump: it must
 * not bump the generation, publish a target or disturb the idle slot. */
static void gate_no_delta_seek(lk_core *c) {
  const uint8_t *lane;
  uint16_t gen;
  int32_t target = 42 * Q;
  int before, after;

  CHECK(lk_motion_cursor_jump(c, target) == 0,
        "publish a known target for the no-delta case");
  lk_tick(c, 0, 0);
  gen = lk_motion_cursor_reset_generation(c);
  lane = lk_state_mem(c) + lk_state_core_len(c);
  CHECK(field_i(lane, GFX_OP_MOTION_STATE_ID_MOTION_CURSOR_RESET_TARGET_Q16,
                0) == target,
        "the seeded target is readable before the no-op seek");

  lk_media_set(c, 1, 0);
  before = lk_media_position(c);
  lk_seek_set(c, 1);
  after = lk_media_position(c);
  CHECK(lk_seek(c) == 1 && before == 0 && after == 0,
        "seek 1 was accepted but the short track stayed at 0 s");
  CHECK(lk_motion_cursor_reset_generation(c) == gen,
        "a no-delta seek does not bump the generation");
  CHECK(lk_motion_cursor_reset_target(c) == target &&
            lk_motion_value(c, 0) == target &&
            (lk_motion_active_mask(c) & 1u) == 0u,
        "a no-delta seek leaves the idle slot on the old target");
  lane = lk_state_mem(c) + lk_state_core_len(c);
  CHECK(field_i(lane, GFX_OP_MOTION_STATE_ID_MOTION_CURSOR_RESET_TARGET_Q16,
                0) == target,
        "a no-delta seek publishes no new target");
  CHECK(generation_records(lane, gen) >= 1,
        "the unchanged generation is what the lane reports");
  printf("no-delta seek: seek %d, pos %d -> %d, generation %u unchanged\n",
         lk_seek(c), before, after, (unsigned)gen);
}

static void gate_state_lane_layout(lk_core *c) {
  const uint8_t *lane = lk_state_mem(c);
  size_t core_len = lk_state_core_len(c);
  size_t motion_len = lk_state_motion_len(c);
  uint8_t width = 0;
  size_t end = 0;
  int i;
  static const struct {
    uint8_t id;
    uint8_t width;
  } ids[] = {
      {GFX_OP_MOTION_STATE_ID_MOTION_SLOT, 1u},
      {GFX_OP_MOTION_STATE_ID_MOTION_CURVE, 1u},
      {GFX_OP_MOTION_STATE_ID_MOTION_ACTIVE_MASK, 1u},
      {GFX_OP_MOTION_STATE_ID_MOTION_ELAPSED_TICKS, 2u},
      {GFX_OP_MOTION_STATE_ID_MOTION_DURATION_TICKS, 2u},
      {GFX_OP_MOTION_STATE_ID_MOTION_FROM_Q16, 4u},
      {GFX_OP_MOTION_STATE_ID_MOTION_TO_Q16, 4u},
      {GFX_OP_MOTION_STATE_ID_MOTION_VALUE_Q16, 4u},
      {GFX_OP_MOTION_STATE_ID_MOTION_VELOCITY_Q16, 4u},
      {GFX_OP_MOTION_STATE_ID_MOTION_BOUNCE_Q16, 4u},
      {GFX_OP_MOTION_STATE_ID_MOTION_BRANCH, 1u},
      {GFX_OP_MOTION_STATE_ID_TRANSITION_ACTIVE, 1u},
      {GFX_OP_MOTION_STATE_ID_TRANSITION_KIND, 1u},
      {GFX_OP_MOTION_STATE_ID_TRANSITION_FROM, 1u},
      {GFX_OP_MOTION_STATE_ID_TRANSITION_TO, 1u},
      {GFX_OP_MOTION_STATE_ID_TRANSITION_PROG_Q16, 4u},
      {GFX_OP_MOTION_STATE_ID_MOTION_CURSOR_RESET_GENERATION, 2u},
      {GFX_OP_MOTION_STATE_ID_MOTION_CURSOR_RESET_TARGET_Q16, 4u}};

  /* The previous case cancelled after its last tick: rebuild the lane from
   * the idle registry before reading state, as a shell always does. */
  lk_tick(c, 0, 0);
  lane = lk_state_mem(c);
  core_len = lk_state_core_len(c);
  motion_len = lk_state_motion_len(c);
  CHECK(core_len != 0u && motion_len != 0u, "both lanes are present");
  CHECK(lane[0] == (uint8_t)LK_STATE_CORE_LANE, "core lane opens the channel");
  CHECK(lane[core_len] == (uint8_t)LK_STATE_MOTION_LANE,
        "motion follows core while the shell lane is absent");
  CHECK(gfx_record_span(lane + 2, (size_t)lane[1], &end) == GFX_RECORD_OK &&
            end == (size_t)lane[1],
        "an old reader still walks the core lane exactly");
  CHECK(gfx_record_span(lane + core_len + 2, (size_t)lane[core_len + 1], &end) ==
            GFX_RECORD_OK &&
        end == (size_t)lane[core_len + 1],
        "the motion lane is one well-formed multi-record walk");
  for (i = 0; i < (int)(sizeof(ids) / sizeof(ids[0])); i++) {
    field_u(lane + core_len, ids[i].id, &width);
    CHECK(width == ids[i].width, "motion id %u is %u wire byte(s), not %u",
          (unsigned)ids[i].id, (unsigned)ids[i].width, (unsigned)width);
  }
  CHECK(field_u(lane + core_len, GFX_OP_MOTION_STATE_ID_MOTION_ACTIVE_MASK, 0) ==
            (uint32_t)lk_motion_active_mask(c),
        "the active mask is the registry's");
  CHECK(field_i(lane + core_len, GFX_OP_MOTION_STATE_ID_TRANSITION_PROG_Q16, 0) ==
            (int32_t)c->tr.prog_q16,
        "transition_prog_q16 is the core's honest progress");
  CHECK(field_u(lane + core_len, GFX_OP_MOTION_STATE_ID_TRANSITION_KIND, 0) ==
            (uint32_t)c->tr.kind,
        "transition_kind is the core's");

  lk_motion_to(c, 0, 2 * Q, 4, NT_MOTION_LINEAR);
  lk_motion_spring(c, 1, 2 * Q, 12, 0);
  lk_tick(c, 0, 0);
  lane = lk_state_mem(c);
  CHECK(count_id(lane + lk_state_core_len(c),
                 GFX_OP_MOTION_STATE_ID_MOTION_SLOT) == 3,
        "two active slots plus the transition pseudo-slot make three records");
  CHECK(generation_records(lane + lk_state_core_len(c),
                           lk_motion_cursor_reset_generation(c)) == 3,
        "all three records carry the core's generation");
  CHECK(field_u(lane + lk_state_core_len(c),
                GFX_OP_MOTION_STATE_ID_MOTION_SLOT, 0) == 0u,
        "the first record belongs to slot 0");
  printf("state lane: opcode 0xCF after core, 18 ids, 3 records, honest progress\n");
}

static void gate_host_append_preserves_motion(lk_core *c) {
  uint8_t saved[LK_STATE_ARENA_BYTES];
  uint8_t rec[64];
  gfx_record_writer w;
  const uint8_t *lane = lk_state_mem(c);
  size_t core_len = lk_state_core_len(c);
  size_t motion_len = lk_state_motion_len(c);
  size_t host_len;
  int rc;
  size_t i;

  memcpy(saved, lane + core_len, motion_len);
  CHECK(lk_state_host_len(c) == 0u, "no shell lane before the append");
  CHECK(lk_state_len(c) == core_len + motion_len, "state_len sums core and motion");

  rc = gfx_record_begin_state_host(&w, rec, sizeof(rec));
  CHECK(rc == GFX_RECORD_OK, "begin state_host");
  rc = gfx_record_put_u32(&w, GFX_OP_STATE_HOST_ID_FG, 0xFF102030u);
  rc |= gfx_record_put_u32(&w, GFX_OP_STATE_HOST_ID_COVER, 7u);
  CHECK(rc == GFX_RECORD_OK, "the shell record builds");
  rc = lk_state_host_append(c, rec, gfx_record_len(&w));
  CHECK(rc == LK_STATE_OK, "the shell append is accepted (%d)", rc);
  host_len = lk_state_host_len(c);
  CHECK(host_len == 2u + gfx_record_len(&w), "the host lane lands between them");
  CHECK(lk_state_motion_len(c) == motion_len, "motion length survives the append");
  CHECK(lk_state_len(c) == core_len + host_len + motion_len,
        "state_len sums all three present lanes");
  lane = lk_state_mem(c);
  CHECK(lane[core_len] == (uint8_t)LK_STATE_HOST_LANE, "host follows core");
  CHECK(lane[core_len + host_len] == (uint8_t)LK_STATE_MOTION_LANE,
        "motion follows host");
  for (i = 0; i < motion_len; i++)
    CHECK(lane[core_len + host_len + i] == saved[i],
          "motion byte %u is preserved by the shell append", (unsigned)i);

  lk_tick(c, 0, 0);
  CHECK(lk_state_host_len(c) == 0u, "the next tick takes the shell lane away");
  CHECK(lk_state_motion_len(c) != 0u, "and rebuilds the motion lane");
  printf("host append: core | host | motion, all bytes preserved\n");
}

int main(void) {
  lk_core *c = fresh(g_arena, sizeof(g_arena), 0);

  CHECK(c != 0, "arena init");
  if (c == 0)
    return 1;
  case_name("curve registry");
  gate_curve_registry(c);
  case_name("instant zero jump");
  gate_instant_zero_reset(c);
  case_name("core transport generation");
  gate_transport_generation(c);
  case_name("60-tick linear retarget");
  gate_linear_retarget_60(c);
  case_name("analytical spring");
  gate_spring_retarget(c);
  case_name("cancel and mask");
  gate_cancel_and_mask(c);
  case_name("no-delta seek");
  gate_no_delta_seek(c);
  case_name("third state lane");
  gate_state_lane_layout(c);
  case_name("host append");
  gate_host_append_preserves_motion(c);

  if (lk_test_failures == 0) {
    printf("motion gate: OK — core-owned registry, instant zero jump, "
           "60-tick LINEAR and velocity-preserving spring retargets, cancel, "
           "and three state lanes\n");
    return 0;
  }
  printf("motion gate: %d failure(s)\n", lk_test_failures);
  return 1;
}
