/* as-wire-probe.ts — deterministic exercise of the WHOLE AssemblyScript writer.
 *
 * This is a byte oracle, not a UX page. It calls every public OpWriter emitter
 * with fixed inputs and records the captured segment stream. The golden test
 * compiles this file with the same asc invocation as the page tests, so a
 * generator may only replace as/wire.ts when every emitted byte is unchanged.
 */
import { OpWriter, Color, PEN_FILL, PEN_STROKE } from "../../as/wire";

const FRAME_CAP: i32 = 4096;
const OPS_CAP: i32 = 65536;

const frameBytes = new Uint8Array(FRAME_CAP);
const opsBytes = new Uint8Array(OPS_CAP);
const writer = new OpWriter(frameBytes, opsBytes);

const text = new Uint8Array(3);
const name = new Uint8Array(4);
const pts = new Uint8Array(12);
const cov = new Uint8Array(8);
const chunk = new Uint8Array(6);

text[0] = 0x4b; text[1] = 0x49; text[2] = 0x4e;
name[0] = 0x4b; name[1] = 0x49; name[2] = 0x4e; name[3] = 0x21;
for (let i: i32 = 0; i < pts.length; i++) pts[i] = <u8>(i + 1);
for (let i: i32 = 0; i < cov.length; i++) cov[i] = <u8>(0x80 + i);
for (let i: i32 = 0; i < chunk.length; i++) chunk[i] = <u8>(0xa0 + i);

export function ops_ptr(): i32 { return <i32>opsBytes.dataStart; }
export function ops_len(): i32 { return writer.outLen; }
export function segments(): i32 { return writer.segments; }
export function overflow(): i32 { return writer.overflow ? 1 : 0; }

export function emit_all(): i32 {
  writer.begin();
  writer.clear(0x1234);
  writer.fillRect(1, 2, 13, 17, 0x5678);
  writer.roundRect(3, 4, 19, 23, 0x9abc, 5);
  writer.circle(24, 25, 26, 0xdef0);
  writer.line(6, 7, 8, 9, 2, 0x1111);
  writer.text(10, 11, 1, 2, 0x2222, text, text.length);
  writer.blit(12, 13, 14, 15, 0xe000, 128);
  writer.triangle(1, 2, 3, 4, 5, 6, 0x3333);
  writer.push();
  writer.fill(0x4444);
  writer.noFill();
  writer.stroke(0x5555, 3);
  writer.noStroke();
  writer.penAlpha(0x60);
  writer.penRgb888(PEN_FILL, 0x70, 0x80, 0x90);
  writer.penRgb888(PEN_STROKE, 0xa0, 0xb0, 0xc0);
  writer.ring(30, 31, 32);
  writer.arc(33, 34, 35, 36, 37);
  writer.ellipse(38, 39, 40, 41);
  writer.penRect(42, 43, 44, 45);
  writer.penDisc(46, 47, 48);
  writer.polygon(pts, 3);
  writer.curve(1, 0, 2, pts, 3);
  writer.fontFace(2, 0, 400, 0, name, name.length);
  writer.textAngle(50, 51, 2, 3, 0x6666, 1234, text, text.length);
  writer.textStyled(52, 53, 2, 3, 1, 2, 0x7777, text, text.length);
  writer.paletteSet(1, 2, 3, 4, 5, 6, 7, 8, 9);
  const ink = new Color(0x11, 0x22, 0x33, 0x44);
  writer.lineRgba(60, 61, 62, 63, ink);
  writer.rectOutlineRgba(64, 65, 66, 67, 2, ink);
  writer.pointRgba(68, 69, ink);
  writer.coverageBlit(70, 71, 72, 73, 74, cov.length, ink, cov);
  writer.resourceDeclare(0xe001, 0, 1, 88, 88, 4, 23232);
  writer.resourceChunk(0xe001, 16, chunk, chunk.length);
  writer.resourceCommit(0xe001, 0x89abcdef);
  writer.resourceEvict(0xe001);
  writer.sprite(0xe002, 80, 81, 88, 88, 90, 1, 1, 192);
  writer.imageDraw(0xe003, 82, 83, 40, 40, 2, 1, 160);
  writer.pop();
  writer.flush();
  return writer.outLen;
}
