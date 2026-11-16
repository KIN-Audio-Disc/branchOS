// The unified time string's UNKNOWN mark: `X:XX/--:--`, never an invented total.
//
// The elapsed/total time used to live in two places: a bare tick `mm:ss`
// clock on the status band (src/screens/layout.c) and PLAYING's own row
// (`lk_playing_text_time` in src/screens/playing/page.c, `m:ss / m:ss` on a
// translucent tab in the bottom-right lobe). Both are now ONE string, drawn
// once, by the status band in src/screens/layout.c: elapsed/total `X:XX/X:XX`
// upright at (CX, CY + 50) = (120, 170), angle 0, 11 px, CENTRE, on every
// screen (docs/SCREEN.md, "The status band's placement policy"). It never
// goes through lk_status_band_pen - no polar rotation. This guard was written
// for the PLAYING
// row; it now guards the band row that replaced it, and it also proves the
// PLAYING tab did not come back — a second time row is a second clock.
// Its own instruction was "update this guard, not the constant": the
// constant is the four-dash UNKNOWN mark, kept here verbatim.
import assert from 'node:assert/strict';
import test from 'node:test';
import { readFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import { join } from 'node:path';

const root = fileURLToPath(new URL('..', import.meta.url));

const layout = readFileSync(join(root, 'src', 'screens', 'layout.c'), 'utf8');
const page = readFileSync(join(root, 'src', 'screens', 'playing', 'page.c'), 'utf8');

/** The media-time branch of lk_layer_ind — from its marker to the band draw. */
function timeBranch(source) {
	const start = source.indexOf('media time: elapsed/total');
	assert.notEqual(start, -1, 'the unified media-time branch is gone from layout.c — update this guard, not the constant');
	const draw = source.indexOf('lk_text_draw_styled(c, CX, CY + 50', start);
	assert.notEqual(draw, -1, 'the media-time branch no longer draws at the unified upright position (CX, CY + 50)');
	return source.slice(start, draw);
}

test('the band owns the time: one elapsed/total string in layout.c, at (CX, CY + 50)', () => {
	const body = timeBranch(layout);
	// One string, built from the element's timeline — elapsed and total.
	assert.match(body, /lk_media_position\(c\)/, 'the elapsed side reads the element position');
	assert.match(body, /lk_media_duration\(c\)/, 'the total side reads the element duration');
	// The separator is the single '/', with no spaces: X:XX/X:XX.
	assert.match(body, /buf\[n\+\+\] = '\/';/, 'elapsed and total are joined by one slash');
	// Same em and align on every screen: 11 px, CENTRE, at (CX, CY + 50), angle 0.
	assert.match(layout, /lk_text_draw_styled\(c, CX, CY \+ 50, buf, n, 11, 0,/, 'the time draws upright centred at (CX, CY + 50)');
	// No polar rotation: the band pen stays for refusal/hint only.
	assert.doesNotMatch(body, /lk_status_band_pen/, 'the media-time branch must not use the polar band pen');
});

test('an UNKNOWN total prints "--:--", not an invented total', () => {
	const body = timeBranch(layout);
	const unknownBranch = body.slice(body.indexOf('if (part == 1 && total < 0)'), body.indexOf('} else {'));
	assert.ok(unknownBranch.length > 0, 'the UNKNOWN branch of the time string is gone');

	const dashes = unknownBranch.match(/buf\[n\+\+\] = '-';/g) ?? [];
	assert.equal(dashes.length, 4, 'the UNKNOWN mark is four dashes (--:--)');
	const colons = unknownBranch.match(/buf\[n\+\+\] = ':';/g) ?? [];
	assert.equal(colons.length, 1, 'the UNKNOWN mark carries one separator colon');
});

test('PLAYING carries no second time row', () => {
	assert.doesNotMatch(page, /lk_playing_text_time/, 'PLAYING\'s deleted time row is back in playing/page.c');
	assert.doesNotMatch(page, /fmt_mmss/, 'PLAYING\'s deleted time formatter is back in playing/page.c');
	assert.doesNotMatch(page, /c_rect\(&c->cc, 132, 203/, 'PLAYING\'s deleted bottom-right tab is back in playing/page.c');
});
