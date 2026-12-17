#pragma once

/*
 * nt_polar.h — polar menu model: detent loop + damped settle.
 *
 * The home menu (play / library / nowplay, …) rides an arc of a large
 * off-screen circle. Grid rotation lives in ONE item-set window
 * (count × spacing); the pattern repeats every cycle, so wrapping is an
 * invisible jump — the menu loops without ever spinning a full turn.
 *
 * One mechanism: the host advances the rendered angle toward a live target
 * every frame (framerate-independent lerp). Fingering tracks tight; on
 * release the same damp glides into the parked slot — no modes, no
 * magnets, no debounce cliff. Timing stays host-side; this header owns
 * the model. Angles are float degrees. No heap.
 */

typedef struct {
	int count; /* item count (3 on the home menu) */
	float spacing_deg; /* grid spacing (12 on the web rig) */
	float phi_cmd; /* finger/command angle, wrapped to one window */
	float phi; /* rendered angle, damped toward target */
	int sel; /* selected item id, 0..count-1 */
	/* Web-rig tuning (see docs/NAUTILUS_ARCHITECTURE.md): */
	float gain_wheel; /* deg per scroll px (0.04) */
	float gain_drag; /* deg per drag px (0.06) */
	float stiff; /* damp stiffness per second (22) */
	float settle_deg; /* snap-exact threshold (0.1) */
} nt_polar_t;

void nt_polar_init(nt_polar_t *m, int count, float spacing_deg);

/* One full item set, in degrees. */
float nt_polar_cycle(const nt_polar_t *m);

/* Wrap any angle into one cycle window centred on 0. */
float nt_polar_wrap_cycle(const nt_polar_t *m, float phi);

/* Copy index (…, -1, 0, 1, …) → item id 0..count-1. */
int nt_polar_copy_id(const nt_polar_t *m, int copy);

/*
 * Nearest virtual copy to the reading slot. Searches copies -2..count+2,
 * which covers the window plus pop-in margin on both sides.
 */
int nt_polar_nearest(const nt_polar_t *m, float phi_deg);

/* Screen angle of a copy: grid anchor + copy offset + rotation. */
float nt_polar_screen(const nt_polar_t *m, int copy, float phi_deg, float base_deg);

/* Push a finger delta (already gain-scaled): wrap command, reselect. */
void nt_polar_push(nt_polar_t *m, float delta_deg);

/* Finger target branched near the rendered angle (no seam jump). */
float nt_polar_track_target(const nt_polar_t *m);

/* Parked-slot target (nearest copy) branched near the rendered angle. */
float nt_polar_park_target(const nt_polar_t *m);

/*
 * Damp one step toward target over dt_ms (clamped to [0,50]); returns 1
 * when settled (phi snapped exact), else 0.
 */
int nt_polar_step(nt_polar_t *m, float target, float dt_ms);
