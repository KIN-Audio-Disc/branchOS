/* as-wire-probe.ts — deterministic exercise of the wire's TWO front ends.
 *
 * emit_all() is the raw OpWriter oracle: it calls every public emitter with
 * fixed inputs into a guest-owned writer, and its stream is unchanged by the
 * option-B migration.
 *
 * emit_graphics() is the SHIPPED p5 surface oracle: it drives Graphics (which
 * now transports every verb through the generated C façade) with the same
 * fixed inputs as the C p5 byte tests. It opens the core's capture door, then
 * asks the host to copy the closed C segment into a guest-owned buffer. The
 * as-wire test instantiates this probe through tools/sketch-host.mjs, so the
 * probe binds only the imports it actually declares and the core stays
 * freestanding. resetGraphics() gives that stream a fresh C frame; emit_all()
 * keeps its original local writer and bytes.
 */
import { OpWriter, Color, PEN_FILL, PEN_STROKE } from "../../as/wire";
import {
  Graphics, Colour,
  CORNER, CORNERS, CENTER, RADIUS, RIGHT, RGB, HSB, HSL
} from "../../as/graphics";
import * as sk from "../../as/sketch.generated";

const FRAME_CAP: i32 = 4096;
const OPS_CAP: i32 = 65536;
/* The C recorder uses the core scratch, whose capacity the host reads back;
 * this buffer must hold that whole stream, not one segment of it. */
const STREAM_CAP: i32 = 8192;

const frameBytes = new Uint8Array(FRAME_CAP);
const opsBytes = new Uint8Array(OPS_CAP);
const capturedBytes = new Uint8Array(STREAM_CAP);
let capturedLen: i32 = 0;
let capturedSegments: i32 = 0;
let capturedOverflow: i32 = 0;
let writer = new OpWriter(frameBytes, opsBytes);

const text = new Uint8Array(3);
const name = new Uint8Array(4);
const pts = new Uint8Array(12);
const cov = new Uint8Array(8);
const chunk = new Uint8Array(6);
const msg = new Uint8Array(2);
const face = new Uint8Array(3);

text[0] = 0x4b; text[1] = 0x49; text[2] = 0x4e;
name[0] = 0x4b; name[1] = 0x49; name[2] = 0x4e; name[3] = 0x21;
for (let i: i32 = 0; i < pts.length; i++) pts[i] = <u8>(i + 1);
for (let i: i32 = 0; i < cov.length; i++) cov[i] = <u8>(0x80 + i);
for (let i: i32 = 0; i < chunk.length; i++) chunk[i] = <u8>(0xa0 + i);
msg[0] = 0x48; msg[1] = 0x49;
face[0] = 0x41; face[1] = 0x42; face[2] = 0x43;

let graphics = new Graphics();

export function ops_ptr(): i32 { return <i32>writer.out.dataStart; }
export function ops_len(): i32 { return writer.outLen; }
export function segments(): i32 { return writer.segments; }
export function overflow(): i32 { return writer.overflow ? 1 : 0; }
export function captured_ptr(): i32 { return <i32>capturedBytes.dataStart; }
export function captured_len(): i32 { return capturedLen; }
export function captured_segments(): i32 { return capturedSegments; }
export function captured_overflow(): i32 { return capturedOverflow; }

/* Count the [u16 length][wire frame] records the host copied. A record that
 * cannot be walked exactly is an overflow of the guest's own buffer, not a
 * stream the golden may bless. */
function countCaptured(len: i32): void {
  capturedLen = len;
  capturedSegments = 0;
  capturedOverflow = len < 0 || len > STREAM_CAP ? 1 : 0;
  if (capturedOverflow != 0) return;
  let off: i32 = 0;
  while (off < len) {
    if (off + 2 > len) { capturedOverflow = 1; return; }
    const size: i32 = <i32>capturedBytes[off] | (<i32>capturedBytes[off + 1] << 8);
    if (size < 9 || off + 2 + size > len) { capturedOverflow = 1; return; }
    off += 2 + size;
    capturedSegments++;
  }
}

