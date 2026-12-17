#pragma once

/*
 * nt_ring.h — 4-channel Azoteq fang-ring angle decode.
 *
 * Channel model measured from PCB_WHEEL_PATTERN_2: each fang reads
 * full-scale across its head quadrant and tapers linearly along the tail
 * (nt_ring_channel). The estimate is the circular centroid of the four
 * head-centre vectors weighted by channel level — the same two-line idea
 * as the /kin-ring lab decode readout.
 */

float nt_ring_channel(float notch_deg, float theta_deg, float sweep_deg);

/*
 * ch[0..3] channel levels, rot_deg ring rotation. Writes the estimated
 * touch angle (degrees, 0..360) to *out_deg when total level is sane;
 * returns the level sum (0 and *out_deg untouched when no touch).
 */
float nt_ring_estimate(const float ch[4], float rot_deg, float *out_deg);
