// leafos determinism gate (visual goldens suspended).
//
// Builds the leafos repo root (this repo IS the core) with cmake + clang
// and runs the native runner twice: UI layers are stubbed for the UX
// redesign (every frame is the backdrop wash), so there are no committed
// hashes to compare anymore. What this gate proves instead: the runner
// emits all 14 scenes (10 core + 4 polar), two consecutive runs are
// byte-identical (D5), the transfer identity holds per scene, and the
// runner reports OK with no CHECK FAILED lines. Visual goldens return with
// the hand-programmed UI.
//
// Local vs CI (LEAFOS §8 F16 — the "claimed but never runs" bug class):
//   * toolchain missing + CI=true  => FAIL (Actions always sets CI=true, so the
//     C gate can never silently skip in CI);
//   * toolchain missing + local    => skip with an explanatory message.
import assert from 'node:assert/strict';
import test from 'node:test';
import { execFileSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { readFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import { join } from 'node:path';
// The history fixture's CONTENT KEY (spec + generator + core + pack -> a stamp):
// a stamp hit means the 13 s generator is not re-run. See the file's header.
import { contentStamp, ensureHistoryFixture, historyInputs } from './history_fixture.mjs';

const root = fileURLToPath(new URL('..', import.meta.url));
const srcDir = root;
const buildDir = join(root, 'build');
const runnerBin = join(buildDir, 'leafos-core-tests');
// The published module: dist/leafos-core.wasm, the bytes the consumer pins.
const wasmArtifact = join(root, 'dist', 'leafos-core.wasm');

// ── THE DESIGN-GOLDENS SWITCH (LEAFOS_DESIGN_GOLDENS) ─────────────────────
// A DESIGN golden pins PIXELS of the shipped composition: the four text-bound
// frames below and the committed history fixture image. Those are the pins
// that churn while the UI is being redesigned, so they — and only they — may be
// excused, and RE-BASELINING one is a deliberate act in the commit that
// changes the design. OPT-IN: unset, empty or anything outside 1,true,yes,on
// leaves every pin exactly as enforced as before. The tokens are the same ones
// tests/test_frame_golden.c reads (its C half) and docs/SCREEN.md states the
// convention once, for both halves and for scripts/gate.sh.
//
// USE THE RUNNER'S OWN SKIP PRIMITIVE. node --test's is the `skip` option (or
// t.skip()): it prints `﹣ <name>` and COUNT ITSELF in its summary
// (`ℹ skipped N`), which is the number scripts/gate.sh reads. A skip that is
// just a console.log inside a passing test is not counted by anything — that is
// exactly why the previous attempt was invisible.
//
// Which pins: the DESIGN tests below carry this switch — the 14 committed
// scene frames, the two bound PLAYING/PAUSED frames, the cd_hover/cd_spin
// scrub frames, and the committed history image's sha256. Everything else in
// this file — wasm parity, byte drift (TEXT_GOLDEN_HASH, RASTER_FRAME,
// RASTER_SHADOW_FRAME), the pin/op-surface records, pack and library-purity
// rows, and every property asserted NEXT TO a pin (textAnalyseDiff's band/hub
// rules, the notEqual "ink appears" checks, the scene properties) — is
// enforced in every mode.
const DESIGN_ENV = 'LEAFOS_DESIGN_GOLDENS';
const DESIGN_ON = ['1', 'true', 'yes', 'on'];
const designGoldensOn = DESIGN_ON.includes(String(process.env[DESIGN_ENV] ?? '').trim().toLowerCase());
const DESIGN_SKIP = designGoldensOn
	? `${DESIGN_ENV} is on: a design golden, re-baselined in the commit that changes the design`
	: false;

// ── THE ONE TABLE OF COMMITTED FRAMES (tests/scenes_expect.c) ─────────────
// This file used to keep its OWN copy of every 16-hex number it compares: the
// fourteen scene hashes, the text/raster byte-drift pins and the four Book-face
// frames. A second copy is a second definition that can drift from the C half,
// so the numbers now live in ONE row each — in tests/scenes_expect.c, next to
// the op stream that draws them and one line saying why — and this gate READS
// them. A row that cannot be found is a failure, never a skipped comparison.
//
// The parse is line-anchored ON PURPOSE: each row is one readable line, so the
// table stays diffable and this regex has nothing to be clever about.
const EXPECT_SRC = readFileSync(join(root, 'tests', 'scenes_expect.c'), 'utf8');

function parseExpectTable() {
	const rows = new Map();
	const scene =
		/^\s*SCE_(SCENE|POLAR)\(\s*(\w+),\s*(SCE_\w+),\s*(0x[0-9a-f]{16})ull,\s*(\d+),\s*(\d+),/gm;
	for (const m of EXPECT_SRC.matchAll(scene)) {
		rows.set(m[2], {
			name: m[2],
			group: m[1] === 'POLAR' ? 'polar' : 'core',
			kind: m[3],
			frame: m[4],
			gfx_ops: Number(m[5]),
			touched_pixels: Number(m[6])
		});
	}
	const pin = /^\s*SCE_PIN\(\s*(\w+),\s*"[^"]+",\s*(SCE_\w+),\s*(0x[0-9a-f]{16})ull,/gm;
	for (const m of EXPECT_SRC.matchAll(pin)) {
		if (rows.has(m[1])) throw new Error(`scenes_expect.c names '${m[1]}' twice`);
		rows.set(m[1], { name: m[1], group: 'pin', kind: m[2], frame: m[3], gfx_ops: -1, touched_pixels: -1 });
	}
	return rows;
}

const EXPECT = parseExpectTable();

// A row by name. tests/scenes_expect.h is the contract for the fields; the
// `kind` is what decides whether a design switch may excuse it (`SCE_DESIGN`)
// or never may (`SCE_CORRECT`) — the C half asks the same question of the same
// field (sce_row_skippable), so neither side can excuse the other's pin.
function expectRow(name) {
	const row = EXPECT.get(name);
	assert.ok(row, `tests/scenes_expect.c must carry the row '${name}'`);
	return row;
}
const expectFrame = (name) => expectRow(name).frame;

// node's own skip decision, per ROW: the design switch may excuse a test only
// when every row that test compares is SCE_DESIGN.
function designSkipFor(names) {
	if (!designGoldensOn) return false;
	return names.every((name) => expectRow(name).kind === 'SCE_DESIGN') ? DESIGN_SKIP : false;
}

const isCI = Boolean(process.env.CI);
// Panel transfer geometry — mirrors the V1 colour path
// (third_party/kin-engines/gyrfalcon/include/gyrfalcon_color.h): 240x240 RGB222,
// stride 240 B/line, full frame 57600 B. The native runner self-checks
// `panel_bytes == dirty_lines * stride` per scene (non-zero exit +
// `CHECK FAILED` on violation), so the gate below asserts the implied
// transfer size per scene AND that the runner's own check passed cleanly.
const SCENE_STRIDE = 240;
const SCENE_BYTES = SCENE_STRIDE * 240;
// Scene registry contract: the SAME order the rows have in
// tests/scenes_expect.c, where the op stream of each scene is (SCE_SCENE rows
// then SCE_POLAR rows). Names are asserted here; the numbers come from the
// rows. cd_hover / cd_spin arm op cd_disc (the CD face primitive); the other 8
// leave it parked.
const CORE_SCENES = [...EXPECT.values()].filter((r) => r.group === 'core').map((r) => r.name);
const POLAR_SCENES = [...EXPECT.values()].filter((r) => r.group === 'polar').map((r) => r.name);
// Every scene row, in table order: the set the design switch covers.
const SCENE_ROWS = [...CORE_SCENES, ...POLAR_SCENES];

// The 14 frames this tree prints with nothing bound. The HOME screens
// (boot/idle/rotate/tap/polar_enable) are the kestrel six-sector composition;
// BROWSE is the cursor grid, PLAYING the quadrant face, save_roundtrip the one
// backdrop hash plus the non-HOME chrome (back bar + BACK HIGH hint). The CD scenes switch the menu off (the face is the whole
// picture). A cover is additive: with nothing bound lk_draw performs no canvas
// operation, so no row below may move for a cover.
//
// RE-MEASURED 2026-10-31 (v0.9.0), together with tests/test_core.c and the wasm
// pin, for two deliberate frame changes: the backdrop is now a SOLID background
// token (no `lk_cpaint_gradient`), which moves every row including the BROWSE /
// backdrop and both CD scenes; and the selected sector / bezel tick are the
// device ACCENT token instead of the fixed #FF5E00, which moves the HOME and
// polar rows. v0.12.0 (2026-11-01) moved the five pie frames again: the
// unselected sectors paint the BASE token instead of alternating two tints of
// SELECTION over BASE (RADIAL_OS §10 — a tint is a fourth colour). v0.13.0 moves BROWSE/PLAYING/CD
// for the 12 o'clock back bar + BACK HIGH hint, then moves the three PLAYING frames again for the
// quadrant composition (BASE medallion, SELECTION dividers, TEXT glyphs over the CD ground;
// layers.c lk_playing_face). The medallion flip moves the three PLAYING frames again: at rest
// lk_cd_draw is not called (nowplay is the bare quadrant composition, no longer CD-dependent)
// and cd_hover/cd_spin hold the fast-forward quadrant so the plate is showing (3 px dividers,
// recentered glyphs, touched-quadrant accent, dead zone 38). The scrub-plate
// confinement moves the three PLAYING frames again: the plate is medallion-scale
// (LK_CD_SCRUB_R, never panel scale) and a quiet 2 px SELECTION rim at r 118..119
// edges every PLAYING frame, rest or scrub. The scene ids stay (`nowplay` and
// `to_library`) so the parity log is untouched. One medallion (52) moves every frame with a centre
// an eighth time: the hub is 52, the ring starts at 52, PLAYING's medallion +
// dividers + rim are 52 (exact rim, no spoke spill), and taps arm the touch
// scrim — save_roundtrip and polar_roundtrip do not move (menu off, no touches),
// which is the confinement check that the medallion lives in the centre only.
// SP_RAYS hero (88) moves every frame with a centre a ninth time: the medallion
// is 88 (ring inner radius, every screen's dead zone and the art circle), the
// ring is the approved sp_rays composition (dark slices r 91..116, 1.2 deg gaps,
// dim boundary spikes, tangential labels at r 103), PLAYING's dividers start at
// r 89.1 with recentered glyphs, and the back control is the bezel band
// [116,120] — save_roundtrip and polar_roundtrip do not move again, which is
// the confinement check that the hero lives in the centre composition only.
// KESTREL CUT (six sectors, BROWSE grid, no LIBRARY): HOME's ring is read from
// kestrel_sector_angles (not a leafos copy), the refused back-sector tap carries
// a visible refusal line (tap_toggle), and to_library lands on the BROWSE grid
// (52 px tiles, cursor accented). nowplay/save_roundtrip/cd_hover/cd_spin/
// polar_roundtrip do not move — the cut is confined to HOME + BROWSE.
// BARE APERTURE EDGE (the permanent 1 px rim outline at r 118 is gone; the
// ring is drawn only while the tap flash lives): the nine ring-band frames move
// — boot/idle_60/rotate_cw/rotate_seam/tap_toggle/polar_enable/polar_rotate/
// polar_settle through radial.c band_bezel, to_library through the same ring on
// its BROWSE band. Differencing HEAD against this tree puts every changed pixel
// in the annulus r 117.32..118.60 and none elsewhere. nowplay/save_roundtrip/
// cd_hover/cd_spin/polar_roundtrip do not move: PLAYING is the quadrant face
// (no ring band) and the backdrop never carried the outline.
// Copy these
// from the C runner's own SCENE/POLAR printout — never hand-compute a hash. Kept
// here as well as in tests/test_core.c so the regression guard survives a
// change to either runner.
//
// THE HASHES STAY, AND THEY STAY IN STEP. This change moved the instrument for
// the questions a hash answers badly (tests/test_frame_golden.c and
// tests/test_radial.c now assert rim / flush / aperture / bisector / flash /
// determinism as PROPERTIES); the fourteen full-frame pins below are the coarse
// drift guard and are UNCHANGED by it, so this mirror is unchanged with them.
// What the mirror gains is the same properties: the native runner prints one
// SCENEPROP/POLARPROP line per scene (tests/test_core.c scene_props_check) and
// the assertions in checkOutput read those lines, so the npm gate
// and the C gate now ask the same three questions of the same fourteen frames
// instead of one asking for a hash and the other for nothing. A gate that
// disagrees with its sibling is worse than no gate.
//
// RE-BASELINED 2026-11-10 WITH tests/test_core.c, for the phantom volume arc:
// the status band's context arc reads the page's declared `arc` instead of
// defaulting to `c->volume`, so to_library (BROWSE declares LK_ARC_NONE),
// nowplay (PLAYING declares LK_ARC_SEEK, seek 0) and cd_spin (PLAYING, the
// fast-forward seek) stop painting a volume arc they do not own. Measured
// against HEAD: 355 B / 350 B / 269 B differ, every byte in the annulus
// r 115.4..117.6 around (120,120) and 0 B elsewhere. cd_hover does NOT move
// (its seek arc was already on screen under LK_PARAM_TICKS), which is the
// confinement control. This mirror moves with the C runner's own printout,
// never by arithmetic.
//
// RE-BASELINED AGAIN 2026-11-10 FOR THE FULL-TURN STATUS RING, and this one
// moves every frame the ring's VALUE reaches: the band's context arc is now
// `LK_TURN * param / 255` (was `/(255 * 2)`), so HOME at volume 255 closes the
// ring (12 o'clock -> 12 o'clock, 359.99 deg, 24 of 24 clock buckets) where it
// used to stop at 6 o'clock (180.0 deg, 13), and at the default volume 128 it
// sweeps 180.71 deg where it swept 90.35. The battery arc moved UNDER the ring
// so the value is never notched by a status overlay (src/screens/layout.c).
// Measured on the wasm module: differing bytes for every changed scene are all
// in the annulus r 115..118 around (120,120) and 0 outside r 120. to_library
// (BROWSE declares LK_ARC_NONE) and nowplay (PLAYING, seek 0) DO NOT MOVE, which
// is the confinement control. New values are the runner's own printout:
//   boot/idle_60/polar_enable  0x97496fcf056b8eb7 -> 0x09afc07f16257c64
//   rotate_cw/polar_rotate/polar_settle 0x2b674a860d23bb2c -> 0xfa41419979d10d86
//   rotate_seam  0x222811d2ab317d6b -> 0xfb2ac7bc56f74065
//   tap_toggle   0xc10b519d36b959e9 -> 0xb7bf5ead70345cba
//   save_roundtrip 0x317559d085219ac3 -> 0x7b9769b579028be2
//   polar_roundtrip 0x823fd8040609e58c -> 0x925ecf3fb292370b
//   cd_hover     0x19bdddcc5621276d -> 0x05ed5d3178abdc66
//   cd_spin      0xb65d06a488ac65d5 -> 0x9932f3fe4db1bd16
//
// RE-BASELINED BEFORE THAT for the battery's quarter
// arc: the band's SECOND arc (battery, 12 o'clock counter-clockwise) was
// unconditional, so BROWSE — which declares arc = LK_ARC_NONE — still drew a
// 90.00-degree arc in its top-left, and with no LK_EV_POWER ever arriving (the
// browser's state) that was the hollow UNKNOWN placeholder. It is now gated on
// the same declaration (src/screens/layout.c, lk_screen_declares_arc), so the
// four arc=none screens paint no value arc. 0x4c05bfe8c69cab2a ->
// 0x3dfe76fbdbe0ea44; measured on the wasm module: 353 differing bytes, all in
// r 115..118 around (120,120), 0 outside r 120, and the thirteen other frames
// (HOME and PLAYING, which both declare an arc) are byte-identical.
//
// RE-BASELINED 2026-11-10, THIRTEEN OF FOURTEEN, for the REMOVAL of that
// placeholder — a design change, not confinement. layout.c no longer draws the
// hollow quarter-arc when a screen declares an arc and no battery sample
// exists; unknown now draws NOTHING. So every frame whose row declares an arc
// moves, and `to_library` is the one that does not (BROWSE declares
// LK_ARC_NONE, where the declaration branch was already drawing nothing):
// it stays 0x3dfe76fbdbe0ea44 and is the confinement control for this change.
// The other thirteen are the runner's own printout, and match the C table's
// SCE_SCENE / SCE_POLAR rows in tests/scenes_expect.c hash for hash — one
// number, two gates, no second copy for them to drift apart from.
// RE-BASELINED 2026-11-10 FOR THE HOME RING AS SKETCH OPS, in lockstep with
// tests/test_core.c (the same eight frames, hash for hash, from the runner's own
// printout). HOME draws its whole picture in ONE page draw() now — six filled
// wedges (a thick stroked arc each) and six stroked spokes through the sketch
// verbs — so the eight frames that show the ring move:
//   boot/idle_60/polar_enable   0x700c1ef800c435f5 -> 0x838a9e281d055802
//   rotate_cw/polar_rotate/polar_settle 0xb7d3b0aff2802cfa -> 0x3edef64b7f52f0de
//   rotate_seam 0x42a57ac465ff948c -> 0xca4e8e4990641595
//   tap_toggle  0x4479829a223b8f8d -> 0x109b75d47c2e8e58
// RE-BASELINED AGAIN 2026-11-10 FOR THE BOUNDARY GAP, in lockstep with
// tests/test_core.c (the same eight frames, hash for hash, from the runner's own
// printout). The wedges carried no inset, so the arc's far-endpoint spoke ran
// down every sector boundary in the sector's OWN ink instead of the 0.6-degree
// wash gap and dim spike docs/RADIAL_OS.md §10 defines. lk_home_ring now insets
// each span by LK_RADIAL_GAP_HALF_BAM at both ends; tests/test_home_band_parity.c
// diffs the old band painter against the new wedge path on the same model and is
// the row that holds the claim:
//   boot/idle_60/polar_enable   0x838a9e281d055802 -> 0x1cc201b9395554f7
//   rotate_cw/polar_rotate/polar_settle 0x3edef64b7f52f0de -> 0x72eae6312c3ed760
//   rotate_seam 0xca4e8e4990641595 -> 0x93b60e799f727b62
//   tap_toggle  0x109b75d47c2e8e58 -> 0x7fae15b52ac27137
// THE CONFINEMENT CONTROL IS THE OTHER SIX, AND THEY DID NOT MOVE (in either
// re-baseline): to_library 0x3dfe76fbdbe0ea44 (BROWSE), nowplay
// 0x5f628cdc960e2036, cd_hover 0x54e453611e3ed5e6, cd_spin
// 0x215d359e03119d9e (PLAYING), save_roundtrip 0x7a0f8e153144c31e and
// polar_roundtrip 0x08065edaaa294f20 (HOME, menu off — the sketch emits no op at
// all there). A screen without a `draw` row cannot reach the sketch, which is
// why they are byte-identical by construction and not by promise.
// THE NUMBERS ARE NOT HERE: this object is built from the rows, so the mirror
// is a VIEW of tests/scenes_expect.c rather than a copy of it. A scene that has
// no row is a hard failure (expectRow), not an `undefined` comparison.
const UNBOUND_FRAMES = Object.fromEntries(SCENE_ROWS.map((name) => [name, expectFrame(name)]));

function missingTool(name) {
	try {
		execFileSync(name, ['--version'], { stdio: 'ignore' });
		return false;
	} catch {
		return true;
	}
}

const toolchainMissing = missingTool('cmake') || missingTool('clang');

function build() {
	// LEAFOS_KIN_ENGINES_DIR is honoured here EXPLICITLY: CMakeLists.txt only
	// reads the environment on a FRESH configure, and this directory has a
	// cache. The sampler (c_blit_a8) needs the checkout the module was built
	// from, so the native build and the wasm build must be pointed at the same
	// kin-engines tree — the pin, or the working tree a developer names.
	const configure = ['-S', srcDir, '-B', buildDir, '-DCMAKE_BUILD_TYPE=Release', '-DCMAKE_EXPORT_COMPILE_COMMANDS=ON'];
	if (process.env.LEAFOS_KIN_ENGINES_DIR) {
		configure.push(`-DLEAFOS_KIN_ENGINES_DIR=${process.env.LEAFOS_KIN_ENGINES_DIR}`);
	}
	execFileSync('cmake', configure, { stdio: 'inherit' });
	execFileSync('cmake', ['--build', buildDir, '-j'], { stdio: 'inherit' });
}

function runRunner() {
	return execFileSync(runnerBin, { encoding: 'utf8' });
}

// The raster gate binary (tests/test_text_raster.c): the native half of
// text-raster-determinism, and the only place the pixel path prints its frame
// hash. Built by the same CMake root as the runner.
const rasterBin = join(buildDir, 'leafos-text-raster-tests');

function runRasterGate(name) {
	return execFileSync(rasterBin, ['--gate', name], { encoding: 'utf8' });
}

function parseScenes(out, prefix) {
	const scenes = {};
	for (const line of out.split('\n')) {
		const m = line.match(
			new RegExp(`^${prefix} (\\S+) frame=(0x[0-9a-f]+) dirty_lines=(\\d+) gfx_ops=(\\d+) touched_pixels=(\\d+)$`)
		);
		if (!m) continue;
		scenes[m[1]] = {
			frame: m[2],
			dirty_lines: Number(m[3]),
			gfx_ops: Number(m[4]),
			touched_pixels: Number(m[5])
		};
	}
	return scenes;
}

function parseProps(out) {
	// `<KIND>PROP <name> screen=<n> menu=<n> ground=<b> share=<a>/<t> lit=<n>
	//  max_r2=<n> edge_buckets=<n> rim_lit=<n> rim_buckets=<n>/<n> outside=<n>`
	// — tests/test_core.c scene_props_check. The kind prefix keeps this line
	// from ever matching parseScenes' `^SCENE <name> frame=` shape.
	const props = {};
	for (const line of out.split('\n')) {
		const m = line.match(
			/^(?:SCENE|POLAR)PROP (\S+) screen=(\d+) menu=(\d+) arc=(\d+) ground=(\d+) share=(\d+)\/(\d+) lit=(\d+) max_r2=(\d+) edge_buckets=(\d+) rim_lit=(\d+) rim_buckets=(\d+)\/(\d+) outside=(\d+)$/
		);
		if (!m) continue;
		props[m[1]] = {
			screen: Number(m[2]),
			menu: Number(m[3]),
			arc: Number(m[4]),
			ground: Number(m[5]),
			ground_px: Number(m[6]),
			aperture_px: Number(m[7]),
			lit: Number(m[8]),
			max_r2: Number(m[9]),
			edge_buckets: Number(m[10]),
			rim_lit: Number(m[11]),
			rim_buckets: Number(m[12]),
			buckets: Number(m[13]),
			outside: Number(m[14])
		};
	}
	return props;
}

// The frame properties (each is stated once in tests/test_frame_golden.c and
// re-stated in tests/test_core.c's scene_props_check):
//   APERTURE  no byte outside the r 120 disc is nonzero;
//   FLUSH     (i) the outermost lit pixel reaches the item ring's outer radius
//                 (116) on every scene — the composition uses the panel's edge;
//             (ii) with the ring ON SCREEN (HOME, menu on) the item band's own
//                 outer two pixels (r 114..116) are lit in EVERY clock bucket:
//                 the ring reaches the bezel all the way round instead of
//                 stopping short. A menu-off HOME draws no ring, so its outer
//                 edge is the status band's arcs — the documented off state,
//                 which is why (ii) is gated on `menu`;
//   RIM       the bezel annulus carries no printed CIRCLE at a MID-RANGE
//             parameter — at most three quarters of the turn plus a bucket at
//             each end (20 of 24) — except on PLAYING, which owns the documented
//             panel silhouette (all 24 buckets), and except when the page's
//             DECLARED parameter is saturated (volume/seek 255), where the
//             status ring is a gauge over the whole turn and MUST close: the
//             annulus is then required to hold all 24 buckets. The old wording
//             ("no printed CIRCLE") derived its ceiling from the arcs' own
//             half-turn span, so it could not see a ring that stopped at half a
//             turn; the saturated arm is the assertion that catches that, and it
//             is an equality, not a ceiling.
const LK_SCREEN_HOME = 0; // leafos_core.h lk_screen: HOME 0, BROWSE 1, PLAYING 2
const LK_SCREEN_PLAYING = 2;
const RING_OUT_R = 116; // leafos_styles.h LEAFOS_STYLE_SLICE_BAND_OUT
const RIM_BUCKETS = 24; // 15-degree clock buckets, 0 = 12 o'clock
const RIM_MAX_BUCKETS = 20;
// The declared-parameter value at which the status ring closes (leafos_core.h:
// volume 0..255 and LK_SEEK_MAX 255, so 255 is the top of both ranges).
const ARC_SATURATED = 255;
const GROUND_MIN_PCT = 40;

function checkOutput(out) {
	const scenes = parseScenes(out, 'SCENE');
	const polar = parseScenes(out, 'POLAR');
	assert.deepEqual(Object.keys(scenes), CORE_SCENES, 'runner must emit all 10 core scenes in order');
	assert.deepEqual(Object.keys(polar), POLAR_SCENES, 'runner must emit all 4 polar scenes in order');
	for (const [name, entry] of [...Object.entries(scenes), ...Object.entries(polar)]) {
		const panel_bytes = entry.dirty_lines * SCENE_STRIDE;
		assert.ok(
			panel_bytes >= 0 && panel_bytes <= SCENE_BYTES,
			`${name}: panel_bytes ${panel_bytes} must fit [0, ${SCENE_BYTES}]`
		);
		// UNBOUND = UNCHANGED (P1.2) is the DESIGN pin and lives in its own test
		// below (`the 14 committed frames are pinned`), so the switch can excuse
		// it THROUGH node's own skip primitive and node's summary can count it.
		// Everything in this function — the scene list/order, panel_bytes, and
		// the properties after this loop — is enforced in every mode.
	}
	assert.match(out, /^OK 10 cscenes$/m, 'runner must report OK for all 10 scenes');
	assert.doesNotMatch(out, /CHECK FAILED|FAILURES/, 'runner self-checks must pass');

	// THE SAME PROPERTIES THE C GATE ASSERTS, on the same fourteen frames.
	const props = parseProps(out);
	const names = [...CORE_SCENES, ...POLAR_SCENES];
	assert.deepEqual(
		Object.keys(props).sort(),
		[...names].sort(),
		'every scene must print its frame properties (SCENEPROP/POLARPROP)'
	);
	for (const name of names) {
		const p = props[name];
		assert.equal(p.outside, 0, `${name}: nothing is painted outside the 240 px aperture`);
		assert.ok(
			p.ground_px * 100 >= p.aperture_px * GROUND_MIN_PCT,
			`${name}: the frame has a ground covering >= ${GROUND_MIN_PCT}% of the aperture, so ink is measurable against it`
		);
		assert.ok(
			p.max_r2 >= RING_OUT_R * RING_OUT_R,
			`${name}: the composition is flush at the display edge (outermost lit pixel must reach r ${RING_OUT_R})`
		);
		if (p.screen === LK_SCREEN_HOME && p.menu !== 0) {
			assert.equal(
				p.edge_buckets,
				RIM_BUCKETS,
				`${name}: the item ring is flush at the display edge — its outer two pixels are lit in every clock bucket`
			);
		}
		if (p.screen === LK_SCREEN_PLAYING) {
			assert.equal(
				p.rim_buckets,
				RIM_BUCKETS,
				`${name}: PLAYING carries its panel silhouette — the bezel annulus is a full circle`
			);
		} else if (p.arc >= ARC_SATURATED) {
			assert.equal(
				p.rim_buckets,
				RIM_BUCKETS,
				`${name}: a saturated parameter CLOSES the status ring — the bezel annulus is a full circle at arc ${p.arc} (got ${p.rim_buckets}/${RIM_BUCKETS})`
			);
		} else {
			assert.ok(
				p.rim_buckets <= RIM_MAX_BUCKETS,
				`${name}: the aperture edge is bare while the parameter is mid-range — no printed circle in the bezel annulus (got ${p.rim_buckets}/${RIM_BUCKETS})`
			);
		}
	}
	return { scenes, polar, props };
}

if (toolchainMissing) {
	const reason = 'cmake + clang are required to build the leafos core (this repo root)';
	if (isCI) {
		test('leafos determinism (CI requires the C toolchain)', () => {
			assert.fail(`${reason} — under CI=true this gate must fail, never skip (LEAFOS §8 F16)`);
		});
	} else {
		test(`leafos determinism (skipped: ${reason})`, { skip: reason }, () => {});
	}
} else {
	test('leafos native runner emits all scenes with a clean self-check', () => {
		build();
		checkOutput(runRunner());
	});

	test('leafos runner is deterministic across two consecutive runs (D5)', () => {
		build();
		const first = runRunner();
		const second = runRunner();
		assert.equal(second, first, 'two runs must be byte-identical (LEAFOS §3 D5)');
		checkOutput(first);
	});

	// THE 14 COMMITTED SCENE FRAMES — a DESIGN golden, so it is its OWN test: a
	// skip inside a passing test is invisible to node --test's count, and the
	// count is what scripts/gate.sh reads. The same 14 hashes (and now the same
	// gfx_ops / touched_pixels) are the SCE_SCENE / SCE_POLAR rows in
	// tests/scenes_expect.c, which the native golden-frames-core row also reads;
	// the switch excuses both halves at once, and `designSkipFor` asks the
	// ROWS' kind rather than a file's opinion (scenes_expect.h).
	test('native runner scenes: the 14 committed frames are pinned', { skip: designSkipFor(SCENE_ROWS) }, () => {
		build();
		const out = runRunner();
		const scenes = parseScenes(out, 'SCENE');
		const polar = parseScenes(out, 'POLAR');
		// no cover is bound in any committed scene, so each frame must still be
		// the byte-exact frame it was (cover art is additive) — AND its work
		// numbers, which the runner prints and nobody used to pin.
		for (const [name, entry] of [...Object.entries(scenes), ...Object.entries(polar)]) {
			const row = expectRow(name);
			assert.equal(
				entry.frame,
				row.frame,
				`${name}: an unbound core must draw exactly the committed frame (scenes_expect.c row '${name}')`
			);
			assert.equal(
				entry.gfx_ops,
				row.gfx_ops,
				`${name}: the scene's op count is the committed number in scenes_expect.c`
			);
			assert.equal(
				entry.touched_pixels,
				row.touched_pixels,
				`${name}: the scene's touched-pixel count is the committed number in scenes_expect.c`
			);
		}
	});
}

// ── Wheel (the /kin ring), on the PUBLISHED module ────────────────────────
// The Touch Ring is a 4-fang capacitive ring configured as a 4-element
// self-capacitive slider: the IQS7222A reports an ABSOLUTE position
// (0..Slider Resolution), and the core now owns the unwrap, detent
// quantisation, hysteresis and velocity that the page used to compute in
// TypeScript (nautilus/nt_wheel, linked into the module).
//
// This gate drives the four wheel exports on `dist/leafos-core.wasm` — the
// exact bytes a consumer pins — and asserts the two things that would be
// invisible from the outside if they broke: an UNCONFIGURED wheel is inert
// (period 0 is never divided by), and one full turn of absolute position at
// the datasheet's maximum resolution (255 * 16 = 4080, which is NOT a divisor
// of nt_wheel's 98304-unit turn) comes out as exactly 96 grid steps and 96
// detent clicks, through BOTH entry points.
test('wasm wheel: one absolute turn is 96 grid steps and 96 detent edges', () => {
	const mod = new WebAssembly.Module(readFileSync(wasmArtifact));
	const wasm = new WebAssembly.Instance(mod, {}).exports;
	// LK_EV_WHEEL_POS: the absolute-slider event (leafos_core_events.h). The
	// literal pins the wire value the page encodes.
	const EV_WHEEL_POS = 6;
	const PERIOD = 4080;
	const sweep = Array.from({ length: 17 }, (_, i) => i * 255); // 0 .. 4080

	assert.equal(wasm.lk_wasm_init(), 1, 'wasm init carves the static arena');

	// 1. Unconfigured (the sensor resolution was never supplied) is INERT.
	assert.equal(wasm.lk_wasm_wheel_pos(2000, 1), 0, 'unconfigured wheel emits nothing');
	assert.equal(wasm.lk_wasm_wheel_detents(), 0, 'unconfigured wheel clicks nothing');
	assert.equal(wasm.lk_wasm_wheel_vel(), 0, 'unconfigured wheel has no velocity');

	// 2. Direct path: one sample per call, summing the returned grid steps.
	wasm.lk_wasm_wheel_cfg(PERIOD, 96, 0);
	let direct = 0;
	for (const pos of sweep) direct += wasm.lk_wasm_wheel_pos(pos, 1);
	assert.equal(direct, 96, 'one absolute turn is +96 grid steps (direct path)');
	assert.ok(wasm.lk_wasm_wheel_vel() > 0, 'a moving sweep has positive velocity');
	assert.equal(wasm.lk_wasm_wheel_detents(), 96, 'one absolute turn is 96 detent edges (direct)');
	assert.equal(wasm.lk_wasm_wheel_detents(), 0, 'detent read is read-and-clear');

	// 3. Event path: the same sweep as LK_EV_WHEEL_POS through the queue.
	wasm.lk_wasm_wheel_cfg(PERIOD, 96, 0);
	for (const pos of sweep) {
		wasm.lk_wasm_event(EV_WHEEL_POS, pos, 1, 0);
		wasm.lk_wasm_tick();
	}
	assert.equal(wasm.lk_wasm_wheel_detents(), 96, 'the int16 event path reaches the same 96 clicks');

	// 4. Release: velocity drops to 0 and nothing more is emitted.
	wasm.lk_wasm_event(EV_WHEEL_POS, sweep[sweep.length - 1], 0, 0);
	wasm.lk_wasm_tick();
	assert.equal(wasm.lk_wasm_wheel_vel(), 0, 'release zeroes velocity');
	assert.equal(wasm.lk_wasm_wheel_detents(), 0, 'release emits no click');
});

// ── Absolute ring selection (v0.9.0), on the PUBLISHED module ─────────────
// The /kin ring is an ABSOLUTE slider: the sectors are fixed in panel space,
// so the host maps the finger's angle to a sector index and calls
// `lk_wasm_radial_select(index)`. This drives that export on the bytes a
// consumer pins — the exact symbol `panelHost.radialSelect` requires — and
// asserts the two things that would otherwise only show up as a page bug: the
// index that goes in is the index the core selects every time, and the wheel's
// step path cannot leave a residue that shifts a later absolute tap (the
// selection is SET from the distance to the index, never accumulated beside
// it).
// The shipped HOME ring is SIX sectors since the kestrel cut (back, browse,
// play, playlist, history, settings — kestrel_sector_angles, 60 degrees each).
// It was TWO (PLAY/LIBRARY, v0.12.0); the grid replaced the crate ring and the
// table replaced the count macro. An out-of-range select is the documented
// refusal, which is why the scramble below covers every legal index instead.
const RING_ITEMS = 6;

test('wasm radial: an absolute index selects that sector; steps leave no residue', () => {
	const mod = new WebAssembly.Module(readFileSync(wasmArtifact));
	const wasm = new WebAssembly.Instance(mod, {}).exports;
	assert.equal(wasm.lk_wasm_init(), 1, 'wasm init carves the static arena');

	// The ring is armed on HOME at init, parked on the play sector, so
	// lk_wasm_selection IS the HOME sector (tick.c: lk_selection).
	assert.equal(wasm.lk_wasm_screen(), 0, 'the boot screen is HOME');
	assert.equal(wasm.lk_wasm_radial_select(2), 2, 'select(play) at init is idempotent');
	assert.equal(wasm.lk_wasm_radial_count(), 6, 'the ring reports six sectors');

	// Every index of the shipped ring, in a scrambled order: the answer must be
	// the index that was asked for.
	for (const i of [5, 0, 3, 1, 4, 2, 0, 5]) {
		assert.equal(wasm.lk_wasm_radial_select(i), i, `select(${i}) returns ${i}`);
		assert.equal(wasm.lk_wasm_selection(), i, `the core reports selection ${i}`);
	}

	// STEPS ARE NOT SELECTION (kestrel era): rotation is the context parameter
	// (volume on HOME), so a step push leaves the sector put — and the NEXT
	// absolute tap still lands exactly where the finger pointed.
	wasm.lk_wasm_radial_select(4);
	wasm.lk_wasm_radial_steps(-5);
	const afterSteps = wasm.lk_wasm_selection();
	assert.equal(afterSteps, 4, 'steps keep the parked sector');
	for (let i = 0; i < RING_ITEMS; i++) {
		assert.equal(wasm.lk_wasm_radial_select(i), i, 'an absolute select is not a step delta');
		assert.equal(wasm.lk_wasm_selection(), i, 'the selection is exactly the index');
	}

	// An out-of-range index is a REFUSAL: nothing moves, and the current
	// selection comes back (a host off-by-one must not look like a gesture).
	assert.equal(wasm.lk_wasm_radial_select(1), 1, 'park on 1');
	assert.equal(wasm.lk_wasm_radial_select(RING_ITEMS), 1, 'select(n) refuses');
	assert.equal(wasm.lk_wasm_radial_select(-1), 1, 'select(-1) refuses');
	assert.equal(wasm.lk_wasm_selection(), 1, 'a refusal moves nothing');
});

// ── Cover art (P1.2), on the PUBLISHED module ────────────────────────────
// A 240x240 RGB222 cover is 57600 B and the core arena's headroom is ~13 KiB,
// so the bytes NEVER enter core state: the host writes them into linear memory
// past `__heap_base` and the core blits them in place, row by row. This drives
// the three new exports on `dist/leafos-core.wasm` — the bytes a consumer pins
// — and proves the frame moves, that the pixel bytes are the source bytes, that
// a rejection binds nothing, and that clearing returns the exact unbound frame.
test('wasm cover: caller-owned RGB222 binds, blits in place, and clears', () => {
	const COVER_W = 240;
	const COVER_H = 240;
	const COVER_BYTES = COVER_W * COVER_H;
	const mod = new WebAssembly.Module(readFileSync(wasmArtifact));
	const wasm = new WebAssembly.Instance(mod, {}).exports;
	const hash = () => {
		const lo = BigInt(wasm.lk_wasm_hash_lo() >>> 0);
		const hi = BigInt(wasm.lk_wasm_hash_hi() >>> 0);
		return '0x' + ((hi << 32n) | lo).toString(16).padStart(16, '0');
	};
	assert.equal(wasm.lk_wasm_init(), 1, 'wasm init carves the static arena');

	// THE BASELINE IS HOME, because that is where a bound cover still reaches the
	// panel: as the HUB, scaled into the circle. NO screen blits a full-frame
	// cover since v0.12.0 — `k_screen_cover` is all zeroes (BROWSE is a grid now,
	// and PLAYING's visual is the CD face, which is also the fix for
	// "a random pic instead of a CD"). So this drives the hub path, and the probe
	// below is the hub's centre texel rather than a 1:1 pixel.
	wasm.lk_wasm_tick();
	const unbound = hash();

	// `lk_wasm_heap_base` names the first byte past core state. Prove the
	// claim BEFORE writing a byte: it must sit at or past the end of the
	// framebuffer (the last arena-carved buffer), never inside one.
	const base = wasm.lk_wasm_heap_base();
	assert.ok(base > 0, 'heap base is a real offset');
	assert.ok(base >= wasm.lk_wasm_frame() + wasm.lk_wasm_frame_len(), 'heap base is past the framebuffer');
	assert.ok(base >= wasm.lk_wasm_work() + wasm.lk_wasm_work_len(), 'heap base is past the work buffer');

	// The cover does not fit the module's initial (page-rounded) tail on this
	// build, so the host grows memory first. Growth never moves `base`, and
	// the module never allocates there itself (no malloc, no RNG).
	const need = base + COVER_BYTES;
	if (need > wasm.memory.buffer.byteLength) {
		wasm.memory.grow(Math.ceil((need - wasm.memory.buffer.byteLength) / 65536));
	}
	assert.ok(base + COVER_BYTES <= wasm.memory.buffer.byteLength, 'caller memory holds the cover');

	// A recognisable pattern, low 6 bits only (bits 7..6 are reserved).
	const mem = new Uint8Array(wasm.memory.buffer);
	for (let y = 0; y < COVER_H; y++) {
		for (let x = 0; x < COVER_W; x++) {
			const r = (x >> 5) & 3;
			const g = (y >> 5) & 3;
			const b = ((x >> 3) ^ (y >> 3)) & 3;
			mem[base + y * COVER_W + x] = (r << 4) | (g << 2) | b;
		}
	}

	// A bound cover appears, and pixel (120,120) carries its source colour:
	// c_image expands each 2-bit channel to an EXACT RGB888 level (channel *
	// 85), which the quantiser snaps, so the packed frame byte is the source
	// byte's low six bits.
	assert.equal(wasm.lk_wasm_cover_bind(base, COVER_W, COVER_H), 0, 'bind accepted');
	wasm.lk_wasm_tick();
	const bound = hash();
	assert.notEqual(bound, unbound, 'a bound cover moves the HOME frame (via the hub)');
	const fb = new Uint8Array(
		wasm.memory.buffer.slice(wasm.lk_wasm_frame(), wasm.lk_wasm_frame() + wasm.lk_wasm_frame_len())
	);
	// The hub blit is EXACT and edge-to-edge (draw.c lk_cover_blit_hub):
	// sx = u*(239)/(2r) with r = 46, so the centre pixel (dx = dy = 0) reads
	// u = v = 46 and samples source (46*239/92, 46*239/92) = (119,119).
	assert.equal(
		fb[120 * COVER_W + 120],
		mem[base + 119 * COVER_W + 119] & 0x3f,
		'the hub centre carries its source texel'
	);

	// Rejections bind NOTHING — including ptr == 0, which the core alone would
	// read as "unbind": the bridge must reject it before the core sees it.
	assert.equal(wasm.lk_wasm_cover_bind(0, 240, 240), -1, 'ptr 0 rejected');
	assert.equal(wasm.lk_wasm_cover_bind(base, 239, 240), -1, 'stride < 240 rejected');
	assert.equal(wasm.lk_wasm_cover_bind(base, 240, 1025), -1, 'absurd h rejected');
	assert.equal(wasm.lk_wasm_cover_bind(base, 240, -1), -1, 'negative h rejected');
	wasm.lk_wasm_tick();
	assert.equal(hash(wasm), bound, 'a rejected bind leaves the previous binding intact');

	// Clearing returns the exact unbound frame (the early-out performs no
	// canvas operation at all).
	wasm.lk_wasm_cover_clear();
	wasm.lk_wasm_tick();
	assert.equal(hash(wasm), unbound, 'clear restores the unbound frame');
});

// ── The mounted catalog (v0.14.0), on the PUBLISHED module ───────────────
// A host writes a pica v2 pack into linear memory past `__heap_base` and calls
// lk_wasm_pack_bind(ptr, len); leafOS mounts that WINDOW through pica's reader
// and BROWSE draws the catalog's releases. This drives the nine new exports on
// `dist/leafos-core.wasm` — the bytes a consumer pins — and proves:
//
//  * the mount is a BOUNDED WINDOW, not a load: the reported reads are a small
//    fraction of the 676,888 B image (a gate, not a report);
//  * BROWSE enumerates RELEASES (ten at the 7d1a33b pin), not records (ten);
//  * a mounted pack moves the frame and no pack leaves the committed golden;
//  * every refusal is NAMED, mounts nothing, and leaves the previous frame;
//  * the release readback (id / title / art / current) answers from the module,
//    so a page never mirrors the catalog in its own language.
//
// Fixture: the PIN's fixtures/catalog.seed.pack, committed in the submodule, so
// this gate needs no network and no second copy of the image.
const PACK_FIXTURE = join(root, 'third_party', 'kin-engines', 'pica', 'fixtures', 'catalog.seed.pack');
// The mount's window is linear in RECORDS, and this pin's fixture is TEN
// records over ten releases (it was 213 over 20): the mount reads 3,098 B and
// the queue loader a few thousand more. The ceiling still fails a mount that
// starts reading pixels.
const PACK_MOUNT_READ_CEILING = 49152;
// The shipped image at the kin-engines 7d1a33b pin: ten releases of one real
// song each. It was 1,382,037 B for 20 releases over 213 records at 5f4993e.
const PACK_BYTES = 676888;
const PACK_RELEASES = 10;

test('wasm pack: a pica pack mounts through the reader, named, and unmounts clean', () => {
	const mod = new WebAssembly.Module(readFileSync(wasmArtifact));
	const wasm = new WebAssembly.Instance(mod, {}).exports;
	const pack = readFileSync(PACK_FIXTURE);
	assert.equal(pack.length, PACK_BYTES, 'the pinned fixture is the shipped image');
	const hash = () => {
		const lo = BigInt(wasm.lk_wasm_hash_lo() >>> 0);
		const hi = BigInt(wasm.lk_wasm_hash_hi() >>> 0);
		return '0x' + ((hi << 32n) | lo).toString(16).padStart(16, '0');
	};
	assert.equal(wasm.lk_wasm_init(), 1, 'wasm init carves the static arena');
	assert.equal(wasm.lk_wasm_pack_count(), 0, 'no pack before a mount');
	assert.equal(wasm.lk_wasm_pack_status(), 0, 'and no refusal to report');

	// BROWSE with nothing mounted: the committed placeholder frame.
	wasm.lk_wasm_screen_req(1);
	wasm.lk_wasm_tick();
	const placeholder = hash();
	// The committed `to_library` golden is asserted by the scene gate above
	// (UNBOUND_FRAMES), which runs the runner's own event log; this test's
	// claim is the ROUND TRIP, so its baseline is captured here: the frame
	// before the mount is the frame the unmount must restore, byte for byte.
	assert.equal(wasm.lk_wasm_screen(), 1, 'the module is on BROWSE');

	// Write the window past heap_base. Growth never moves `base`.
	const base = wasm.lk_wasm_heap_base();
	// The pack itself, plus one scratch copy for the negative fixtures.
	const need = base + 2 * pack.length + 64;
	if (need > wasm.memory.buffer.byteLength) {
		wasm.memory.grow(Math.ceil((need - wasm.memory.buffer.byteLength) / 65536));
	}
	new Uint8Array(wasm.memory.buffer).set(pack, base);

	assert.equal(wasm.lk_wasm_pack_bind(base, pack.length), 0, 'the pack mounts');
	assert.equal(wasm.lk_wasm_pack_status(), 0, 'status reads back OK');
	assert.equal(wasm.lk_wasm_pack_count(), PACK_RELEASES, 'TEN releases, not a cell per record');
	const reads = wasm.lk_wasm_pack_reads();
	assert.ok(reads > 0 && reads < PACK_MOUNT_READ_CEILING, `the mount read a bounded window (${reads} B of ${pack.length})`);
	assert.ok(reads < pack.length / 32, 'and nowhere near the image');
	assert.ok(wasm.lk_wasm_pack_art_reads() > 60000, 'the mount armed one medallion (61,952 B + table)');

	// The release list answers from the module: ascending ids, a title each,
	// both artefacts each, exactly one current release.
	let ids = [];
	for (let i = 0; i < PACK_RELEASES; i++) {
		ids.push(wasm.lk_wasm_pack_release(i, 0));
		assert.equal(wasm.lk_wasm_pack_release(i, 2), 1, `release ${i} has a TILE`);
		assert.equal(wasm.lk_wasm_pack_release(i, 3), 1, `release ${i} has a MEDALLION`);
		const n = wasm.lk_wasm_pack_release(i, 1);
		assert.ok(n > 0, `release ${i} has a folded title`);
		assert.equal(wasm.lk_wasm_pack_title(i), n, 'the title scratch reports the same length');
		const bytes = new Uint8Array(wasm.memory.buffer, wasm.lk_wasm_pack_title_ptr(), n);
		for (const b of bytes) assert.ok(b >= 0x20 && b <= 0x7e, 'a fold is printable ASCII');
	}
	assert.deepEqual(ids, [...ids].sort((a, b) => a - b), 'release ids ascend');
	assert.equal(new Set(ids).size, PACK_RELEASES, 'and every one is distinct');
	assert.equal(ids.filter((_, i) => wasm.lk_wasm_pack_release(i, 4) === 1).length, 1, 'exactly one current release');
	assert.equal(wasm.lk_wasm_pack_release(0, 99), -1, 'an unknown field is refused');

	wasm.lk_wasm_tick();
	const mounted = hash();
	assert.notEqual(mounted, placeholder, 'a mounted catalog moves the BROWSE frame');

	// Every refusal is NAMED and mounts nothing.
	const save = new Uint8Array(pack);
	const tmp = base + pack.length; // a scratch copy for the negative fixtures
	const put = (bytes) => {
		new Uint8Array(wasm.memory.buffer).set(bytes, tmp);
		return tmp;
	};
	const bad = new Uint8Array(pack);
	bad[0] = 'X'.charCodeAt(0);
	assert.equal(wasm.lk_wasm_pack_bind(put(bad), pack.length), -2, 'a bad magic refuses with LK_PACK_ERR_MAGIC');
	assert.equal(wasm.lk_wasm_pack_status(), -2, 'and the status reads it back');
	assert.equal(wasm.lk_wasm_pack_bind(base, 64), -5, 'a truncated window refuses with LK_PACK_ERR_BOUNDS');
	assert.equal(wasm.lk_wasm_pack_bind(0, pack.length), -1, 'a null offset is an argument refusal');
	assert.equal(wasm.lk_wasm_pack_bind(base, -1), -1, 'a negative length is an argument refusal');
	assert.equal(wasm.lk_wasm_pack_count(), PACK_RELEASES, 'the previous mount survives every refusal');
	wasm.lk_wasm_tick();
	assert.equal(hash(), mounted, 'and its frame is byte-identical (a refusal writes nothing)');
	assert.equal(save.length, pack.length, 'the fixture was not mutated by the mount');

	// Unmount: back to the committed placeholder frame, byte for byte.
	wasm.lk_wasm_pack_clear();
	assert.equal(wasm.lk_wasm_pack_count(), 0, 'clear unmounts');
	wasm.lk_wasm_tick();
	assert.equal(hash(), placeholder, 'and the frame returns to the committed placeholder');
});

// ── BROWSE IS REACHABLE FROM THE WHEEL (v0.12.5), on the PUBLISHED module ───
//
// The defect this closes is an INPUT defect, so only input can prove it fixed.
// Every BROWSE gate before it SET the cursor (`lk_browse_set`) and read it
// back, which is exactly how a wheel that could not leave the grid's first row
// shipped: `lk_browse_move(&c->browse, steps, 0)` (src/input.c) wrapped inside
// the three columns, so twelve detents measured 1,2,0,1,2,0,… and the grid's
// rows were unreachable (LK_EV_SWIPE was a stub, and a tap can only address the
// three visible rows). With the TEN releases this fixture holds, cell 9 — the
// tenth release — could not be reached by wheel or by finger. GROUNDWORK §10,
// measured, not inferred.
//
// This is the thing a human physically cannot do on the old bytes: with the
// REAL pack mounted, nine LK_EV_ROTATE detents through lk_wasm_event /
// lk_wasm_tick must land the cursor on 9, and one more must STAY there (clamp,
// never wrap). The readback is `lk_wasm_browse_cursor()` — the same number the
// page draws its cursor tile from, so a green here is a green on the page.
const EV_ROTATE = 1; // leafos_core_events.h LK_EV_ROTATE
test('wasm browse: nine wheel detents reach the tenth release', () => {
	const mod = new WebAssembly.Module(readFileSync(wasmArtifact));
	const wasm = new WebAssembly.Instance(mod, {}).exports;
	const pack = readFileSync(PACK_FIXTURE);

	assert.equal(wasm.lk_wasm_init(), 1, 'wasm init carves the static arena');

	// Mount the fixture through the published bind, exactly as a page does.
	const base = wasm.lk_wasm_heap_base();
	const need = base + pack.length + 64;
	if (need > wasm.memory.buffer.byteLength) {
		wasm.memory.grow(Math.ceil((need - wasm.memory.buffer.byteLength) / 65536));
	}
	new Uint8Array(wasm.memory.buffer).set(pack, base);
	assert.equal(wasm.lk_wasm_pack_bind(base, pack.length), 0, 'the pack mounts');
	assert.equal(wasm.lk_wasm_pack_count(), PACK_RELEASES, 'the shipped catalogue is ten releases');

	wasm.lk_wasm_screen_req(1); // LK_SCREEN_BROWSE
	wasm.lk_wasm_tick();
	assert.equal(wasm.lk_wasm_screen(), 1, 'the module is on BROWSE');
	assert.equal(wasm.lk_wasm_browse_cursor(), 0, 'the cursor parks on the first release');

	// Nine detents, one tick each: the cursor must walk the LINEAR cells and
	// be read back after every one — 1,2,3,…,9. The old bytes walk 1,2,0,1,2,…
	const walked = [];
	for (let i = 1; i < PACK_RELEASES; i++) {
		wasm.lk_wasm_event(EV_ROTATE, 1, 0, 0);
		wasm.lk_wasm_tick();
		walked.push(wasm.lk_wasm_browse_cursor());
	}
	assert.deepEqual(
		walked,
		Array.from({ length: PACK_RELEASES - 1 }, (_, i) => i + 1),
		`one detent is one cell in row-major order (read: ${walked.join(',')})`,
	);
	assert.equal(walked.at(-1), PACK_RELEASES - 1, 'the LAST release (cell 9) is reached');

	// The last cell is a SEAM, not a stop: the cursor wraps modulo the count (the infinite strip).
	// wrap to 0, so a fast wheel cannot fly off the end of the catalogue.
	wasm.lk_wasm_event(EV_ROTATE, 1, 0, 0);
	wasm.lk_wasm_tick();
	assert.equal(wasm.lk_wasm_browse_cursor(), 0, 'a detent at the last release wraps to 0');

	// From the wrap point it walks back, so every cell is reachable from both directions.
	wasm.lk_wasm_event(EV_ROTATE, -1, 0, 0);
	wasm.lk_wasm_tick();
	assert.equal(wasm.lk_wasm_browse_cursor(), PACK_RELEASES - 1, 'returning from the wrap lands back on the last release');
	for (let i = PACK_RELEASES - 2; i >= 0; i--) {
		wasm.lk_wasm_event(EV_ROTATE, -1, 0, 0);
		wasm.lk_wasm_tick();
		assert.equal(wasm.lk_wasm_browse_cursor(), i, `a -1 detent lands on cell ${i}`);
	}
	wasm.lk_wasm_event(EV_ROTATE, -1, 0, 0);
	wasm.lk_wasm_tick();
	assert.equal(wasm.lk_wasm_browse_cursor(), PACK_RELEASES - 1, 'a -1 detent at cell 0 wraps to the last release');
});

// ── THE CURRENT RECORD'S AUDIO (v0.12.3), on the PUBLISHED module ───────────
//
// The page has to turn "what is playing" into `audio/<sha256>.mp3`, and the only
// place that fact lives is the pack's AUDIO frame. Deriving it in TypeScript
// would be a second pack parser in a consumer — the duplicated authority this
// workspace keeps deleting — so the core answers and this gate proves the
// answer reaches the BROWSER PATH end to end: the export exists on the published
// bytes, the pack mounts at lk_wasm_heap_base(), a release loads into the
// transport, and the id it reads is the fixture's real content address.
//
// TWO ANSWERS THAT MUST NOT BE CONFLATED: -1 is "no descriptor" (no mount, no
// current entry, no matching record, no AUDIO frame) and 0 is "the record
// declares its audio while the bytes are not provisioned" — a playback refusal a
// page must show, never silence. The asset id is a u32 content address, so
// 0xB4CB8D14 arrives through an int32 export NEGATIVE; `>>> 0` is how the page
// and this gate read it.
const AUDIO_ASSET_RELEASE0 = 0xb4cb8d14; // sha256 b4cb8d14… of the MP3 on release 0
test('wasm audio: lk_wasm_audio_asset is exported and reads the fixture\'s real id', () => {
	const mod = new WebAssembly.Module(readFileSync(wasmArtifact));
	const wasm = new WebAssembly.Instance(mod, {}).exports;
	const pack = readFileSync(PACK_FIXTURE);
	assert.equal(typeof wasm.lk_wasm_audio_asset, 'function', 'lk_wasm_audio_asset is EXPORTED');
	assert.equal(wasm.lk_wasm_init(), 1, 'wasm init carves the static arena');
	assert.equal(wasm.lk_wasm_audio_asset(), -1, 'no mount: no descriptor (-1, not 0)');

	// Bind the pack bytes at the first byte past core state, exactly as a page does.
	const base = wasm.lk_wasm_heap_base();
	const need = base + pack.length + 64;
	if (need > wasm.memory.buffer.byteLength) {
		wasm.memory.grow(Math.ceil((need - wasm.memory.buffer.byteLength) / 65536));
	}
	new Uint8Array(wasm.memory.buffer).set(pack, base);
	assert.equal(wasm.lk_wasm_pack_bind(base, pack.length), 0, 'the pack mounts');

	// The mount loads the current release into the transport queue, so the
	// descriptor is available without a tick — but the page ticks, so prove it
	// survives one.
	wasm.lk_wasm_tick();
	const asset = wasm.lk_wasm_audio_asset();
	assert.notEqual(asset, -1, 'the transport\'s record HAS a descriptor');
	assert.notEqual(asset >>> 0, 0, 'and a NON-ZERO asset id (the fixture\'s audio is real)');
	assert.equal(asset >>> 0, AUDIO_ASSET_RELEASE0, 'the id is release 0\'s real MP3 content address');

	// It follows the transport: release 0's record is the one the mount loaded,
	// and the export answers THAT entry (the native gate
	// tests/test_audio_desc.c walks the release move, where a cursor can be set).
	assert.equal(wasm.lk_wasm_pack_release(0, 4), 1, 'release 0 is the current release');
	assert.notEqual(wasm.lk_wasm_pack_release(1, 4), 1, 'and release 1 is not (a different song, not this id)');

	// Unmount: back to "no descriptor", byte for byte the unmounted module.
	wasm.lk_wasm_pack_clear();
	assert.equal(wasm.lk_wasm_audio_asset(), -1, 'a cleared pack has no descriptor');
});

// ── WHICH RECORD IS PLAYING, from the module (v0.12.4), PUBLISHED bytes ─────
//
// The PLAYING like is written to the USER IMAGE's bit for a RECORD index, and a
// host only knows a transport entry (release, track). Before this export a page
// could bind only by ASSUMING a numbering — release index == record ordinal —
// which is a coincidence of a one-song-per-release fixture and a lie for any
// real track list. `lk_wasm_record_current()` removes the guess: the catalog
// owner answers with the record's index, and the host binds THAT.
//
// The proof is the round trip, end to end on the committed module: mount the
// real pack, read the ordinal, bind it, read the name back, and the like the
// hold would take lands on that record's bit.
test('wasm record: lk_wasm_record_current names the playing record, and the bind reads it back', () => {
	const mod = new WebAssembly.Module(readFileSync(wasmArtifact));
	const wasm = new WebAssembly.Instance(mod, {}).exports;
	const pack = readFileSync(PACK_FIXTURE);
	assert.equal(typeof wasm.lk_wasm_record_current, 'function', 'lk_wasm_record_current is EXPORTED');
	assert.equal(wasm.lk_wasm_init(), 1, 'wasm init carves the static arena');
	assert.equal(wasm.lk_wasm_record_current(), -1, 'no mount: no ordinal (-1, never record 0)');
	assert.equal(wasm.lk_wasm_record(), -1, 'and nothing is named yet');

	// Bind the pack at the first byte past core state, exactly as a page does.
	const base = wasm.lk_wasm_heap_base();
	const need = base + pack.length + 64;
	if (need > wasm.memory.buffer.byteLength) {
		wasm.memory.grow(Math.ceil((need - wasm.memory.buffer.byteLength) / 65536));
	}
	new Uint8Array(wasm.memory.buffer).set(pack, base);
	assert.equal(wasm.lk_wasm_pack_bind(base, pack.length), 0, 'the pack mounts');
	wasm.lk_wasm_tick();

	// The mount loads the current release into the transport, so an entry is
	// playing and it HAS a record ordinal — inside the LIKED bitset's 256.
	const ordinal = wasm.lk_wasm_record_current();
	assert.ok(ordinal >= 0, `the playing record has an ordinal (${ordinal})`);
	assert.ok(ordinal < 256, 'and the bind can address it (the LIKED bitset holds 256)');
	console.log(`RECORD current ordinal=${ordinal}`);

	// A pure read: a second call, and a tick, answer the same number.
	assert.equal(wasm.lk_wasm_record_current(), ordinal, 'a second read is the same answer');
	wasm.lk_wasm_tick();
	assert.equal(wasm.lk_wasm_record_current(), ordinal, 'and a tick does not move it (state-only)');

	// THE HOST HALF OF THE LIKE, proven: bind what the module reported and read
	// the SAME number back. No guessed index, and the name validates against the
	// transport entry on every read.
	assert.equal(wasm.lk_wasm_record_bind(ordinal), 0, `the host binds the ordinal the module reported (${ordinal})`);
	assert.equal(wasm.lk_wasm_record(), ordinal, `lk_wasm_record() reads ${ordinal} back`);
	wasm.lk_wasm_tick();
	assert.equal(wasm.lk_wasm_record(), ordinal, 'and the name survives a tick (the entry did not move)');

	// The name is a RECORD, not a release: it addresses the image's bit, and the
	// PLAYING like readback is that same bit.
	const wasLiked = wasm.lk_wasm_liked(ordinal);
	assert.equal(wasm.lk_wasm_playing_liked(ordinal), wasLiked, 'the PLAYING readback is the image bit for that record');
	assert.equal(wasm.lk_wasm_liked_toggle(ordinal), 0, 'the bit is addressable (the ordinal is a real record)');
	assert.notEqual(wasm.lk_wasm_liked(ordinal), wasLiked, 'and toggling it moved that record\'s bit');
	wasm.lk_wasm_liked_toggle(ordinal);
	assert.equal(wasm.lk_wasm_liked(ordinal), wasLiked, 'a second toggle restores it');

	// Nothing named after a clear, and no ordinal: an unmount cannot leave a
	// stale number behind for the next bind.
	assert.equal(wasm.lk_wasm_record_bind(-1), 0, 'the host clears the name');
	assert.equal(wasm.lk_wasm_record(), -1, 'and it reads -1');
	wasm.lk_wasm_pack_clear();
	assert.equal(wasm.lk_wasm_record_current(), -1, 'a cleared pack has no ordinal');
});

// ── THE USER IMAGE (v0.15.0): a SECOND image, on the PUBLISHED module ─────
//
// LIKED, the eight playlists and the sixty-four history sessions are user
// state, and user state is NOT the 46-byte LK01 settings blob: it is its own
// versioned, crc'd image (LU01, 4814 B — include/leafos/leafos_user.h) over a
// caller buffer, driven through the module's own user scratch. This gate pins
// what would be invisible from outside if it broke:
//
//   1. THE TWO IMAGES STAY TWO. lk_wasm_blob/blob_len keep answering for the
//      46-byte settings blob (a 64-byte scratch) and NOTHING the user model does
//      moves a byte of it — a page that already persists settings keeps working
//      unchanged while it learns a second slot.
//   2. A SAVE -> LOAD ROUND TRIP CARRIES THE MODEL ACROSS A RE-INIT. The bytes
//      are read out of the module, the module is re-inited (fresh arena, empty
//      image), the same bytes go back in, and the like / playlist / history
//      read back identically.
//   3. A REFUSED LOAD WRITES NOTHING. A flipped payload byte is
//      LK_USER_ERR_CRC, and the image re-saves byte-identical afterwards.
//   4. NO UI YET: filling the image moves no frame byte, so every committed
//      golden (UNBOUND_FRAMES above) stays pinned with nothing to re-measure.
//
// The epoch is smoke-tested through its u32 SATURATION on the high word, and the
// session gap is closed on the HOST clock (a reading 1800 s past the last
// advance) rather than by spinning 108000 ticks in a browser test — the tick-gap
// path itself, the ANCHORING of a session that opened with no host time, and the
// wait-what-end-is-recorded cases are proven in tests/test_user_image.c, where
// the core's tick index can be advanced directly.
test('wasm user image: LU01 round-trips in its own slot and the LK01 blob never moves', () => {
	const mod = new WebAssembly.Module(readFileSync(wasmArtifact));
	const wasm = new WebAssembly.Instance(mod, {}).exports;
	const hash = () => {
		const lo = BigInt(wasm.lk_wasm_hash_lo() >>> 0);
		const hi = BigInt(wasm.lk_wasm_hash_hi() >>> 0);
		return '0x' + ((hi << 32n) | lo).toString(16).padStart(16, '0');
	};
	const IMAGE_BYTES = 4814;
	const SESSION_GAP_S = 1800;

	assert.equal(wasm.lk_wasm_init(), 1, 'wasm init carves the static arena');
	// The exports exist and agree on the shape (a stale module would be missing
	// them — the ABI gate catches that class, this gate says what it means).
	assert.equal(wasm.lk_wasm_user_size(), IMAGE_BYTES, 'the user image is 4814 B');
	assert.equal(wasm.lk_wasm_time_known(), 0, 'no host clock yet');
	assert.equal(wasm.lk_wasm_history_count(), 0, 'and nothing recorded');
	assert.equal(wasm.lk_wasm_playlist_count(), 0, 'and no playlists');

	// Baseline the SETTINGS image and the frame before any user state exists.
	wasm.lk_wasm_tick();
	const frame0 = hash();
	assert.equal(wasm.lk_wasm_save(), 46, 'the settings blob is still 46 bytes');
	assert.equal(wasm.lk_wasm_blob_len(), 64, 'through a 64-byte scratch');
	const settings0 = new Uint8Array(
		new Uint8Array(wasm.memory.buffer, wasm.lk_wasm_blob(), 46)
	).slice();
	assert.equal(String.fromCharCode(...settings0.slice(0, 4)), 'LK01', 'the settings blob is LK01');

	// ── Fill the user image through the MODEL (no UI involved) ────────────
	assert.equal(wasm.lk_wasm_user_save(), IMAGE_BYTES, 'an empty image still saves');
	assert.equal(
		String.fromCharCode(...new Uint8Array(wasm.memory.buffer, wasm.lk_wasm_user_blob(), 4)),
		'LU01',
		'and it starts LU01 — two images, two magics'
	);
	assert.equal(wasm.lk_wasm_time_set(1700000000, 0), 0, 'the host clock is set');
	assert.equal(wasm.lk_wasm_time_known(), 1, 'and the core knows it');
	assert.equal(wasm.lk_wasm_time_lo() >>> 0, 1700000000, 'and reads it back');
	assert.equal(
		wasm.lk_wasm_time_set(100, 0),
		-11,
		'a BACKWARDS reading is LK_USER_ERR_STALE (it reorders no history)'
	);
	assert.equal(wasm.lk_wasm_time_lo() >>> 0, 1700000000, 'and the clock did not move');
	assert.equal(
		wasm.lk_wasm_time_set(-1, 1),
		0,
		'a clock past u32 SATURATES on the high word rather than wrapping'
	);
	assert.equal(wasm.lk_wasm_time_lo() >>> 0, 0xffffffff, 'to the latest second a u32 carries');
	// ...and come back to a usable reading for the session below (the model
	// refuses backwards reads, so this one is later, which it is: 2^32-1 > now).
	wasm.lk_wasm_init(); // fresh core: the saturated clock is a dead end by design
	// Set a usable reading FIRST so the session below opens TIMED: an untimed
	// session is ended by the host clock too, but only after a reading ANCHORS it
	// (leafos_user.h, "THE SESSION BOUNDARY") — that path is driven in
	// tests/test_user_image.c (`session-gap-untimed-host-clock-open`), where both
	// the anchoring reading and the boundary can be issued directly.
	assert.equal(wasm.lk_wasm_time_set(1700000000, 0), 0, 'a fresh reading on a fresh core');

	assert.equal(wasm.lk_wasm_liked_toggle(3), 0, 'a like lands');
	assert.equal(wasm.lk_wasm_liked(3), 1, 'and reads back');
	assert.equal(wasm.lk_wasm_liked_toggle(256), -4, 'record 256 refuses (the bound is 256)');
	assert.equal(wasm.lk_wasm_liked(256), 0, 'and nothing outside it reads');

	// A playlist name, written into linear memory past heap_base.
	const name = new TextEncoder().encode('MIX');
	const base = wasm.lk_wasm_heap_base();
	if (base + 64 > wasm.memory.buffer.byteLength) {
		wasm.memory.grow(1);
	}
	new Uint8Array(wasm.memory.buffer).set(name, base);
	assert.equal(wasm.lk_wasm_playlist_create(base, name.length), 0, 'a playlist lands in slot 0');
	assert.equal(wasm.lk_wasm_playlist_create(base, name.length), -5, 'the same name refuses DUP');
	assert.equal(wasm.lk_wasm_playlist_count(), 1, 'one live playlist');
	assert.equal(wasm.lk_wasm_playlist_append(0, 42, 3), 0, 'entry A');
	assert.equal(wasm.lk_wasm_playlist_append(0, 42, 1), 0, 'entry B');
	assert.equal(wasm.lk_wasm_playlist_append(0, 43, 70000), -4, 'a track number past 65535 refuses');
	assert.equal(wasm.lk_wasm_playlist_len(0), 2, 'two entries');
	assert.equal(wasm.lk_wasm_playlist_len(1), -6, 'a free slot refuses EMPTY');

	// A session: one advance, then a host reading 30 minutes on closes it.
	assert.equal(wasm.lk_wasm_history_count(), 0, 'an open session is not history');
	assert.equal(wasm.lk_wasm_playback_advance(42, 1), 0, 'playback advances');
	assert.equal(wasm.lk_wasm_history_count(), 0, 'still open');
	assert.equal(wasm.lk_wasm_time_set(1700000000 + SESSION_GAP_S - 1, 0), 0, '1799 s on: still open');
	assert.equal(wasm.lk_wasm_history_count(), 0, 'the boundary is 1800, not 1799');
	assert.equal(wasm.lk_wasm_time_set(1700000000 + SESSION_GAP_S, 0), 0, '1800 s on');
	assert.equal(wasm.lk_wasm_history_count(), 1, 'closes the session');
	assert.equal(wasm.lk_wasm_history_field(0, 6), 0, 'recorded as TIMED');
	assert.equal(wasm.lk_wasm_history_field(0, 0) >>> 0, 1700000000, 'with the host start');
	assert.equal(
		wasm.lk_wasm_history_field(0, 1) >>> 0,
		1700000000 + SESSION_GAP_S,
		'and the rule applied at the last advance'
	);
	assert.equal(wasm.lk_wasm_history_field(0, 2), 42, 'and the release it opened on');
	assert.equal(wasm.lk_wasm_history_field(0, 99), -1, 'an unknown field is refused');

	// NO UI: the frame has not moved for any of it.
	wasm.lk_wasm_tick();
	const frameWithUser = hash();
	assert.equal(frameWithUser, frame0, 'filling the user image moves NO frame byte (there is no UI yet)');

	// THE SETTINGS BLOB IS NOT TOUCHED BY ANY OF IT.
	assert.equal(wasm.lk_wasm_save(), 46, 'the settings blob is still 46 bytes');
	const settings1 = new Uint8Array(
		new Uint8Array(wasm.memory.buffer, wasm.lk_wasm_blob(), 46)
	).slice();
	assert.deepEqual(settings1, settings0, 'and byte-identical: user state does not enter LK01');

	// ── Save the user image OUT, re-init, load it back IN ─────────────────
	assert.equal(wasm.lk_wasm_user_save(), IMAGE_BYTES, 'the user image saves');
	const saved = new Uint8Array(
		new Uint8Array(wasm.memory.buffer, wasm.lk_wasm_user_blob(), IMAGE_BYTES)
	).slice();
	assert.equal(String.fromCharCode(...saved.slice(0, 4)), 'LU01', 'the image starts LU01');
	assert.equal(saved[0], 'L'.charCodeAt(0), 'and the magic is its own');

	assert.equal(wasm.lk_wasm_init(), 1, 'a re-init carves a fresh, EMPTY image');
	wasm.lk_wasm_tick();
	assert.equal(hash(), frame0, 'and redraws the committed frame');
	assert.equal(wasm.lk_wasm_playlist_count(), 0, 'no playlists');
	assert.equal(wasm.lk_wasm_history_count(), 0, 'no history');
	assert.equal(wasm.lk_wasm_liked(3), 0, 'no likes');
	assert.equal(wasm.lk_wasm_time_known(), 0, 'and no host clock (the clock is LIVE state, not persisted)');

	new Uint8Array(wasm.memory.buffer).set(saved, wasm.lk_wasm_user_blob());
	assert.equal(wasm.lk_wasm_user_load(IMAGE_BYTES), 0, 'the image loads into the fresh core');
	assert.equal(wasm.lk_wasm_playlist_count(), 1, 'the playlist is back');
	assert.equal(wasm.lk_wasm_playlist_len(0), 2, 'with both its entries');
	assert.equal(wasm.lk_wasm_liked(3), 1, 'the like is back');
	assert.equal(wasm.lk_wasm_history_count(), 1, 'the session is back');
	assert.equal(wasm.lk_wasm_history_field(0, 6), 0, 'still TIMED');
	assert.equal(wasm.lk_wasm_history_field(0, 2), 42, 'and still the same release');

	// A REFUSED LOAD WRITES NOTHING: flip one payload byte, keep the header.
	const before = new Uint8Array(wasm.memory.buffer, wasm.lk_wasm_user_blob(), IMAGE_BYTES).slice();
	assert.equal(wasm.lk_wasm_user_load(IMAGE_BYTES - 1), -10, 'one byte short refuses LENGTH');
	assert.equal(wasm.lk_wasm_user_load(IMAGE_BYTES + 1), -1, 'a length past the scratch refuses ARG');
	const corrupt = new Uint8Array(saved);
	corrupt[14] ^= 0x01;
	new Uint8Array(wasm.memory.buffer).set(corrupt, wasm.lk_wasm_user_blob());
	assert.equal(wasm.lk_wasm_user_load(IMAGE_BYTES), -9, 'a flipped payload byte refuses CRC');
	assert.equal(wasm.lk_wasm_playlist_len(0), 2, 'the model is unchanged by the refusal');
	assert.equal(wasm.lk_wasm_history_count(), 1, 'and still has its session');
	assert.equal(wasm.lk_wasm_user_save(), IMAGE_BYTES, 'the image re-saves');
	assert.deepEqual(
		new Uint8Array(wasm.memory.buffer, wasm.lk_wasm_user_blob(), IMAGE_BYTES),
		before,
		'and is byte-identical to before the refusal'
	);
	wasm.lk_wasm_tick();
	assert.equal(hash(), frame0, 'and no frame byte moved (a refusal draws nothing)');

	// An UNTIMED session is the honest answer when no host time ever arrived.
	assert.equal(wasm.lk_wasm_init(), 1, 'a fresh core, no host clock');
	assert.equal(wasm.lk_wasm_playback_advance(7, 1), 0, 'playback advances');
	assert.equal(wasm.lk_wasm_history_count(), 0, 'nothing recorded yet (the session is open)');
	assert.equal(wasm.lk_wasm_user_save(), IMAGE_BYTES, 'the image saves');
	const untimedImage = new Uint8Array(
		new Uint8Array(wasm.memory.buffer, wasm.lk_wasm_user_blob(), IMAGE_BYTES)
	).slice();
	// The history region is ZERO — no session is stamped with a guessed epoch.
	const histStart = 10 + 3264; // head 10 + the history region's offset
	for (let i = 0; i < 64 * 24; i++) {
		assert.equal(untimedImage[histStart + i], 0, `no history bytes are invented (${i})`);
	}

	// ── THE TWO LIST SCREENS (v0.16.0) ────────────────────────────────────
	// The page draws PLAYLIST and HISTORY from the SAME rows the device does
	// (leafos_core.h "The two LIST screens"), so these entries are the screen's
	// own verbs and cursor — never a second model. A label or a stamp is BYTES
	// through lk_wasm_list_text, and a negative return is a STATUS, not a length.
	assert.equal(wasm.lk_wasm_init(), 1, 'a fresh core for the list screens');
	assert.equal(wasm.lk_wasm_playlist_rows(), 2, 'an empty image is LIKED + NEW');
	assert.equal(wasm.lk_wasm_playlist_open_slot(), -1, 'the EDIT pane starts closed');
	assert.equal(wasm.lk_wasm_playlist_cursor(), 0, 'the cursor starts on LIKED');
	assert.equal(wasm.lk_wasm_playlist_step(9), 1, 'stepping clamps at the last row');
	assert.equal(wasm.lk_wasm_playlist_step(-9), 0, 'and clamps back at the first');
	assert.equal(wasm.lk_wasm_playlist_tap(1), 0, 'NEW makes a playlist and opens it');
	assert.equal(wasm.lk_wasm_playlist_open_slot(), 0, 'the pane opened on slot 0');
	assert.equal(wasm.lk_wasm_playlist_edit_rows(), 3, 'an empty playlist is PLAY + ADD + CLOSE');
	// PLAY is the LOAD row and the transport's queue is reachable now
	// (lk_transport_queue). This playlist is EMPTY, so the refusal is -6 EMPTY,
	// not -12 NO_QUEUE: the queue exists, the playlist has nothing to put in it.
	assert.equal(wasm.lk_wasm_playlist_tap(0), -6, 'PLAY refuses an EMPTY playlist');
	assert.equal(wasm.lk_wasm_playlist_open_slot(), 0, 'and the refusal left the pane alone');
	assert.equal(wasm.lk_wasm_playlist_tap(1), -6, 'ADD with no transport entry refuses EMPTY');
	assert.equal(wasm.lk_wasm_playlist_tap(2), 0, 'CLOSE returns to the list');
	assert.equal(wasm.lk_wasm_playlist_open_slot(), -1, 'the pane is closed again');
	{
		const n = wasm.lk_wasm_playlist_row_label(1);
		assert.equal(n, 5, 'a row label is its byte count ("MIX 1")');
		assert.equal(
			String.fromCharCode(
				...new Uint8Array(wasm.memory.buffer, wasm.lk_wasm_list_text(), n)
			),
			'MIX 1',
			'and the bytes are the generated name'
		);
	}
	assert.equal(wasm.lk_wasm_playlist_row_len(1), 0, 'the new playlist has no entries');
	assert.equal(wasm.lk_wasm_playlist_row_len(0), 0, 'LIKED has no likes');
	assert.equal(wasm.lk_wasm_liked_count(), 0, 'and lk_wasm_liked_count agrees');

	// HISTORY: the stamp is a DATE for a timed session and the literal UNTIMED
	// for one that opened before any host clock — never "00:00".
	assert.equal(wasm.lk_wasm_init(), 1, 'a fresh core for HISTORY');
	assert.equal(wasm.lk_wasm_history_rows(), 0, 'no sessions');
	assert.equal(wasm.lk_wasm_time_set(1700000000, 0), 0, 'the host clock is set');
	assert.equal(wasm.lk_wasm_playback_advance(9, 2), 0, 'a session opens');
	assert.equal(wasm.lk_wasm_time_set(1700000000 + SESSION_GAP_S, 0), 0, 'and closes 30 min on');
	assert.equal(wasm.lk_wasm_history_rows(), 1, 'one row');
	{
		const n = wasm.lk_wasm_history_stamp(0);
		assert.equal(n, 16, 'a timed stamp is 16 bytes');
		assert.equal(
			String.fromCharCode(
				...new Uint8Array(wasm.memory.buffer, wasm.lk_wasm_list_text(), n)
			),
			'2023-11-14 22:13',
			'and it is a civil UTC date'
		);
	}
	assert.equal(wasm.lk_wasm_history_tap(0), 0, 'a tap selects a row');
	assert.equal(wasm.lk_wasm_history_cursor(), 0, 'and the cursor follows it');
	assert.equal(wasm.lk_wasm_history_step(5), 0, 'stepping past the end clamps');
	assert.equal(wasm.lk_wasm_history_stamp(1), -4, 'an index past the list refuses RANGE');

	// UNTIMED: a session that opened with no clock and is closed by a reading
	// still records untimed (the reading ANCHORS the boundary, it does not make
	// the session timed — leafos_user.h).
	assert.equal(wasm.lk_wasm_init(), 1, 'a fresh core, no host clock');
	assert.equal(wasm.lk_wasm_playback_advance(7, 1), 0, 'a session opens untimed');
	assert.equal(wasm.lk_wasm_time_set(1700000000, 0), 0, 'the first reading anchors it');
	assert.equal(wasm.lk_wasm_time_set(1700000000 + SESSION_GAP_S, 0), 0, 'a later one ends it');
	assert.equal(wasm.lk_wasm_history_rows(), 1, 'it is in the list');
	assert.equal(wasm.lk_wasm_history_field(0, 6), 1, 'recorded as UNTIMED');
	{
		const n = wasm.lk_wasm_history_stamp(0);
		assert.equal(n, 7, 'the UNTIMED stamp is 7 bytes');
		assert.equal(
			String.fromCharCode(
				...new Uint8Array(wasm.memory.buffer, wasm.lk_wasm_list_text(), n)
			),
			'UNTIMED',
			'and it says UNTIMED, not 00:00'
		);
	}
});

// ── Text layout: the glyph run (docs/GLYPH_RUN.md) ────────────────────────
// Layout is integer geometry and NOTHING else: a string plus a metrics table
// becomes an array of positioned glyph runs, and a backend rasterises them.
// No frame is involved (lk_draw still draws no text), so these gates read the
// run array out of the native runner and compare it, byte for byte, with the
// array the wasm module produces from the SAME fixture table.
//
// The fixture table is defined ONCE, in tests/test_core.c, and announced as
// TMETRIC / TGLYPH / TKERN lines. The wasm side writes exactly those numbers
// into linear memory — so the parity gate compares two layout engines feeding
// on one table, not two fixtures that could drift apart on their own.
// Re-pinned when the run grew the Q8 sub-pixel pen (14 B: frac_x/frac_y at
// offsets 12/13). The layout it pins is unchanged — same string, same face,
// same advances, same integer pens — but 2 bytes a run moved the byte stream,
// and the em 32 pens of this fixture ARE fractional (no: they are not — the
// fixture's advances are 500/640/620 fu at upm 1000, i.e. whole pixels at
// em 32, so every fraction here is 0 and the PIXELS are unmoved). That is the
// point of re-pinning with a reason: the run ABI changed, the geometry did not.
// tests/scenes_expect.c, row `text_run_golden` (SCE_CORRECT: this is the run
// ABI's byte drift, not a design pixel, so the switch never excuses it).
const TEXT_GOLDEN_HASH = expectFrame('text_run_golden');
const RUN_BYTES = 14;
// The glyph record is 16 B (lk_text_metrics.h, FONT_ARTEFACT §2.1): codepoint,
// adv, bear_x, bear_y, atlas_x, atlas_y, w_px, h_px, atlas_index, flags,
// reserved. A record the module and the page disagree about is the exact bug
// the 16 B layout exists to prevent, so the write offsets are written out here
// rather than computed.
const GLYPH_BYTES = 16;

// `KEY a=1 b=2` -> { key, a: '1', b: '2' }. Every TEXT line this gate reads is
// a flat token list, which keeps the C side free to add fields without
// teaching this parser a regex per line.
function textLine(line) {
	const parts = line.trim().split(/\s+/);
	const out = { key: parts[0] };
	for (const part of parts.slice(1)) {
		const eq = part.indexOf('=');
		if (eq > 0) out[part.slice(0, eq)] = part.slice(eq + 1);
	}
	return out;
}

function parseText(out) {
	const t = {
		metrics: { glyphs: [], kerns: [], upm: 0, ascender: 0, descender: 0, pxrange: 0 },
		headroom: null,
		golden: null,
		kern: null,
		rotate: null,
		gen: null,
		emdash: null,
		nokern: null,
		logs: [],
		integer: {},
		overflow: null,
		unbound: null
	};
	for (const line of out.split('\n')) {
		if (!line.startsWith('T')) continue;
		const f = textLine(line);
		const n = (k) => Number(f[k]);
		switch (f.key) {
			case 'TEXT':
				t.headroom = {
					headroom: n('headroom'),
					sizeof_core: n('sizeof_core'),
					run_cap: n('run_cap'),
					run_bytes: n('run_bytes'),
					arena: n('arena')
				};
				break;
			case 'TEXTOVERFLOW':
				t.overflow = { len: n('len'), runs: n('runs') };
				break;
			case 'TEXTUNBOUND':
				t.unbound = { runs: n('runs') };
				break;
			case 'TEXTEMDASH':
				t.emdash = { fu: n('fu'), em: n('em'), num: n('num'), px_q16: n('px_q16'), px: n('px'), overflows_int32: n('overflows_int32') };
				break;
			case 'TEXTNOKERN':
				t.nokern = { nkern: n('nkern'), adv: n('adv'), plain: n('plain') };
				break;
			case 'TMETRIC':
				t.metrics.upm = n('upm');
				t.metrics.ascender = n('ascender');
				t.metrics.descender = n('descender');
				t.metrics.pxrange = n('pxrange');
				t.metrics.bake = n('bake');
				t.metrics.linegap = n('linegap');
				t.metrics.stride = n('stride');
				break;
			case 'TGLYPH':
				t.metrics.glyphs.push({
					cp: n('cp'),
					adv: n('adv'),
					bx: n('bx'),
					by: n('by'),
					ax: n('ax'),
					ay: n('ay'),
					w: n('w'),
					h: n('h'),
					atlas: n('atlas'),
					fl: n('fl')
				});
				break;
			case 'TKERN':
				t.metrics.kerns.push({ l: n('l'), r: n('r'), adv: n('adv') });
				break;
			case 'TGOLDEN':
				t.golden = { str: f.str, em: n('em'), x: n('x'), y: n('y'), runs: n('runs'), hash: f.hash };
				break;
			case 'TKERNCHK':
				t.kern = { pair: f.pair, kerned: n('kerned'), plain: n('plain'), kern_fu: n('kern_fu'), nonpair: f.nonpair, nonpair_adv: n('nonpair_adv') };
				break;
			case 'TINTEGER':
				t.integer[f.case] = { runs: n('runs'), in_panel: n('in_panel'), monotone: n('monotone'), past_edge: n('past_edge') };
				break;
			case 'TROTATE':
				t.rotate = { runs: n('runs'), same_indices: n('same_indices'), moved: n('moved'), advances_ok: n('advances_ok') };
				break;
			case 'TGEN':
				t.gen = { bind: n('bind'), base: n('base'), layout1: n('layout1'), reads: n('reads'), layout2: n('layout2'), unbind: n('unbind') };
				break;
			case 'TLOG':
				t.logs.push({ step: n('step'), str: f.str, x: n('x'), y: n('y'), em: n('em'), ang: n('ang'), col: n('col'), runs: n('runs'), bytes: f.bytes ?? '' });
				break;
			default:
				break;
		}
	}
	return t;
}

let textBuilt = false;
let textCache = null;
function textReport() {
	if (!textBuilt) {
		build();
		textBuilt = true;
	}
	if (!textCache) textCache = parseText(runRunner());
	return textCache;
}

const TEXT_SKIP = toolchainMissing
	? 'cmake + clang are required to build the native leafos runner'
	: false;

test('text-run-golden: a fixed string hashes to the recorded FNV-1a', { skip: TEXT_SKIP }, () => {
	const t = textReport();
	assert.ok(t.golden, 'runner must print a TGOLDEN line');
	assert.equal(t.golden.str, '41562057617665', 'the golden string is "AV Wave" (UTF-8 hex)');
	assert.equal(t.golden.runs, 7, 'the golden string lays out 7 runs');
	assert.match(t.golden.hash, /^0x[0-9a-f]{16}$/, 'the golden hash is a 64-bit FNV-1a');
	// The run array is a fixed member of lk_core, so the arena arithmetic has to
	// keep closing: src/draw.c static-asserts it, and the runner reports what
	// is left over.
	assert.equal(t.headroom.run_bytes, t.headroom.run_cap * RUN_BYTES, 'the run array is run_cap x 14 B');
	// The fixture is the shape the font compiler emits (PP Neue Montreal Book):
	// font units at upm 1000. If a gate ever runs on a made-up grid, this is
	// where it says so.
	assert.equal(t.metrics.upm, 1000, 'fixture upm is the real face design grid');
	assert.equal(t.metrics.ascender, 958, 'fixture ascent is the real face ascent (font units)');
	assert.equal(t.metrics.descender, -242, 'fixture descent is the real face descent (font units)');
	// atlas_index is a position in the atlas descriptor's array, which is ordered
	// by ascending codepoint — so the fixture must be sorted the same way, or a
	// generated header would arrive needing a re-sort.
	const cps = t.metrics.glyphs.map((g) => g.cp);
	assert.deepEqual(cps, [...cps].sort((a, b) => a - b), 'the fixture glyphs are sorted by ascending codepoint');
	assert.deepEqual(
		t.metrics.glyphs.map((g) => g.atlas),
		cps.map((_, i) => i),
		'atlas_index follows the ascending-codepoint order'
	);
	assert.ok(
		t.headroom.headroom > 0,
		`lk_core + work + fb must still fit LK_CORE_ARENA_BYTES, headroom ${t.headroom.headroom}`
	);
	assert.equal(
		t.golden.hash,
		TEXT_GOLDEN_HASH,
		`the glyph-run golden moved (${t.golden.hash} != ${TEXT_GOLDEN_HASH}) — a position, an advance, the rounding rule or the run ABI changed; re-pin only after saying why`
	);
});

test('text-run-kerning: A+V advances by adv(A)+kern, a non-pair by the plain sum', { skip: TEXT_SKIP }, () => {
	const t = textReport();
	const kern = t.metrics.kerns.find((k) => k.l === 0x41 && k.r === 0x56);
	assert.ok(kern, 'the fixture must carry the A+V kern pair');
	assert.notEqual(kern.adv, 0, 'the A+V kern is a real adjustment');
	// em 200 of upm 1000 (the compiler's grid): the expected pixel advances,
	// derived here, not read
	// back from the runner.
	const advA = t.metrics.glyphs.find((g) => g.cp === 0x41).adv;
	const expectKerned = Math.trunc(((advA + kern.adv) * 200) / t.metrics.upm);
	const expectPlain = Math.trunc((advA * 200) / t.metrics.upm);
	assert.equal(t.kern.kerned, expectKerned, `V's pen after A is adv(A)+kern (${expectKerned} px)`);
	assert.equal(t.kern.nonpair_adv, expectPlain, `a non-pair advances by the plain sum (${expectPlain} px)`);
	assert.ok(t.kern.kerned < t.kern.nonpair_adv, 'the kern pulls the pair in, it does not push it out');
});

test('text-run-integer: positions are whole pixels inside the panel, and never wrap', { skip: TEXT_SKIP }, () => {
	const t = textReport();
	assert.equal(t.integer.golden.in_panel, 1, 'every golden run is inside 0..240 with flags 0 and em_q8 set');
	assert.equal(t.integer.golden.runs, 7, 'the golden case kept all 7 runs');
	// Off-panel placement: the backend clips, layout must not — and must not
	// wrap a position into a small positive number.
	const off = t.integer.offpanel;
	assert.equal(off.runs, 7, 'an off-panel placement still emits every run (no silent drop)');
	assert.equal(off.monotone, 1, 'off-panel x values are ordered and never negative');
	assert.equal(off.past_edge, 1, 'layout keeps the run past x=240 for the backend to clip');
	// The run cap is ALL OR NOTHING: past it, layout writes nothing at all
	// rather than a truncated line that would render as a plausible bug.
	assert.equal(t.overflow.runs, 0, 'a string past the run cap writes no runs');

	// §3's conversion, the overflow regression. The compiler's wide glyph (the
	// em dash, adv 1081 fu) at em 32 makes fu * (em_px << 16) = 2,267,021,312,
	// which does NOT fit int32 — an int32 implementation wraps and emits a
	// garbage pen. The 64-bit form truncates to 2,267,021 (34.592 px), so the
	// glyph after it sits exactly 34 whole pixels along. NOTE: the brief that
	// requested this case quoted px_q16 = 2267009; the prescribed formula gives
	// 2,267,021 (2267009 is 12 Q16-units lower, i.e. 0.00018 px), so this gate
	// pins the value the formula actually produces.
	assert.equal(t.emdash.num, 2267021312, 'the em-dash numerator is 2,267,021,312');
	assert.equal(t.emdash.overflows_int32, 1, 'that numerator exceeds INT32_MAX (2,147,483,647)');
	assert.equal(t.emdash.px_q16, 2267021, 'the 64-bit conversion truncates to px_q16 2,267,021');
	assert.equal(t.emdash.px, 34, 'px_q16 2,267,021 is 34 whole pixels');

	// A face with NO kern table (the real face keeps its pairs in GPOS) is a
	// pass-through: the advance is the plain sum, and a NULL array is never read.
	assert.equal(t.nokern.nkern, 0, 'the no-kern fixture really has no kernel pairs');
	assert.equal(t.nokern.adv, t.nokern.plain, 'with no kern table an advance is the plain sum');
});

test('text-run-rotate: rotation moves placement but not glyphs or advances', { skip: TEXT_SKIP }, () => {
	const t = textReport();
	assert.ok(t.rotate, 'runner must print a TROTATE line');
	assert.equal(t.rotate.runs, 7, 'a quarter turn keeps every run');
	assert.equal(t.rotate.same_indices, 1, 'rotation never changes a glyph index, em or colour');
	assert.equal(t.rotate.moved, 1, 'rotation DOES move the placement');
	assert.equal(t.rotate.advances_ok, 1, 'each advance survives the turn (within the table quantum)');
});

test('text-run-generation: relayout bumps the counter, reads do not', { skip: TEXT_SKIP }, () => {
	const t = textReport();
	assert.ok(t.gen, 'runner must print a TGEN line');
	assert.ok(t.gen.base > t.gen.bind, 'every layout between the bind and here bumped (one each)');
	assert.equal(t.gen.layout1, t.gen.base + 1, 'one relayout bumps exactly once');
	assert.equal(t.gen.reads, t.gen.layout1, 'eight reads of runs/count/gen left the counter alone');
	assert.equal(t.gen.layout2, t.gen.layout1 + 1, 'relaying the SAME string still bumps');
	assert.equal(t.gen.unbind, t.gen.layout2 + 1, 'an unbind bumps too: runs from the old table are stale');
	assert.equal(t.unbound.runs, 0, 'an unbound core lays out 0 runs (never a guess)');
});

test('text-run-parity: native and wasm produce byte-identical run arrays for one log', { skip: TEXT_SKIP }, () => {
	const t = textReport();
	assert.ok(t.logs.length >= 6, 'runner must replay its input log');
	assert.ok(t.metrics.glyphs.length > 0, 'the fixture metrics table was announced');

	const wasm = new WebAssembly.Instance(new WebAssembly.Module(readFileSync(wasmArtifact)), {}).exports;
	assert.equal(wasm.lk_wasm_init(), 1, 'wasm init carves the static arena');

	// Write the SAME table into linear memory: two flat record arrays the
	// bridge assembles into a font record, so no struct layout crosses the
	// boundary — only the 12 B glyph and 6 B kern strides, which src/text.c
	// static-asserts on both sides.
	const base = wasm.lk_wasm_heap_base();
	assert.equal(t.metrics.stride, GLYPH_BYTES, 'the runner transmits a 16 B glyph record');
	const glyphBytes = t.metrics.glyphs.length * GLYPH_BYTES;
	const kernBytes = t.metrics.kerns.length * 6;
	const need = base + glyphBytes + kernBytes + 1024;
	if (need > wasm.memory.buffer.byteLength) {
		wasm.memory.grow(Math.ceil((need - wasm.memory.buffer.byteLength) / 65536));
	}
	const dv = new DataView(wasm.memory.buffer);
	t.metrics.glyphs.forEach((g, i) => {
		const p = base + i * GLYPH_BYTES;
		dv.setUint16(p + 0, g.cp, true); // codepoint
		dv.setInt16(p + 2, g.adv, true); // adv_fu
		dv.setInt16(p + 4, g.bx, true); // bear_x_fu
		dv.setInt16(p + 6, g.by, true); // bear_y_fu
		dv.setUint8(p + 8, g.ax); // atlas_x
		dv.setUint8(p + 9, g.ay); // atlas_y
		dv.setUint8(p + 10, g.w); // w_px
		dv.setUint8(p + 11, g.h); // h_px
		dv.setUint16(p + 12, g.atlas, true); // atlas_index
		dv.setUint8(p + 14, g.fl); // flags
		dv.setUint8(p + 15, 0); // reserved
	});
	const glyphPtr = base;
	const kernPtr = base + glyphBytes;
	t.metrics.kerns.forEach((k, i) => {
		const p = kernPtr + i * 6;
		dv.setUint16(p, k.l, true);
		dv.setUint16(p + 2, k.r, true);
		dv.setInt16(p + 4, k.adv, true);
	});
	const strPtr = kernPtr + kernBytes;

	// A rejection binds nothing and never divides by a zero upm.
	assert.equal(wasm.lk_wasm_text_bind(glyphPtr, t.metrics.glyphs.length, kernPtr, t.metrics.kerns.length, 0, t.metrics.ascender, t.metrics.descender, t.metrics.pxrange, t.metrics.bake, t.metrics.linegap), -1, 'upm 0 refused');
	assert.equal(wasm.lk_wasm_text_bind(glyphPtr, t.metrics.glyphs.length, kernPtr, t.metrics.kerns.length, t.metrics.upm, t.metrics.ascender, t.metrics.descender, t.metrics.pxrange, 0, t.metrics.linegap), -1, 'bake_px 0 refused (the sampler divides by it)');
	assert.equal(wasm.lk_wasm_text_bind(glyphPtr, t.metrics.glyphs.length, kernPtr, t.metrics.kerns.length, t.metrics.upm, t.metrics.ascender, t.metrics.descender, t.metrics.pxrange, t.metrics.bake, t.metrics.linegap), 0, 'the fixture table binds');

	const gen0 = wasm.lk_wasm_text_gen();
	for (const step of t.logs) {
		const bytes = Buffer.from(step.str, 'hex');
		new Uint8Array(wasm.memory.buffer).set(bytes, strPtr);
		const n = wasm.lk_wasm_text_layout(strPtr, bytes.length, step.x, step.y, step.em, step.ang, step.col);
		assert.equal(n, step.runs, `step ${step.step}: wasm and native agree on the run count`);
		assert.equal(wasm.lk_wasm_runs_count(), step.runs, `step ${step.step}: the count getter agrees`);
		const ptr = wasm.lk_wasm_runs_ptr();
		assert.ok(ptr > 0, `step ${step.step}: the run array has an address in linear memory`);
		const got = Buffer.from(new Uint8Array(wasm.memory.buffer, ptr, step.runs * RUN_BYTES)).toString('hex');
		assert.equal(got, step.bytes, `step ${step.step}: run bytes are byte-identical native vs wasm`);
	}
	assert.equal(wasm.lk_wasm_text_gen(), gen0 + t.logs.length, 'each wasm layout bumped the generation once');
	assert.equal(wasm.lk_wasm_runs_count(), t.logs[t.logs.length - 1].runs, 'the count is the last step\'s');

	// The region past `__heap_base` is host memory, and the run array is
	// inside the module's own state: writing a table above the base must not
	// have moved a run byte.
	assert.ok(wasm.lk_wasm_runs_ptr() < base, 'runs live inside core state, below the host heap');

	// The STYLED entry (GLYPH_RUN §2.6): four scalars, never a struct across the
	// ABI. A zero style must be the plain entry byte for byte, and tracking must
	// change the run array — otherwise the export is dead weight the dead-strip
	// gate would happily pass.
	{
		const bytes = Buffer.from(t.logs[0].str, 'hex');
		new Uint8Array(wasm.memory.buffer).set(bytes, strPtr);
		// The reference: log step 0 through the PLAIN entry (the loop above left
		// the last step's runs in the array).
		wasm.lk_wasm_text_layout(strPtr, bytes.length, t.logs[0].x, t.logs[0].y, t.logs[0].em, t.logs[0].ang, t.logs[0].col);
		const plainRuns = Buffer.from(
			new Uint8Array(wasm.memory.buffer, wasm.lk_wasm_runs_ptr(), t.logs[0].runs * RUN_BYTES)
		).toString('hex');
		assert.equal(
			wasm.lk_wasm_text_layout_styled(strPtr, bytes.length, t.logs[0].x, t.logs[0].y, t.logs[0].em, t.logs[0].ang, t.logs[0].col, 0, 0, 0, 0),
			t.logs[0].runs,
			'a zero style lays out the same number of runs'
		);
		const zeroStyled = Buffer.from(
			new Uint8Array(wasm.memory.buffer, wasm.lk_wasm_runs_ptr(), t.logs[0].runs * RUN_BYTES)
		).toString('hex');
		assert.equal(zeroStyled, plainRuns, 'a zero style is the plain entry, byte for byte');
		assert.equal(
			wasm.lk_wasm_text_layout_styled(strPtr, bytes.length, t.logs[0].x, t.logs[0].y, t.logs[0].em, t.logs[0].ang, t.logs[0].col, 64, 0, 0, 0),
			t.logs[0].runs,
			'tracking keeps the run count'
		);
		const tracked = Buffer.from(
			new Uint8Array(wasm.memory.buffer, wasm.lk_wasm_runs_ptr(), t.logs[0].runs * RUN_BYTES)
		).toString('hex');
		assert.notEqual(tracked, plainRuns, 'tracking moves the runs (it is not a no-op)');
		// Refusals, not truncations: a style value the C struct cannot hold.
		assert.equal(wasm.lk_wasm_text_layout_styled(strPtr, bytes.length, 12, 180, 32, 0, 3, 70000, 0, 0, 0), 0, 'tracking_q8 70000 refused');
		assert.equal(wasm.lk_wasm_text_layout_styled(strPtr, bytes.length, 12, 180, 32, 0, 3, 0, 0, 3, 0), 0, 'align 3 refused');
	}
});

// ── The sampler: pixels, not runs (docs/GLYPH_RUN.md §1.1) ────────────────
// text-run-parity proves the RUN array is identical native vs wasm. This gate
// proves the PIXELS are: the same metrics, the same atlas bytes and the same
// draw produce a byte-identical working plane on both. If a float sneaks into
// the scale, if a second sincos table appears, or if the sampler rounds
// differently per target, this is the gate that goes red — the run array would
// still match.
//
// The atlas is SYNTHETIC and generated from one formula on both sides
// (tests/test_text_raster.c documents it): the real 232x232 atlas is 161 KB of
// licence-encumbered baked data that a clean checkout does not have, and a
// gate that needs a font is not a gate. `A(x, y) = (x*16 + y*3 + 7) & 0xFF`,
// all three channels, 32x32, row-major, top-down.
const RASTER_ATLAS_W = 32;
const RASTER_ATLAS_H = 32;
const RASTER_TEXT = 'LEAF S';
// tests/scenes_expect.c, row `text_raster_golden` — the same row the C gate
// text-raster-golden prints, so the two halves cannot hold different numbers.
const RASTER_FRAME = expectFrame('text_raster_golden');

function syntheticAtlasValue(x, y) {
	return (x * 16 + y * 3 + 7) & 0xff;
}

// The synthetic face of tests/test_text_raster.c, sorted by codepoint (the
// layout binary search requires it): cp, adv, bear_x, bear_y, ax, ay, w, h,
// atlas, flags.
const RASTER_GLYPHS = [
	[0x0020, 500, 0, 0, 0, 0, 0, 0, 0, 0], // space: no ink
	[0x0041, 500, 0, -250, 0, 8, 8, 8, 1, 1], // A
	[0x0045, 500, 0, -250, 8, 0, 8, 8, 2, 1], // E
	[0x0046, 500, 0, -250, 8, 8, 8, 8, 3, 1], // F
	[0x004C, 500, 0, -250, 0, 0, 8, 8, 4, 1], // L
	[0x004F, 500, 0, -250, 0, 0, 8, 8, 5, 1], // O (cell 0 again)
	[0x0053, 500, 0, -250, 8, 0, 8, 8, 6, 1] // S (cell 1 again)
];
const RASTER_FACE = { upm: 1000, ascender: 958, descender: -242, pxrange: 1024, bake: 32, linegap: 0 };

test('text-raster-determinism: native and wasm rasterise one draw to identical pixels', { skip: TEXT_SKIP }, () => {
	const out = runRasterGate('text-raster-determinism');
	const m = out.match(/TRDET frame=(0x[0-9a-f]{16})/);
	assert.ok(m, 'the native raster gate must print its frame hash');
	assert.equal(m[1], RASTER_FRAME, 'the pinned native frame hash moved');
	assert.match(out, /text-raster-determinism: PASS/, 'the native half must pass on its own');

	const wasm = new WebAssembly.Instance(new WebAssembly.Module(readFileSync(wasmArtifact)), {}).exports;
	assert.equal(wasm.lk_wasm_init(), 1, 'wasm init carves the static arena');

	// Scratch space above the core's own state (lk_wasm_heap_base is the first
	// writable byte past it).
	let base = wasm.lk_wasm_heap_base();
	const atlasBytes = RASTER_ATLAS_W * RASTER_ATLAS_H * 3;
	const glyphBytes = RASTER_GLYPHS.length * GLYPH_BYTES;
	const need = base + atlasBytes + glyphBytes + 1024;
	if (need > wasm.memory.buffer.byteLength) {
		wasm.memory.grow(Math.ceil((need - wasm.memory.buffer.byteLength) / 65536));
	}
	let dv = new DataView(wasm.memory.buffer);
	let bytes = new Uint8Array(wasm.memory.buffer);

	// The atlas: one formula, three channels, row-major, top-down.
	for (let y = 0; y < RASTER_ATLAS_H; y++) {
		for (let x = 0; x < RASTER_ATLAS_W; x++) {
			// red/green carry v, blue is 255: median(v, v, 255) == v, so the
			// expected coverage stays derivable while median and mean are
			// different pictures (a swap is caught, see the C fixture's note).
			const v = syntheticAtlasValue(x, y);
			const p = base + (y * RASTER_ATLAS_W + x) * 3;
			bytes[p] = v;
			bytes[p + 1] = v;
			bytes[p + 2] = 255;
		}
	}
	const atlasPtr = base;
	const glyphPtr = base + atlasBytes;

	// The 16 B records, field by field (the offsets lk_text_metrics.h asserts).
	RASTER_GLYPHS.forEach((g, i) => {
		const p = glyphPtr + i * GLYPH_BYTES;
		dv.setUint16(p + 0, g[0], true); // codepoint
		dv.setInt16(p + 2, g[1], true); // adv_fu
		dv.setInt16(p + 4, g[2], true); // bear_x_fu
		dv.setInt16(p + 6, g[3], true); // bear_y_fu
		dv.setUint8(p + 8, g[4]); // atlas_x
		dv.setUint8(p + 9, g[5]); // atlas_y
		dv.setUint8(p + 10, g[6]); // w_px
		dv.setUint8(p + 11, g[7]); // h_px
		dv.setUint16(p + 12, g[8], true); // atlas_index
		dv.setUint8(p + 14, g[9]); // flags
		dv.setUint8(p + 15, 0); // reserved
	});

	assert.equal(
		wasm.lk_wasm_text_bind(glyphPtr, RASTER_GLYPHS.length, 0, 0, RASTER_FACE.upm, RASTER_FACE.ascender, RASTER_FACE.descender, RASTER_FACE.pxrange, RASTER_FACE.bake, RASTER_FACE.linegap),
		0,
		'the synthetic table binds'
	);
	// An atlas smaller than one baked em is refused, and a refusal binds nothing.
	assert.equal(wasm.lk_wasm_atlas_bind(atlasPtr, 8, 8), -1, 'an extent below bake_px is refused');
	assert.equal(wasm.lk_wasm_atlas_bind(atlasPtr, RASTER_ATLAS_W, RASTER_ATLAS_H), 0, 'the 32x32 plane binds');

	// The native gate starts from a ZEROED working plane (its fixtures clear
	// it); the module starts with lk_init's backdrop wash. Same start.
	const workPtr = wasm.lk_wasm_work();
	const workLen = wasm.lk_wasm_work_len();
	assert.equal(workLen, 240 * 240 * 3, 'the working plane is 240x240 RGB888');
	bytes.fill(0, workPtr, workPtr + workLen);

	const strPtr = glyphPtr + glyphBytes;
	const text = Buffer.from(RASTER_TEXT, 'utf8');
	bytes.set(text, strPtr);
	const drawn = wasm.lk_wasm_text_draw(strPtr, text.length, 30, 120, 32, 0, 0);
	// "LEAF S" is 6 characters: the SPACE is a run with flags bit0 clear, so
	// the sampler draws nothing for it and it is not counted as drawn.
	assert.equal(drawn, RASTER_TEXT.length - 1, 'five inked glyphs draw (the space has no ink)');

	// FNV-1a 64 over the plane — the same function the C side uses.
	const plane = new Uint8Array(wasm.memory.buffer, workPtr, workLen);
	let h = 14695981039346656037n;
	const prime = 1099511628211n;
	const mask = (1n << 64n) - 1n;
	for (let i = 0; i < workLen; i++) {
		h = ((h ^ BigInt(plane[i])) * prime) & mask;
	}
	const wasmFrame = '0x' + h.toString(16).padStart(16, '0');
	assert.equal(wasmFrame, RASTER_FRAME, `wasm and native disagree on the pixels (${wasmFrame} != ${RASTER_FRAME})`);
	// And the drawn pixels are not a blank frame (a hash of zeros would match
	// trivially if both sides refused to draw).
	assert.notEqual(wasmFrame, fnvZeroHash(workLen), 'the golden draw actually inked pixels');
});

// FNV-1a of a zero plane, computed here so "no ink" cannot pass as a match.
function fnvZeroHash(n) {
	let h = 14695981039346656037n;
	const prime = 1099511628211n;
	const mask = (1n << 64n) - 1n;
	for (let i = 0; i < n; i++) h = (h * prime) & mask;
	return '0x' + h.toString(16).padStart(16, '0');
}

// ── The drop shadow (v0.10.0): native == wasm pixels ──────────────────────
// text-shadow-offset/spread/ramp prove the shadow's SHAPE on the host. This is
// the cross-backend gate: the same synthetic face, the same atlas formula and
// the same shadowed draw must produce a byte-identical working plane in the
// module, and the shadow-OFF path must still be the pre-shadow golden. It is
// the one gate that would catch a float (or a second sincos table) sneaking
// into the shadow's offset or ramp.
// tests/scenes_expect.c, row `text_raster_shadow_frame` (SCE_CORRECT).
const RASTER_SHADOW_FRAME = expectFrame('text_raster_shadow_frame');

// The shadow the C gate's text-shadow-determinism draws: a diagonal offset
// (8192 = 45 degrees), grow, blur, partial opacity and the accent token — one
// value in every field, so a field the module ignored would show up here.
const RASTER_SHADOW = { enable: 1, angle: 8192, distance: 4 * 256, blur: 256, grow: 128, opacity: 200, colour: 2 };

function fnvPlane(plane) {
	let h = 14695981039346656037n;
	const prime = 1099511628211n;
	const mask = (1n << 64n) - 1n;
	for (let i = 0; i < plane.length; i++) h = ((h ^ BigInt(plane[i])) * prime) & mask;
	return '0x' + h.toString(16).padStart(16, '0');
}

test('text-shadow-determinism: native and wasm rasterise one shadowed draw to identical pixels', { skip: TEXT_SKIP }, () => {
	const out = runRasterGate('text-shadow-determinism');
	const m = out.match(/TRSHADOW frame=(0x[0-9a-f]{16})/);
	assert.ok(m, 'the native shadow gate must print its frame hash');
	assert.equal(m[1], RASTER_SHADOW_FRAME, 'the pinned native shadow frame moved');
	assert.match(out, /text-shadow-determinism: PASS/, 'the native half must pass on its own');

	const wasm = new WebAssembly.Instance(new WebAssembly.Module(readFileSync(wasmArtifact)), {}).exports;
	assert.equal(wasm.lk_wasm_init(), 1, 'wasm init carves the static arena');

	// Scratch above the core's own state (lk_wasm_heap_base).
	const base = wasm.lk_wasm_heap_base();
	const atlasBytes = RASTER_ATLAS_W * RASTER_ATLAS_H * 3;
	const glyphBytes = RASTER_GLYPHS.length * GLYPH_BYTES;
	const need = base + atlasBytes + glyphBytes + 1024;
	if (need > wasm.memory.buffer.byteLength) {
		wasm.memory.grow(Math.ceil((need - wasm.memory.buffer.byteLength) / 65536));
	}
	const dv = new DataView(wasm.memory.buffer);
	const bytes = new Uint8Array(wasm.memory.buffer);
	for (let y = 0; y < RASTER_ATLAS_H; y++) {
		for (let x = 0; x < RASTER_ATLAS_W; x++) {
			const v = syntheticAtlasValue(x, y);
			const p = base + (y * RASTER_ATLAS_W + x) * 3;
			bytes[p] = v;
			bytes[p + 1] = v;
			bytes[p + 2] = 255;
		}
	}
	const atlasPtr = base;
	const glyphPtr = base + atlasBytes;
	RASTER_GLYPHS.forEach((g, i) => {
		const p = glyphPtr + i * GLYPH_BYTES;
		dv.setUint16(p + 0, g[0], true);
		dv.setInt16(p + 2, g[1], true);
		dv.setInt16(p + 4, g[2], true);
		dv.setInt16(p + 6, g[3], true);
		dv.setUint8(p + 8, g[4]);
		dv.setUint8(p + 9, g[5]);
		dv.setUint8(p + 10, g[6]);
		dv.setUint8(p + 11, g[7]);
		dv.setUint16(p + 12, g[8], true);
		dv.setUint8(p + 14, g[9]);
		dv.setUint8(p + 15, 0);
	});
	assert.equal(
		wasm.lk_wasm_text_bind(glyphPtr, RASTER_GLYPHS.length, 0, 0, RASTER_FACE.upm, RASTER_FACE.ascender, RASTER_FACE.descender, RASTER_FACE.pxrange, RASTER_FACE.bake, RASTER_FACE.linegap),
		0,
		'the synthetic table binds'
	);
	assert.equal(wasm.lk_wasm_atlas_bind(atlasPtr, RASTER_ATLAS_W, RASTER_ATLAS_H), 0, 'the 32x32 plane binds');

	const workPtr = wasm.lk_wasm_work();
	const workLen = wasm.lk_wasm_work_len();
	const strPtr = glyphPtr + glyphBytes;
	const text = Buffer.from(RASTER_TEXT, 'utf8');
	bytes.set(text, strPtr);

	// The record is SCALARS on the wire, and its readback is the module's own
	// value — the page never mirrors it.
	assert.equal(
		wasm.lk_wasm_text_shadow_set(RASTER_SHADOW.enable, RASTER_SHADOW.angle, RASTER_SHADOW.distance, RASTER_SHADOW.blur, RASTER_SHADOW.grow, RASTER_SHADOW.opacity, RASTER_SHADOW.colour),
		0,
		'the shadow record is set from scalars'
	);
	const FIELDS = ['enable', 'angle', 'distance', 'blur', 'grow', 'opacity', 'colour'];
	FIELDS.forEach((name, i) => {
		assert.equal(wasm.lk_wasm_text_shadow_get(i), RASTER_SHADOW[name], `readback field ${i} (${name}) is the value that was set`);
	});
	assert.equal(wasm.lk_wasm_text_shadow_get(7), -1, 'an unknown field is -1, never a plausible number');
	// RANGES ARE REFUSALS: a value the record cannot hold leaves it untouched.
	assert.equal(wasm.lk_wasm_text_shadow_set(1, 70000, 0, 0, 0, 255, 0), -1, 'angle 70000 refused');
	assert.equal(wasm.lk_wasm_text_shadow_set(1, 0, 40000, 0, 0, 255, 0), -1, 'distance 40000 refused');
	assert.equal(wasm.lk_wasm_text_shadow_set(1, 0, 0, 0, 0, 300, 0), -1, 'opacity 300 refused');
	assert.equal(wasm.lk_wasm_text_shadow_get(1), RASTER_SHADOW.angle, 'a refusal left the record intact');

	// Shadow OFF first: the module must reproduce the PRE-SHADOW golden through
	// the shadowed entry (the "off is byte-identical" claim, on the other side).
	bytes.fill(0, workPtr, workPtr + workLen);
	assert.equal(
		wasm.lk_wasm_text_shadow_set(0, 0, 0, 0, 0, 0, 0),
		0,
		'shadow off'
	);
	assert.equal(wasm.lk_wasm_text_draw_shadowed(strPtr, text.length, 30, 120, 32, 0, 0, 0, 0, 0, 0), RASTER_TEXT.length - 1, 'five inked glyphs draw');
	const offFrame = fnvPlane(new Uint8Array(wasm.memory.buffer, workPtr, workLen));
	assert.equal(offFrame, RASTER_FRAME, 'shadow off in wasm is the pre-shadow native golden');

	// And the shadowed draw matches the native one, byte for byte.
	assert.equal(
		wasm.lk_wasm_text_shadow_set(RASTER_SHADOW.enable, RASTER_SHADOW.angle, RASTER_SHADOW.distance, RASTER_SHADOW.blur, RASTER_SHADOW.grow, RASTER_SHADOW.opacity, RASTER_SHADOW.colour),
		0,
		'shadow armed'
	);
	bytes.fill(0, workPtr, workPtr + workLen);
	assert.equal(wasm.lk_wasm_text_draw_shadowed(strPtr, text.length, 30, 120, 32, 0, 0, 0, 0, 0, 0), RASTER_TEXT.length - 1, 'the shadowed draw still returns the GLYPH runs drawn');
	const wasmFrame = fnvPlane(new Uint8Array(wasm.memory.buffer, workPtr, workLen));
	assert.equal(wasmFrame, RASTER_SHADOW_FRAME, `wasm and native disagree on the shadowed pixels (${wasmFrame} != ${RASTER_SHADOW_FRAME})`);
	assert.notEqual(wasmFrame, offFrame, 'the shadow changes the plane (the gate has teeth)');

	// The radial labels' shadow is a state write on the DEVICE's own record, so
	// the next frame the ring draws carries it. Off is the default, which is
	// why the polar goldens are untouched (radial-shadow-off-golden pins them).
	assert.equal(wasm.lk_wasm_radial_shadow_get(0), 0, 'the radial shadow starts OFF');
	assert.equal(wasm.lk_wasm_radial_shadow(1, 8192, 512, 256, 128, 200, 2), 0, 'the radial shadow is armed');
	assert.equal(wasm.lk_wasm_radial_shadow_get(0), 1, 'and reads back armed');
	assert.equal(wasm.lk_wasm_radial_shadow_get(2), 512, 'its distance reads back');
	assert.equal(wasm.lk_wasm_radial_shadow(1, -1, 0, 0, 0, 255, 0), -1, 'a negative angle is refused');
	assert.equal(wasm.lk_wasm_radial_shadow(0, 0, 0, 0, 0, 0, 0), 0, 'and it can be turned off again');
	assert.equal(wasm.lk_wasm_radial_shadow_get(0), 0, 'off reads back off');
});

// ── PLAYING text rows (T2 text layer, src/layers.c lk_layer_text) ─────────
// With no face bound the layer draws nothing (the unbound frame is the
// committed golden, byte for byte); with the baked Book face + atlas bound
// it draws the transport state row (PLAYING/PAUSED, label step, top-left lobe)
// and the unified band time (elapsed/total X:XX/X:XX at the 65-degree status
// arc, 11 px CENTRE, src/screens/layout.c; `--:--` while the element has
// reported no duration) in the INK role's slot. This gate binds the REAL artefacts the provenance
// gate pins (fonts/ppneuemontreal-book) on the PUBLISHED module and proves
// the same claims the native gate proves with its synthetic face: ink appears,
// it follows the transport bit, text stays in the annulus band 88 < r < 118
// clear of the quadrant glyphs, text stays NEUTRAL, and the deleted
// bottom-right tab inks nothing.
const TEXT_BOOK_DIR = join(root, 'fonts', 'ppneuemontreal-book');
// Pinned on the first bound run (like every golden here): the bound PLAYING
// frame with the real face. Re-pinned for the status relocation (the BACK
// HIGH hint moved from the hub line to the 65-degree band arc; the state
// and time rows did not move): NOWPLAY 0xec08725a4d5c23e0 (was
// 0x7d5dd48422362f9b). Re-pinned 2026-11-08 for the element's time (the
// bottom-left normalised row became the bottom-right ELEMENT row on its
// translucent tab, total `--:--` until the element reports one): NOWPLAY
// 0xa42c788f927ab44f, PAUSED 0x0680c37a542e2ba1, CD_HOVER 0x3f0124cdbaf6e586,
// CD_SPIN 0x7f08b84cca41ad24. Re-pin only for a deliberate text change, and
// say which row moved.
//
// ── RE-PINNED for the context arc (af63570), and NOT ONE ROW MOVED ─────────
// These four moved while af63570 made the status band start its arc at the
// page's DECLARED `arc` (src/screens/layout.c, by way of the six page
// readers in src/layers.c) instead of at `c->volume`. PLAYING declares
// LK_ARC_SEEK, so the same annulus slot now paints the seek arc where it
// painted volume. Measured by differencing the bound NOWPLAY frame the pin
// itself produces against the one this source produces (240x240 RGB222):
//   NOWPLAY 0xa42c788f927ab44f -> 0x0c168d3ffd4cac8d
//   PAUSED  0x0680c37a542e2ba1 -> 0x10dc90ee63017def
//   CD_SPIN 0x7f08b84cca41ad24 -> 0x63c2812eaf884192
//   CD_HOVER 0x3f0124cdbaf6e586   UNCHANGED — and that is the control, not a
//            coincidence: CD_HOVER's seek arc was already on screen under
//            LK_PARAM_TICKS, which is the same reason af63570's own message
//            records `cd_hover ... 0 B` while moving `cd_spin` by 269 B.
// EXACTLY 350 BYTES differ, every one of them in the annulus r 115.39..117.61
// (x 127..237, y 3..121 — the upper-right arc), and ZERO bytes differ outside
// r 115..118, at y >= 203 (the time tab), or anywhere the state row inks. The
// two text rows, the tab and the plate are byte-identical; what this pin
// actually owns is the WHOLE frame, so it moved with the arc it also pins.
// Re-pinned 2026-11-10, the cause is af63570: the constant block above is the
// list of deliberate moves, and this was one that the native goldens took
// (tests/test_core.c, tests/test_frame_golden.c) while these four did not.
const TEXT_BOUND_NOWPLAY = expectFrame('bound_nowplay_book');
// PAUSED 0x10dc90ee63017def (was 0x0680c37a542e2ba1), CD_HOVER
// 0x3f0124cdbaf6e586 (unchanged), CD_SPIN 0x63c2812eaf884192 (was
// 0x7f08b84cca41ad24): the context arc, not a row — see the note above.
//
// RE-PINNED 2026-11-10 FOR THE FULL-TURN RING, and only the two frames whose
// page has a NON-ZERO declared parameter at the moment they are drawn: cd_hover
// and cd_spin are PLAYING with a live scrub seek, so their arc grew from
// `seek/510` of a turn to `seek/255` and the whole frame moved with it.
//   CD_HOVER 0x3f0124cdbaf6e586 -> 0xf448f3ef1b543d91
//   CD_SPIN  0x63c2812eaf884192 -> 0x5f2be79a3209716d
// NOWPLAY and PAUSED DO NOT MOVE (0x0c168d3ffd4cac8d / 0x10dc90ee63017def),
// and that is the confinement control, not luck: both are PLAYING with seek 0,
// where `param > 0` is false and no arc is drawn at all. Every differing byte in
// the two that moved sits in the annulus r 115..118 around (120,120), 0 B
// outside r 120; the rows, the tab, the plate and the glyph boxes are
// byte-identical, which the annulus analysis in the test itself re-checks.
//
// RE-PINNED 2026-11-10 FOR THE PLACEHOLDER'S REMOVAL, and this time all four
// move — including NOWPLAY and PAUSED, which the note above had as the
// confinement control. That note's control was about the VALUE arc (seek 0
// draws none); the frame still carried the battery's hollow UNKNOWN quarter
// arc, because PLAYING declares an arc and no host ever sends LK_EV_POWER.
// layout.c no longer draws it, so the pin is the frame with that arc gone:
//   NOWPLAY  0x0c168d3ffd4cac8d -> 0x5cc6795805f460e8
//   PAUSED   0x10dc90ee63017def -> 0xfd23b62e23b9ae7a
//   CD_HOVER 0xf448f3ef1b543d91 -> 0x6cd1256aa1e36538
//   CD_SPIN  0x5f2be79a3209716d -> 0xa0ed0b9ca51ad804
// The ROWS are untouched: the two property tests beside these pins (the
// state row's extent, PAUSED ending left of PLAYING) still pass unmodified.
const TEXT_BOUND_PAUSED = expectFrame('bound_paused_book');
const TEXT_BOUND_CD_HOVER = expectFrame('bound_cd_hover_book');
const TEXT_BOUND_CD_SPIN = expectFrame('bound_cd_spin_book');

function textBookFace() {
	const src = readFileSync(join(TEXT_BOOK_DIR, 'sepia_metrics.h'), 'utf8');
	const nglyph = Number(src.match(/sepia_glyphs_ppneuemontreal_book\[(\d+)\]/)[1]);
	const nkern = Number(src.match(/sepia_kern_ppneuemontreal_book\[(\d+)\]/)[1]);
	const face = src.match(/sepia_font_ppneuemontreal_book = \{[\s\S]*?(\d+), (\d+),[\s\S]*?(\d+),[\s\S]*?(-?\d+), (-?\d+), (-?\d+),[\s\S]*?(\d+),[\s\S]*?(\d+),/);
	assert.ok(face, 'the header carries the face block');
	assert.equal(Number(face[1]), nglyph, 'face glyph count matches its table');
	assert.equal(Number(face[2]), nkern, 'face kern count matches its table');
	const glyphs = [];
	const kerns = [];
	for (const m of src.matchAll(/^\s*\{([^}]*)\}/gm)) {
		const nums = m[1].split(',').map((s) => s.trim()).filter((s) => s.length > 0);
		if (nums.length === 11 && /^0x/.test(nums[0])) {
			glyphs.push(nums.map((t) => (/^0x/i.test(t) ? parseInt(t, 16) : parseInt(t, 10))));
		} else if (nums.length === 3 && /^0x/.test(nums[0]) && /^0x/.test(nums[1])) {
			kerns.push(nums.map((t) => (/^0x/i.test(t) ? parseInt(t, 16) : parseInt(t, 10))));
		}
	}
	assert.equal(glyphs.length, nglyph, 'the header carries its glyph count');
	assert.equal(kerns.length, nkern, 'the header carries its kern count');
	// Face scalars (the block under the tables): the bake the sampler divides
	// by. Read from the header, never restated — a rebake fails the
	// provenance gate first, so these are identity, not drift.
	return { glyphs, kerns, upm: Number(face[3]), ascender: Number(face[4]), descender: Number(face[5]), linegap: Number(face[6]), pxrange: Number(face[7]), bake: Number(face[8]) };
}

function textBindBook(wasm) {
	const face = textBookFace();
	const atlas = readFileSync(join(TEXT_BOOK_DIR, 'atlas.rgb'));
	assert.equal(atlas.length, 232 * 232 * 3, 'atlas.rgb is 232x232 8-bit RGB, no header');
	const base = wasm.lk_wasm_heap_base();
	const glyphBytes = face.glyphs.length * 16;
	const kernBytes = face.kerns.length * 6;
	const need = base + atlas.length + glyphBytes + kernBytes + 64;
	if (need > wasm.memory.buffer.byteLength) {
		wasm.memory.grow(Math.ceil((need - wasm.memory.buffer.byteLength) / 65536));
	}
	const dv = new DataView(wasm.memory.buffer);
	const bytes = new Uint8Array(wasm.memory.buffer);
	bytes.set(atlas, base);
	const glyphPtr = base + atlas.length;
	face.glyphs.forEach((g, i) => {
		const p = glyphPtr + i * 16;
		dv.setUint16(p + 0, g[0], true);
		dv.setInt16(p + 2, g[1], true);
		dv.setInt16(p + 4, g[2], true);
		dv.setInt16(p + 6, g[3], true);
		dv.setUint8(p + 8, g[4]);
		dv.setUint8(p + 9, g[5]);
		dv.setUint8(p + 10, g[6]);
		dv.setUint8(p + 11, g[7]);
		dv.setUint16(p + 12, g[8], true);
		dv.setUint8(p + 14, g[9]);
		dv.setUint8(p + 15, g[10]);
	});
	const kernPtr = glyphPtr + glyphBytes;
	face.kerns.forEach((k, i) => {
		const p = kernPtr + i * 6;
		dv.setUint16(p, k[0], true);
		dv.setUint16(p + 2, k[1], true);
		dv.setInt16(p + 4, k[2], true);
	});
	assert.equal(
		wasm.lk_wasm_text_bind(glyphPtr, face.glyphs.length, kernPtr, face.kerns.length, face.upm, face.ascender, face.descender, face.pxrange, face.bake, face.linegap),
		0,
		'the baked Book face binds'
	);
	assert.equal(wasm.lk_wasm_atlas_bind(base, 232, 232), 0, 'the baked atlas binds');
}

function textWasmHash(wasm) {
	const lo = BigInt(wasm.lk_wasm_hash_lo() >>> 0);
	const hi = BigInt(wasm.lk_wasm_hash_hi() >>> 0);
	return '0x' + ((hi << 32n) | lo).toString(16).padStart(16, '0');
}

function textWasmFrame(wasm) {
	const off = wasm.lk_wasm_frame();
	assert.equal(wasm.lk_wasm_frame_len(), 240 * 240, 'one 240x240 RGB222 frame');
	return new Uint8Array(wasm.memory.buffer.slice(off, off + 240 * 240));
}

const TEXT_EV = { TAP: 2, LONGPRESS: 3 };
const textIdle = (n) => Array.from({ length: n }, () => null);
const textEv = (type, a = 0, b = 0, c = 0) => ({ type, a, b, c });
// mirrors scenes_core.c's nowplay tick-for-tick (see leafos-wasm-parity).
const TEXT_NOWPLAY_LOG = [
	textEv(TEXT_EV.TAP, 1),
	...textIdle(35),
	textEv(TEXT_EV.TAP, 1),
	...textIdle(40)
];

function textRunLog(wasm, log) {
	for (const step of log) {
		if (step !== null) wasm.lk_wasm_event(step.type, step.a, step.b, step.c);
		wasm.lk_wasm_tick();
	}
}

// Init, then bind: init wipes the binding (the record names the previous
// session's page), so the order is load-bearing, never incidental.
function textInitBind(wasm) {
	assert.equal(wasm.lk_wasm_init(), 1, 'wasm init carves the static arena');
	textBindBook(wasm);
}

// The four quadrant glyph boxes layers.c paints with line primitives (the
// same coordinates the native gate uses): row ink must clear all four.
function textInGlyphBox(x, y) {
	if (x >= 109 && x <= 131 && y >= 14 && y <= 27) return true;
	if (x >= 110 && x <= 130 && y >= 212 && y <= 232) return true;
	if (x >= 210 && x <= 230 && y >= 110 && y <= 130) return true;
	if (x >= 10 && x <= 30 && y >= 110 && y <= 130) return true;
	return false;
}

// Partition the bound-vs-unbound diff: hub pixels (r < 88) against annulus
// pixels (the state row plus the relocated hint and the unified band time).
// The hint used to ink the hub (the pre-existing BACK HIGH line); it now
// rides the 65-degree band arc, so the hub diff must be EMPTY and the band
// confinement below covers the hint with the row and the time. The deleted
// time tab's rect (x 132..184, y 203..220) is counted separately as a
// NEGATIVE: the tab is gone (the elapsed/total time is the band's string,
// src/screens/layout.c), so that rect must ink NOTHING. Returns the annulus
// set with per-pixel r2; throws on any violation.
function textAnalyseDiff(bound, unbound, tag) {
	const ann = [];
	let hub = 0;
	let tab = 0;
	let minr2 = Infinity;
	let maxr2 = -Infinity;
	let minx = 999;
	let maxx = -1;
	let miny = 999;
	let maxy = -1;
	let bright = 0;
	for (let y = 0; y < 240; y++) {
		for (let x = 0; x < 240; x++) {
			const pb = bound[y * 240 + x];
			if (pb === unbound[y * 240 + x]) continue;
			const dx = x - 120;
			const dy = y - 120;
			const r2 = dx * dx + dy * dy;
			if (r2 < 88 * 88) {
				hub++;
				continue;
			}
			const r = (pb >> 4) & 3;
			const g = (pb >> 2) & 3;
			const b = pb & 3;
			assert.ok(!textInGlyphBox(x, y), `${tag}: row pixel (${x},${y}) lands in a quadrant glyph box`);
			// The deleted time tab's rect: counted, asserted empty below.
			if (x >= 132 && x <= 184 && y >= 203 && y <= 220) {
				tab++;
			} else {
				assert.ok(r2 > 88 * 88 && r2 < 118 * 118, `${tag}: row pixel (${x},${y}) leaves the 88..118 band`);
				assert.equal(r, g, `${tag}: row pixel (${x},${y}) is not NEUTRAL (r!=g)`);
				assert.equal(g, b, `${tag}: row pixel (${x},${y}) is not NEUTRAL (g!=b)`);
			}
			if (r === 3 || g === 3 || b === 3) bright++;
			ann.push({ x, y, r2 });
			if (r2 < minr2) minr2 = r2;
			if (r2 > maxr2) maxr2 = r2;
			if (x < minx) minx = x;
			if (x > maxx) maxx = x;
			if (y < miny) miny = y;
			if (y > maxy) maxy = y;
		}
	}
	assert.ok(ann.length > 0, `${tag}: a bound face inks the annulus (the rows draw)`);
	assert.equal(hub, 0, `${tag}: the hub carries no status ink (the hint left the centre for the band)`);
	assert.equal(tab, 0, `${tag}: the deleted time tab inks nothing (the time is the band's)`);
	console.log(`${tag}: annulus=${ann.length} hub=${hub} tab=${tab} bright=${bright} x=[${minx},${maxx}] y=[${miny},${maxy}] r=[${Math.sqrt(minr2).toFixed(2)},${Math.sqrt(maxr2).toFixed(2)}]`);
	return ann;
}

// ── THE DESIGN PINS, each its own test so the switch is COUNTED ───────────
// node --test's skip primitive is per TEST, and its summary counts what it
// skipped (`﹣ <name>` rows plus `ℹ skipped N`). A pin wrapped inside a passing
// test is invisible to that count, which is what buried the previous attempt.
// The PROPERTIES that live beside these pins (textAnalyseDiff's band/hub/tab
// rules, the notEqual "ink appears" checks, PAUSED ending left of PLAYING)
// stay in the tests above and below, enforced in every mode.
test('text-playing: unbound PLAYING is the committed frame', { skip: designSkipFor(['nowplay']) }, () => {
	const wasm = new WebAssembly.Instance(new WebAssembly.Module(readFileSync(wasmArtifact)), {}).exports;
	assert.equal(wasm.lk_wasm_init(), 1, 'wasm init carves the static arena');
	textRunLog(wasm, TEXT_NOWPLAY_LOG);
	assert.equal(textWasmHash(wasm), UNBOUND_FRAMES.nowplay, 'unbound PLAYING is the committed frame (nothing drew)');
});

test('text-playing: the bound PLAYING and PAUSED frames are pinned', {
	skip: designSkipFor(['bound_nowplay_book', 'bound_paused_book'])
}, () => {
	const wasm = new WebAssembly.Instance(new WebAssembly.Module(readFileSync(wasmArtifact)), {}).exports;
	textInitBind(wasm);
	textRunLog(wasm, TEXT_NOWPLAY_LOG);
	assert.equal(textWasmHash(wasm), TEXT_BOUND_NOWPLAY, 'the bound PLAYING frame moved to its pin');
	// PAUSED: the same bound log plus one bottom-quadrant tap (the pairing the
	// property test above proves moves exactly the transport bit).
	wasm.lk_wasm_event(TEXT_EV.TAP, 32767, 100, 0);
	wasm.lk_wasm_tick();
	for (let i = 0; i < 40; i++) wasm.lk_wasm_tick();
	assert.equal(textWasmHash(wasm), TEXT_BOUND_PAUSED, 'the paused frame moved to its pin');
});

test('text-playing: unbound draws nothing, bound draws the state + time rows', () => {
	const wasm = new WebAssembly.Instance(new WebAssembly.Module(readFileSync(wasmArtifact)), {}).exports;
	// UNBOUND: the layer lays out no runs and writes no byte without a face.
	// The UNBOUND hash PIN is the design golden one test below (the switch's
	// own test, so node counts it); what stays here is every PROPERTY.
	assert.equal(wasm.lk_wasm_init(), 1, 'wasm init carves the static arena');
	textRunLog(wasm, TEXT_NOWPLAY_LOG);
	const unbound = textWasmFrame(wasm);
	// The paused UNBOUND baseline, same session, one bottom-quadrant tap on:
	// the bottom glyph itself follows the bit (pause bars vs play triangle)
	// and is not this layer's ink, so the paused diff needs a paused baseline.
	wasm.lk_wasm_event(TEXT_EV.TAP, 32767, 100, 0);
	wasm.lk_wasm_tick();
	for (let i = 0; i < 40; i++) wasm.lk_wasm_tick();
	const unbound0 = textWasmFrame(wasm);
	assert.notEqual(textWasmHash(wasm), UNBOUND_FRAMES.nowplay, 'the bottom tap moves even the unbound frame (transport follows)');
	// BOUND: the same log with the baked face. Ink appears, and only the text
	// changed (the golden moves exactly by the analysed pixels).
	textInitBind(wasm);
	textRunLog(wasm, TEXT_NOWPLAY_LOG);
	const h1 = textWasmHash(wasm);
	assert.notEqual(h1, UNBOUND_FRAMES.nowplay, 'a bound face moves the PLAYING frame (ink appears)');
	const bound = textWasmFrame(wasm);
	const ann = textAnalyseDiff(bound, unbound, 'playing');
	// The transport state's right edge: the state row is the only ink in
	// its band (y 15..35, left of the top chevron at x >= 109), so the
	// relocated hint (right quadrant) cannot dominate this max.
	const stateMaxx = Math.max(...ann.filter((p) => p.y >= 15 && p.y <= 35 && p.x < 109).map((p) => p.x));
	// PAUSED: the same bound log plus the bottom tap. Same pairing as above.
	wasm.lk_wasm_event(TEXT_EV.TAP, 32767, 100, 0);
	wasm.lk_wasm_tick();
	for (let i = 0; i < 40; i++) wasm.lk_wasm_tick();
	const h0 = textWasmHash(wasm);
	assert.notEqual(h0, h1, 'the transport bit moves the frame (PLAYING vs PAUSED)');
	const ann0 = textAnalyseDiff(textWasmFrame(wasm), unbound0, 'paused');
	const pausedMaxx = Math.max(...ann0.filter((p) => p.y >= 15 && p.y <= 35 && p.x < 109).map((p) => p.x));
	assert.ok(pausedMaxx < stateMaxx, `PAUSED ends left of PLAYING (${pausedMaxx} < ${stateMaxx}, 6 advances vs 7)`);
});

test('text-playing: the scrub frames carry the rows too', {
	skip: designSkipFor(['bound_cd_hover_book', 'bound_cd_spin_book'])
}, () => {
	const wasm = new WebAssembly.Instance(new WebAssembly.Module(readFileSync(wasmArtifact)), {}).exports;
	// cd_hover (mirrors the parity gate's runCD: menu off, PLAYING requested,
	// HOVER config, fast-forward hold, 10 idle).
	textInitBind(wasm);
	wasm.lk_wasm_menu_polar(0);
	assert.equal(wasm.lk_wasm_screen_req(2), 0, 'PLAYING requested');
	wasm.lk_wasm_cd_config(1, 65536, 8192, 128, 0x17, 42);
	wasm.lk_wasm_event(TEXT_EV.LONGPRESS, 16384, 100, 0);
	wasm.lk_wasm_tick();
	for (let i = 0; i < 10; i++) wasm.lk_wasm_tick();
	assert.equal(textWasmHash(wasm), TEXT_BOUND_CD_HOVER, 'the bound cd_hover frame moved to its pin');
	// cd_spin: fixed step, 30 idle.
	textInitBind(wasm);
	wasm.lk_wasm_menu_polar(0);
	assert.equal(wasm.lk_wasm_screen_req(2), 0, 'PLAYING requested');
	wasm.lk_wasm_cd_config(1, 1820, 8192, 128, 0x1b, 7);
	wasm.lk_wasm_event(TEXT_EV.LONGPRESS, 16384, 100, 0);
	wasm.lk_wasm_tick();
	for (let i = 0; i < 30; i++) wasm.lk_wasm_tick();
	assert.equal(textWasmHash(wasm), TEXT_BOUND_CD_SPIN, 'the bound cd_spin frame moved to its pin');
});

// ── ONE LIKED, NOT TWO (v0.16.1) ──────────────────────────────────────────
// The PLAYING hold XORed a crate-row bitset in the core while the PLAYLIST
// screen counted the user image's record-index bitset, so a like on the
// transport screen never reached the LIKED row. The bridge now reports the ONE
// store in both directions: whatever the host toggles shows up in
// `lk_wasm_playing_liked` / `_mask`, and whatever a hold writes shows up in
// `lk_wasm_liked` / `lk_wasm_liked_count` / the LIKED row. The export list is
// unchanged by this release — the two readbacks kept their names, arity and pin
// entry, and only the bytes behind them moved.
test('wasm liked: the hold, the row and the readbacks are ONE bitset', () => {
	const wasm = new WebAssembly.Instance(
		new WebAssembly.Module(readFileSync(wasmArtifact)),
		{}
	).exports;
	const hash = () => {
		const lo = BigInt(wasm.lk_wasm_hash_lo() >>> 0);
		const hi = BigInt(wasm.lk_wasm_hash_hi() >>> 0);
		return '0x' + ((hi << 32n) | lo).toString(16).padStart(16, '0');
	};
	const EV_TAP = 2;
	const EV_LONGPRESS = 3;
	// The like pip's OWN pixels (src/layers.c lk_playing_ctrl): a 5x5 block in the
	// bottom quadrant's outer corner. Counting ITS ink is tick-independent, and
	// the medallion rotates, so this is the honest way to ask "is the like
	// SHOWN" without pinning a frame hash to a tick index.
	const pipInk = () => {
		const fb = new Uint8Array(wasm.memory.buffer, wasm.lk_wasm_frame(), 57600);
		let n = 0;
		for (let y = 120 + 92; y < 120 + 97; y++) {
			for (let x = 120 - 30; x < 120 - 25; x++) {
				if (fb[y * 240 + x] !== 0) n += 1;
			}
		}
		return n;
	};
	// LK_REASON_* (leafos_core.h): the refusal a like raises when the record has
	// no NAME. The UI must not guess an index, so this is the whole answer.
	const REASON_NO_CATALOG = 10;

	assert.equal(wasm.lk_wasm_init(), 1, 'a fresh core');
	assert.equal(wasm.lk_wasm_screen_req(2), 0, 'PLAYING requested');
	wasm.lk_wasm_tick();
	wasm.lk_wasm_tick();
	const frameUnliked = hash();

	// 1. NO NAME, NO LIKE: the bottom wedge's HOLD refuses by name and writes
	//    nothing. (The catalog owner names the record — the (release, track) ->
	//    record map is pica's, src/pack.c — and no host export supplies one, so
	//    in the module the honest answer is the refusal, not a guessed index.)
	assert.equal(wasm.lk_wasm_playing_liked_mask() >>> 0, 0, 'nothing is liked');
	assert.equal(wasm.lk_wasm_liked_count(), 0, 'the image agrees');
	wasm.lk_wasm_event(EV_LONGPRESS, 32768, 100, 0);
	wasm.lk_wasm_tick();
	assert.equal(wasm.lk_wasm_last_reason(), REASON_NO_CATALOG, 'the hold refuses NO CATALOG MAP');
	assert.equal(wasm.lk_wasm_liked_count(), 0, 'and no bit was written');
	assert.equal(wasm.lk_wasm_playlist_row_len(0), 0, 'the LIKED row is still 0');
	assert.equal(hash(), frameUnliked, 'and the refusal moved no frame byte');

	// 1b. THE HOST CAN NAME IT, AND THEN THE SAME GESTURE LANDS. This is the
	//     reachability half: without a name the hold refuses (above), with one it
	//     likes exactly that record — and the PLAYING pip is painted, which is
	//     the contract's condition that the screen still SHOWS liked state for
	//     the current record. `lk_wasm_record_bind(-1)` clears the name.
	assert.equal(wasm.lk_wasm_record(), -1, 'nothing is named yet');
	assert.equal(wasm.lk_wasm_record_bind(5), 0, 'the host names record 5');
	assert.equal(wasm.lk_wasm_record(), 5, 'and reads it back');
	assert.equal(wasm.lk_wasm_record_bind(256), -4, 'a name past the bitset refuses');
	assert.equal(wasm.lk_wasm_record(), 5, 'and the refusal kept the old name');
	wasm.lk_wasm_event(EV_LONGPRESS, 32768, 100, 0);
	wasm.lk_wasm_tick();
	assert.equal(wasm.lk_wasm_liked(5), 1, 'the hold likes the NAMED record');
	assert.equal(wasm.lk_wasm_playing_liked(5), 1, 'the PLAYING readback reports it');
	assert.equal(wasm.lk_wasm_liked_count(), 1, 'one like');
	assert.equal(wasm.lk_wasm_playlist_row_len(0), 1, 'and the LIKED row counts it');
	assert.notEqual(hash(), frameUnliked, 'and the like PIP is painted on PLAYING');
	assert.equal(pipInk(), 25, 'all 25 pip pixels: the screen SHOWS the NAMED record liked');
	assert.equal(wasm.lk_wasm_record_bind(-1), 0, 'the host clears the name');
	assert.equal(wasm.lk_wasm_record(), -1, 'and it reads -1');
	assert.equal(wasm.lk_wasm_liked_toggle(5), 0, 'unlike record 5');
	wasm.lk_wasm_tick();
	assert.equal(pipInk(), 0, 'the pip goes out with the bit: one store');
	assert.equal(wasm.lk_wasm_liked_count(), 0, 'and the image is empty again');

	// 2. THE HOST'S TOGGLE IS THE SAME STORE. Every reader of the old core
	//    bitset now reads the image, so one host call moves all of them.
	assert.equal(wasm.lk_wasm_liked_toggle(3), 0, 'the host likes record 3');
	assert.equal(wasm.lk_wasm_liked(3), 1, 'lk_wasm_liked reads it');
	assert.equal(wasm.lk_wasm_playing_liked(3), 1, 'lk_wasm_playing_liked reads the same bit');
	assert.equal(
		wasm.lk_wasm_playing_liked_mask() >>> 0,
		1 << 3,
		'and the mask packs it (word 0 = records 0..31)'
	);
	assert.equal(wasm.lk_wasm_liked_count(), 1, 'the count is 1');
	assert.equal(wasm.lk_wasm_playlist_row_len(0), 1, 'and the PLAYLIST LIKED row counts it');
	// The mask is a 32-bit WINDOW on a 256-bit set: bit 40 is liked, invisible to
	// the mask, still counted — which is exactly the old export's documented
	// shape, now over records instead of crate rows.
	assert.equal(wasm.lk_wasm_liked_toggle(40), 0, 'the host likes record 40');
	assert.equal(wasm.lk_wasm_playing_liked(40), 1, 'which the per-index readback sees');
	assert.equal(wasm.lk_wasm_playing_liked_mask() >>> 0, 1 << 3, 'the mask cannot: 40 is word 1');
	assert.equal(wasm.lk_wasm_liked_count(), 2, 'the count can: two records');
	// 3. BOUNDED, AND TWICE IS THE ORIGINAL.
	assert.equal(wasm.lk_wasm_liked_toggle(256), -4, 'record 256 refuses (the bound is 256)');
	assert.equal(wasm.lk_wasm_liked_count(), 2, 'and wrote nothing');
	assert.equal(wasm.lk_wasm_liked_toggle(3), 0, 'unlike 3');
	assert.equal(wasm.lk_wasm_liked_toggle(40), 0, 'unlike 40');
	assert.equal(wasm.lk_wasm_liked_count(), 0, 'back to an empty image');
	assert.equal(wasm.lk_wasm_playing_liked_mask() >>> 0, 0, 'and an empty mask');
	assert.equal(wasm.lk_wasm_playlist_row_len(0), 0, 'and an empty LIKED row');
	// No like is SHOWN: with no record named there is nothing for the pip to
	// mark, and the like bits that are set (records 3 and 40 before the toggles
	// above) never painted it. Counted, not hashed: the medallion rotates with
	// the tick index, so a frame hash would be pinning the clock, not the like.
	wasm.lk_wasm_tick();
	assert.equal(pipInk(), 0, 'an unnamed record paints no pip, liked bits or not');

	// 4. THE SAVE CARRIES IT — the persistence half of "one store".
	assert.equal(wasm.lk_wasm_liked_toggle(9), 0, 'like record 9');
	assert.equal(wasm.lk_wasm_user_save(), 4814, 'the image saves');
	const saved = new Uint8Array(
		new Uint8Array(wasm.memory.buffer, wasm.lk_wasm_user_blob(), 4814)
	).slice();
	assert.equal(wasm.lk_wasm_init(), 1, 're-init: a fresh, empty image');
	assert.equal(wasm.lk_wasm_playing_liked(9), 0, 'no like');
	new Uint8Array(wasm.memory.buffer).set(saved, wasm.lk_wasm_user_blob());
	assert.equal(wasm.lk_wasm_user_load(4814), 0, 'the image loads');
	assert.equal(wasm.lk_wasm_liked(9), 1, 'the like is back');
	assert.equal(wasm.lk_wasm_playing_liked(9), 1, 'and the PLAYING readback agrees');
	assert.equal(wasm.lk_wasm_playing_liked_mask() >>> 0, 1 << 9, 'and so does the mask');
	assert.equal(wasm.lk_wasm_liked_count(), 1, 'one like, one store');
});

// ── The SYNTHETIC HISTORY fixture (tests/fixtures/history.synthetic.*) ────
// A user image with SEVEN FABRICATED listening sessions in its history ring, so
// the HISTORY screen has rows to draw in the emulator and in a test without
// anyone sitting still for half an hour. The rows are fiction; the BYTES are
// not — tools/make-history-fixture.mjs drives `dist/leafos-core.wasm` through
// `tests/fixtures/history.synthetic.json` (mount the pinned pack, set the host
// clock, advance playback, let the session gap close each session) and writes
// what `lk_wasm_user_save` returns. Nothing here re-derives the image: no CRC,
// no offsets, no layout — that is the core's (AGENTS.md §2).
//
// COST, AND WHY IT IS NOT PAID EVERY RUN. One generator run is ~13 s (one
// 108,000-tick gap). The determinism row is CONTENT-KEYED
// (tests/history_fixture.mjs): while the stamp it records over the spec, the
// generator, the core and the pack still matches, the generator is NOT re-run —
// same inputs, same bytes by construction — and a stamp MISS runs it for real and
// re-stamps. The image is still pinned below, and ctest's own `history-fixture`
// row regenerates on every gate regardless of the stamp.
//
// WHAT IT DOES NOT PROVE. It does not close GROUNDWORK §11. Every session in the
// fixture is CLOSED through the real gap before the save, so an IN-PROGRESS
// session is still absent from `lk_wasm_history_count` and a device still needs
// half an hour of stillness (or a host reading 1800 s past the last advance)
// before its first row appears. A populated HISTORY screen here says the data
// model can hold history, NOT that the experience is fixed. docs/RADIAL_OS.md §14
// says the same where a reader meets it.
const HISTORY_DIR = join(root, 'tests', 'fixtures');
const HISTORY_SPEC_PATH = join(HISTORY_DIR, 'history.synthetic.json');
const HISTORY_IMAGE_PATH = join(HISTORY_DIR, 'history.synthetic.bin');
const historySpec = JSON.parse(readFileSync(HISTORY_SPEC_PATH, 'utf8'));
// `lk_wasm_history_field(idx, 0..6)` (include/leafos/leafos_wasm.h:361-374).
const HISTORY_FIELDS = [
	'start_s',
	'end_s',
	'first_release_id',
	'first_track_no',
	'last_release_id',
	'last_track_no',
	'untimed'
];
// The negative LK_USER_ERR_* codes the reader refuses with (leafos_user.h:180-190).
const USER_ERR = { MAGIC: -7, VERSION: -8, CRC: -9, LENGTH: -10 };

// Load a candidate image through the PUBLIC wire on a FRESH instance, then read
// every recorded session back field by field (and the screen's own stamp strings,
// newest first). A fresh instance is the point: the rows are read out of the
// bytes, not out of the model that wrote them.
function readHistoryImage(blob) {
	const wasm = new WebAssembly.Instance(new WebAssembly.Module(readFileSync(wasmArtifact)), {}).exports;
	assert.equal(wasm.lk_wasm_init(), 1, 'wasm init carves the static arena');
	new Uint8Array(wasm.memory.buffer).set(blob, wasm.lk_wasm_user_blob());
	const rc = wasm.lk_wasm_user_load(blob.length);
	const rows = [];
	const stamps = [];
	const count = wasm.lk_wasm_history_count();
	for (let i = 0; i < count; i++) {
		const row = { idx: i };
		for (let f = 0; f < HISTORY_FIELDS.length; f++) {
			row[HISTORY_FIELDS[f]] = wasm.lk_wasm_history_field(i, f);
		}
		rows.push(row);
	}
	// The screen's order is NEWEST FIRST and its stamp is bytes in the list
	// scratch, not a struct (leafos_wasm.h "HISTORY, in the screen's NEWEST-FIRST
	// order").
	for (let i = 0; i < count; i++) {
		const n = wasm.lk_wasm_history_stamp(i);
		stamps.push(
			n < 0 ? null : Buffer.from(new Uint8Array(wasm.memory.buffer, wasm.lk_wasm_list_text(), n)).toString('latin1')
		);
	}
	return { wasm, rc, count, rows, stamps };
}

test('history fixture: the committed image loads and every field matches the spec', () => {
	const blob = readFileSync(HISTORY_IMAGE_PATH);
	assert.equal(blob.length, historySpec.image.bytes, 'the committed image is the size the core reports');
	// MAGIC, VERSION, LENGTH and CRC all pass — lk_wasm_user_load only answers 0
	// after every check (src/user.c lk_user_load: "EVERY CHECK BEFORE THE FIRST
	// WRITE").
	const { wasm, rc, count, rows, stamps } = readHistoryImage(blob);
	assert.equal(rc, 0, 'lk_wasm_user_load accepts the fixture (0 = MAGIC/VERSION/LENGTH/CRC valid)');
	assert.equal(count, historySpec.sessions.length, 'the image holds exactly the sessions the spec describes');
	assert.equal(wasm.lk_wasm_history_rows(), count, 'and the HISTORY screen lists the same number of rows');

	// Field by field, for EVERY session, oldest first — the spec is the expected
	// value, not a number copied out of this run.
	for (const [i, want] of historySpec.sessions.entries()) {
		const got = rows[i];
		for (const k of HISTORY_FIELDS) {
			assert.equal(got[k], want.expect[k], `session ${want.id} field ${k}`);
		}
		// Newest-first index for the screen's own stamp string.
		assert.equal(stamps[count - 1 - i], want.expect.stamp, `session ${want.id} stamp`);
	}

	// Past the end is a refusal, never a zero row: the count is the whole list.
	assert.equal(wasm.lk_wasm_history_field(count, 0), -1, 'reading past the list answers -1');
	assert.equal(wasm.lk_wasm_history_field(0, 7), -1, 'an unknown field answers -1');
});

test('history fixture: the rows have the SHAPE of real history, not one repeated row', () => {
	const { rows, stamps } = readHistoryImage(readFileSync(HISTORY_IMAGE_PATH));
	const shape = historySpec.shape;
	const timed = rows.filter((r) => r.untimed === 0);
	const untimed = rows.filter((r) => r.untimed === 1);

	// At least six sessions, and the spec's own count.
	assert.ok(rows.length >= 6, `at least six sessions (${rows.length})`);
	assert.equal(rows.length, shape.sessions, 'the spec says how many');

	// Several distinct releases from the shipped TEN, and more than one.
	const releases = [...new Set(rows.flatMap((r) => [r.first_release_id, r.last_release_id]))].sort((a, b) => a - b);
	assert.ok(releases.length >= 4, `several distinct releases (${releases.join(',')})`);
	for (const id of releases) {
		assert.ok(historySpec.pack.release_ids.includes(id), `release ${id} is one of the shipped ten`);
	}
	assert.deepEqual(releases, [...shape.distinct_releases].sort((a, b) => a - b), 'the spec lists them');

	// A session that MOVED: first and last release differ. Without one, a bug that
	// recorded only the opening entry would pass every other assertion here.
	const moved = rows.filter((r) => r.first_release_id !== r.last_release_id);
	assert.ok(moved.length > 0, 'at least one session moved between releases');
	assert.deepEqual(
		moved.map((r) => historySpec.sessions[r.idx].id),
		shape.moved_sessions,
		'the spec names the sessions that moved'
	);

	// A track_no other than 0 — the pack's releases ship different track numbers,
	// so a fixture of 0/0 hand-built rows would be visibly synthetic.
	const nonzero = rows.filter((r) => r.first_track_no !== 0 || r.last_track_no !== 0);
	assert.equal(nonzero.length, rows.length, 'every row carries the pack track number, not a 0 placeholder');
	assert.deepEqual(
		nonzero.map((r) => historySpec.sessions[r.idx].id),
		shape.nonzero_track_sessions,
		'the spec names them'
	);

	// EXACTLY ONE untimed session, mixed with timed ones: the 0/0 + flag pair the
	// screen draws as UNTIMED (never 00:00).
	assert.equal(untimed.length, shape.untimed_sessions.length, 'the spec says how many untimed sessions');
	assert.equal(untimed.length, 1, 'one untimed session');
	assert.ok(timed.length >= 5, 'mixed with timed ones');
	for (const r of untimed) {
		assert.equal(r.start_s, 0, 'an untimed session carries no start epoch');
		assert.equal(r.end_s, 0, 'and no end epoch');
	}
	assert.ok(stamps.includes('UNTIMED'), 'and the screen draws the word, not a midnight stamp');
	for (const r of timed) {
		assert.ok(r.start_s > 0 && r.end_s > r.start_s, `session ${r.idx} is timed and ends after it starts`);
		assert.equal(r.end_s - r.start_s >= 1800, true, `session ${r.idx} is at least the 1800 s rule long`);
	}

	// Stamps spread across DAYS, not minutes: a fixture of seven rows in one
	// evening would not exercise the stamp at all.
	const starts = timed.map((r) => r.start_s);
	const spanned = Math.floor((Math.max(...starts) - Math.min(...starts)) / 86400);
	assert.ok(spanned >= 4, `the timed stamps span ${spanned} days`);
	assert.equal(spanned, shape.timed_days_spanned, 'the spec says how many days');
});

test('history fixture: a WRONG image is still refused (the reader is not accepting anything)', () => {
	const good = readFileSync(HISTORY_IMAGE_PATH);
	const { wasm, count } = readHistoryImage(good);
	const before = [];
	for (let i = 0; i < count; i++) {
		before.push(HISTORY_FIELDS.map((_, f) => wasm.lk_wasm_history_field(i, f)));
	}
	// Each mutation goes through the same scratch, and each refusal must leave the
	// core EXACTLY as the accepted load left it ("a REFUSED load writes not one
	// byte of core state", leafos_wasm.h lk_wasm_user_load).
	const attempt = (mutate, len, expect, what) => {
		const bad = Buffer.from(good);
		mutate(bad);
		new Uint8Array(wasm.memory.buffer).set(bad, wasm.lk_wasm_user_blob());
		assert.equal(wasm.lk_wasm_user_load(len ?? bad.length), expect, what);
		assert.equal(wasm.lk_wasm_history_count(), count, `${what}: the count did not move`);
		for (let i = 0; i < count; i++) {
			assert.deepEqual(
				HISTORY_FIELDS.map((_, f) => wasm.lk_wasm_history_field(i, f)),
				before[i],
				`${what}: row ${i} did not move`
			);
		}
	};
	// One byte in the CRC (the trailer, offset 4810..4813) => LK_USER_ERR_CRC.
	attempt((b) => (b[b.length - 1] ^= 0xff), null, USER_ERR.CRC, 'a flipped CRC byte');
	// A flipped MAGIC => LK_USER_ERR_MAGIC; a NEWER VERSION => LK_USER_ERR_VERSION.
	attempt((b) => (b[0] = 0x58), null, USER_ERR.MAGIC, 'a bad magic');
	attempt((b) => (b[4] = 0x02), null, USER_ERR.VERSION, 'an unknown image version');
	// The header's payload LENGTH and a short buffer => LK_USER_ERR_LENGTH.
	attempt((b) => (b[6] = (b[6] + 1) & 0xff), null, USER_ERR.LENGTH, 'a payload length that disagrees');
	attempt((b) => {}, good.length - 1, USER_ERR.LENGTH, 'a truncated image');

	// The accepted image still loads after every refusal: the refusals were
	// refusals, not a corrupting parse.
	new Uint8Array(wasm.memory.buffer).set(good, wasm.lk_wasm_user_blob());
	assert.equal(wasm.lk_wasm_user_load(good.length), 0, 'the fixture still loads clean');
	assert.equal(wasm.lk_wasm_history_count(), count, 'with every session intact');
});

test('history fixture: the committed image is the locked sha256', { skip: DESIGN_SKIP }, () => {
	const committed = readFileSync(HISTORY_IMAGE_PATH);
	assert.equal(committed.length, historySpec.image.bytes, 'the committed image is the spec size');
	const committedSha = createHash('sha256').update(committed).digest('hex');
	// DESIGN golden (switchable): the committed IMAGE is a pin, so a redesign
	// re-baselines it deliberately (tools/make-history-fixture.mjs writes the new
	// bytes, the spec records the new sha256). NOTE: ctest's own `history-fixture`
	// row (CMakeLists.txt, tools/make-history-fixture.mjs --check) compares the
	// same image and is NOT switchable from here.
	assert.equal(committedSha, historySpec.image.sha256, 'the committed bytes are the locked sha256');
});

test('history fixture: the generator is deterministic (content-keyed: only a stamp MISS re-runs it)', (t) => {
	const result = ensureHistoryFixture();
	const key = `${result.computed.stamp.slice(0, 16)}…`;
	t.diagnostic(
		result.status === 'hit'
			? `history fixture: HIT — stamp ${key} over spec+generator+wasm+pack; the generator was NOT run`
			: `history fixture: MISS (${result.reason.join(', ')} changed) — the generator RAN and re-stamped ${key}`
	);

	// BOTH PATHS, and the reason a hit is still a determinism proof: the stamp is
	// a sha256 over the exact bytes of the spec, the generator, the core and the
	// pack, so a recorded stamp that still matches says these ARE the inputs a real
	// run produced this image from — same inputs, same bytes, by construction. The
	// pin below says WHICH bytes, and nothing here can excuse it. ctest's
	// `history-fixture` row (CMakeLists.txt:1218, --check) still drives the core and
	// compares the committed image on every gate; this row is the node second
	// opinion, and it no longer pays 13 s to say what the bytes already say.
	assert.equal(historySpec.image.bytes, readFileSync(HISTORY_IMAGE_PATH).length, 'the committed image is the spec size');
	assert.equal(result.committedSha, result.pinSha, 'the committed bytes are the sha256 the spec pins');

	if (result.status === 'hit') {
		assert.equal(result.ran, false, 'a stamp HIT does not run the generator');
		assert.equal(result.restamped, false, 'and writes nothing');
	} else {
		// A MISS is the only path that spends the 13 s, and it still has to land on
		// the committed bytes: a genuinely different image is a deliberate
		// re-baseline, never something this row may quietly accept.
		assert.equal(result.ran, true, 'a stamp MISS runs the generator');
		assert.equal(result.producedSha, result.committedSha, 'and a second run is byte-identical to the committed image');
		assert.equal(result.restamped, true, 'and re-stamps the spec, so the next run is a HIT');
	}
});

test('history fixture: the stamp is a CONTENT key — one byte of any input is a MISS', () => {
	const inputs = historyInputs();
	const base = contentStamp(inputs);

	// The spec: ONE byte, a letter inside a session id. Not whitespace — a
	// canonical-JSON key would normalise that away, and this hashes the TEXT of the
	// spec with only the stamp block excised (the block is the one part a run
	// writes, so it cannot be in the pre-image).
	const at = inputs.specText.indexOf('s7-one-song');
	assert.ok(at > 0, 'the spec still names s7-one-song');
	const oneByte = `${inputs.specText.slice(0, at + 3)}${inputs.specText[at + 3] === 'o' ? '0' : 'o'}${inputs.specText.slice(at + 4)}`;
	assert.equal(oneByte.length, inputs.specText.length, 'the edit is one byte, not a re-write');
	assert.notEqual(oneByte, inputs.specText, 'and it did move that byte');
	assert.notEqual(
		contentStamp({ ...inputs, specText: oneByte }).stamp,
		base.stamp,
		'one byte of the spec is a MISS (not a hit with a stale fixture)'
	);

	// The generator, the core and the pack: same rule, one byte each, taken in the
	// middle so the edit is inside the artefact rather than its header or newline.
	for (const name of ['generator', 'wasm', 'pack']) {
		const bytes = Buffer.from(inputs[`${name}Bytes`]);
		bytes[bytes.length >> 1] ^= 0x01;
		assert.notEqual(
			contentStamp({ ...inputs, [`${name}Bytes`]: bytes }).stamp,
			base.stamp,
			`one byte of the ${name} is a MISS`
		);
	}

	// And the same bytes recompute to the same stamp: the key is CONTENT, so two
	// runs over an unchanged tree agree and the second one is a hit — which is the
	// whole saving, and why nothing about it is time-based.
	assert.equal(contentStamp(historyInputs()).stamp, base.stamp, 'the stamp is a function of the bytes, not of when it was taken');
});

test('history fixture: the synthetic marker is where a reader meets it', () => {
	// The spec must SAY what the rows are: fabricated sessions written by a
	// generator, not captured from a device or a person.
	assert.equal(historySpec.synthetic, true, 'the spec carries "synthetic": true');
	assert.match(historySpec.note, /FABRICATED/i, 'and says the sessions are fabricated');
	assert.match(historySpec.note, /NOT captured from a device/i, 'and not captured from a device');
	// And the doc must say the same where a reader of the screen will look — plus
	// the sentence that keeps the fixture from being read as the §11 fix.
	const doc = readFileSync(join(root, 'docs', 'RADIAL_OS.md'), 'utf8');
	assert.match(doc, /history\.synthetic/, 'RADIAL_OS.md names the fixture');
	assert.match(doc, /does NOT change[\s\S]{0,40}§11/, 'RADIAL_OS.md says it does not change §11');
	assert.match(doc, /in-progress\s+session\s+is\s+still\s+absent/i, 'and says an in-progress session is still absent');
});