/* A fixed ink is its own value: Graphics.color() returns one reused scratch
 * Colour, so colours held across calls cannot alias it. */
function ink(r: i32, g: i32, b: i32, a: i32): Colour {
  const out = new sk.Colour();
  sk.colorInto(out, r, g, b, a);
  return out;
}

export function emit_all(): i32 {
  writer.begin();
  writer.clear(0x1234);
  writer.fillRect(1, 2, 13, 17, 0x5678);
  writer.roundRect(3, 4, 19, 23, 0x9abc, 5);
  writer.circle(24, 25, 26, 0xdef0);
  writer.line(6, 7, 8, 9, 2, 0x1111);
  /* v4: text is ONE op (text_run), and blit is image at the LOD's own box. */
  writer.textRun(10, 11, 1, 2, 0x2222, 0, 0, 0xff, text, text.length);
  writer.imageDraw(0xe000, 12, 13, 14, 15, 0, 0, 0, 128);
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
  writer.fillRect(42, 43, 44, 45, 0x4444);
  writer.circle(46, 47, 0, 0x4444);
  writer.polygon(pts, 3);
  writer.curve(1, 0, 2, pts, 3);
  writer.fontFace(2, 0, 400, 0, name, name.length);
  writer.textRun(50, 51, 2, 3, 0x6666, 1234, 0, 0xff, text, text.length);
  writer.textRun(52, 53, 2, 3, 0x7777, 0, 1, 2, text, text.length);
  writer.textRun(54, 55, 2, 3, 0x8888, 2048, 0, 0xff, text, text.length);
  writer.paletteSet(1, 2, 3, 4, 5, 6, 7, 8, 9);
  const inkRgba = new Color(0x11, 0x22, 0x33, 0x44);
  writer.lineRgba(60, 61, 62, 63, inkRgba);
  writer.rectOutlineRgba(64, 65, 66, 67, 2, inkRgba);
  writer.pointRgba(68, 69, inkRgba);
  writer.coverageBlit(70, 71, 72, 73, 74, cov.length, inkRgba, cov);
  writer.resourceDeclare(0xe001, 0, 1, 88, 88, 4, 23232);
  writer.resourceChunk(0xe001, 16, chunk, chunk.length);
  writer.resourceCommit(0xe001, 0x89abcdef);
  writer.resourceEvict(0xe001);
  /* wire v3: sprite retired; image carries its angle. */
  writer.imageDraw(0xe002, 80, 81, 88, 88, 90, 1, 1, 192);
  writer.imageDraw(0xe003, 82, 83, 40, 40, 0, 2, 1, 160);
  writer.pop();
  writer.flush();
  return writer.outLen;
}

/* A fresh C frame for the second stream. The guest buffers are the same
 * module-owned arenas, so no stream can inherit the other's seq or style. */
export function resetGraphics(): void {
  countCaptured(0);
  graphics = new Graphics();
}

export function emit_graphics(): i32 {
  resetGraphics();
  /* The probe-only door closes init's empty segment and installs the C
   * recorder on its own buffer, reopening the stream at seq 0. */
  sk.captureOpen();
  const g: Graphics = graphics;
  const inkA = ink(80, 140, 255, 255);
  const inkB = ink(255, 96, 32, 255);
  const inkC = ink(24, 32, 72, 255);
  const inkD = ink(255, 96, 32, 96);

  g.background(g.color(24, 32, 72, 255));
  g.fill(g.color(80, 140, 255, 255));
  g.stroke(g.color(255, 96, 32, 255));
  g.strokeWeight(3);
  g.rect(10, 20, 30, 40);
  g.rectMode(CENTER);
  g.rect(100, 100, 21, 11);
  g.rectMode(CORNERS);
  g.rect(1, 2, 11, 12);
  g.rectMode(RADIUS);
  g.rect(20, 30, 8, 6);
  g.rectMode(CORNER);
  g.rect(5, 6, 20, 10, 4);
  g.noFill();
  g.rect(7, 8, 9, 10);
  g.line(1, 2, 3, 4);
  g.fill(inkA);
  g.lineRgba(8, 9, 10, 11, inkD);
  g.noStroke();
  g.line(11, 12, 13, 14);
  g.stroke(inkB);

  g.circle(120, 120, 40);
  g.ellipseMode(CORNER);
  g.circle(10, 20, 40);
  g.ellipse(10, 20, 20, 10);
  g.ellipseMode(RADIUS);
  g.arc(100, 100, 8, 6, 100, 200);
  g.ellipseMode(CENTER);

  g.triangle(1, 2, 3, 4, 5, 6);
  g.quad(1, 2, 3, 4, 5, 6, 7, 8);
  g.beginShape();
  g.vertex(7, 8); g.vertex(9, 10); g.vertex(11, 12);
  g.endShape();
  g.beginShape();
  g.vertex(13, 14); g.vertex(15, 16);
  g.endShape(5);

  g.textFont(2);
  g.textSize(9);
  g.textRaw(msg, 7, 8, 9, 2, 4096, 0x1234);
  g.text(msg, 16, 17, 9, 2, 2048, inkA);
  g.textRun(10, 11, 2, 3, 0x2222, msg, 2);
  g.textRunAngle(12, 13, 2, 3, 0x3333, 1024, msg, 2);
  g.fontFace(1, 0, 400, 255, face, 3);
  g.coverageRow(14, 15, 16, 17, 18, inkC, cov, cov.length);

  g.imageMode(CENTER);
  g.image(7, 10, 20, 16, 16, 192);
  g.imageMode(CORNER);
  g.sprite(0xe002, 80, 81, 88, 88, 90, 1, 1, 192);
  g.imageScaled(0xe003, 82, 83, 40, 40, 2, 1, 160);
  g.resourceDeclare(7, 1, 0, 16, 16, 2, 1024);
  g.resourceChunk(7, 3, chunk, chunk.length);
  g.resourceCommit(7, 0xdeadbeef);
  g.resourceEvict(7);

  g.textAlign(RIGHT);
  g.textSlot(3);
  g.tint(g.color(10, 20, 30, 40));
  g.push();
  g.rectMode(CENTER);
  g.strokeWeight(1);
  g.fill(g.color(24, 32, 72, 96));
  g.rect(100, 100, 20, 20);
  g.line(1, 1, 2, 2);
  g.pop();
  g.rect(10, 20, 30, 40);
  g.line(3, 4, 5, 6);
  g.triangle(1, 2, 3, 4, 5, 6);

  g.colorMode(HSB);
  g.fill(g.color(85, 255, 255, 91));
  /* The six byte-wheel corners C pins in test_hsb.c, through color()'s
   * byte door, so both front ends answer the same table. */
  g.fill(g.color(0, 255, 255, 255));
  g.fill(g.color(43, 255, 255, 255));
  g.fill(g.color(85, 255, 255, 255));
  g.fill(g.color(128, 255, 255, 255));
  g.fill(g.color(171, 255, 255, 255));
  g.fill(g.color(213, 255, 255, 255));
  g.colorMode(HSL);
  g.strokeWeight(2);
  g.stroke(g.color(43, 255, 128, 77));
  g.fill(g.color(0, 255, 128, 255));
  g.fill(g.color(43, 255, 128, 255));
  g.fill(g.color(85, 255, 128, 255));
  g.fill(g.color(128, 255, 128, 255));
  g.fill(g.color(171, 255, 128, 255));
  g.fill(g.color(213, 255, 128, 255));
  g.colorMode(RGB);
  g.fill(g.color(10, 20, 30, 40));
  g.flush();
  countCaptured(sk.streamCopy(<i32>capturedBytes.dataStart, STREAM_CAP));
  return capturedLen;
}
