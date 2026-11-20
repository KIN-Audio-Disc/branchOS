/* leafos-as-history.test.mjs — the hosted half of the HISTORY page-fact gate.
 *
 *  1. the native driver loads the COMMITTED synthetic user image, drives the
 *     real lk_history_page_draw for two cursors (one scrolled) and writes page
 *     facts plus the C op stream;
 *  2. asc compiles as/entry.ts --runtime stub --use abort= --use trace=;
 *  3. the module instantiates with {} imports and draws through drawPage();
 *  4. op bytes are compared exactly and both streams are replayed on fresh
 *     cores by the native verifier before lk_frame_hash is compared;
 *  5. one named-string byte and one line coordinate are mutated separately,
 *     and exactly their own op payloads follow, then both are restored.
 */
import test from "node:test";
import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { fileURLToPath } from "node:url";

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");
const native = path.join(root, "build", "leafos-as-history-tests");
const asc = path.join(root, "node_modules", ".bin", "asc");
const tmp = fs.mkdtempSync(path.join(os.tmpdir(), "leafos-as-history-"));

function run(command, args) {
  const r = spawnSync(command, args, {
    cwd: root, encoding: "utf8", maxBuffer: 64 * 1024 * 1024,
  });
  if (r.error) throw r.error;
  return r;
}

function requireNative() {
  /* ALWAYS rebuild: a stale binary would answer the old CLI and write a
   * fixture nobody verified. */
  const build = run("cmake", ["--build", "build", "--target",
                              "leafos-as-history-tests"]);
  assert.equal(build.status, 0,
               `building the native fixture writer failed:\n${build.stdout}\n${build.stderr}`);
  assert.ok(fs.existsSync(native), `missing ${native}`);
}

function firstDifference(a, b) {
  const n = Math.min(a.length, b.length);
  for (let i = 0; i < n; i++) if (a[i] !== b[i]) return i;
  return a.length === b.length ? -1 : n;
}

function compile(source, outFile) {
  assert.ok(fs.existsSync(asc), `${asc} is missing: run npm ci`);
  const r = run(asc, [source, "--outFile", outFile, "--runtime", "stub",
                      "--use", "abort=", "--use", "trace="]);
  assert.equal(r.status, 0, `asc failed:\n${r.stdout}\n${r.stderr}`);
  return fs.readFileSync(outFile);
}

async function instantiate(binary) {
  const module = await WebAssembly.compile(binary);
  assert.deepEqual(WebAssembly.Module.imports(module), [],
                   "the stub module must instantiate with {} imports");
  return (await WebAssembly.instantiate(module, {})).exports;
}

/* The packed page facts are the native driver's typed output, documented in
 * as/screens/history/state.ts. Only their shape is repeated here; no captured
 * op byte is used as an input to the AS page. */
const HEADER = 32;
const LINE_FIXED = 12;
const TEXT_FIXED = 8;
const COV_FIXED = 16;
const RUN_FIXED = 14;

function readText(buf, at) {
  const nameLen = buf[at];
  const blobLen = buf.readUInt16LE(at + 2);
  const covCount = buf.readUInt16LE(at + 4);
  const runCount = buf.readUInt16LE(at + 6);
  const nameAt = at + TEXT_FIXED;
  const blobAt = nameAt + nameLen;
  let p = blobAt + blobLen;
  const covs = [];
  for (let k = 0; k < covCount; k++) {
    const n = buf.readUInt16LE(p + 10);
    covs.push({ at: p, n });
    p += COV_FIXED + n;
  }
  const runs = [];
  for (let k = 0; k < runCount; k++) {
    const atRun = p + k * RUN_FIXED;
    runs.push({
      at: atRun,
      x: buf.readInt16LE(atRun),
      y: buf.readInt16LE(atRun + 2),
      font: buf[atRun + 4],
      size: buf[atRun + 5],
      colour: buf.readUInt16LE(atRun + 6),
      angle: buf.readInt16LE(atRun + 8),
      align: buf[atRun + 10],
      blobAt: buf.readUInt16LE(atRun + 11),
      n: buf[atRun + 13],
    });
  }
  return {
    at, name: buf.toString("ascii", nameAt, blobAt), align: buf[at + 1],
    blobAt, blobLen, blob: buf.toString("ascii", blobAt, blobAt + blobLen),
    covs, runs, end: p + runCount * RUN_FIXED,
  };
}

function packedFacts(buf) {
  assert.equal(buf[0], 0x55, "HISTORY magic");
  assert.equal(buf[1], 1, "the page-fact version");
  const visibleRows = buf.readUInt16LE(2);
  const faceNameLen = buf[31];
  let at = HEADER + faceNameLen;
  const title = readText(buf, at);
  at = title.end;
  const rows = [];
  for (let k = 0; k < visibleRows; k++) {
    const lineCount = buf[at];
    const lineAt = at + 1;
    at = lineAt + lineCount * LINE_FIXED;
    const stamp = readText(buf, at);
    at = stamp.end;
    const entry = readText(buf, at);
    at = entry.end;
    rows.push({ lineCount, lineAt, stamp, entry });
  }
  assert.equal(at, buf.length, "the fact stream ends at the packed length");
  return {
    visibleRows, rowCount: buf.readUInt16LE(4),
    cursorStored: buf.readInt16LE(6),
    cursorClamped: buf.readInt16LE(8),
    firstRow: buf.readInt16LE(10),
    menuLayer: buf[24], menuPolar: buf[25],
    fg: Array.from(buf.subarray(12, 15)),
    bg: Array.from(buf.subarray(15, 18)),
    ac: Array.from(buf.subarray(18, 21)),
    washAlpha: buf[21], hairAlpha: buf[22], accentAlpha: buf[23],
    faceName: buf.toString("ascii", HEADER, HEADER + faceNameLen),
    title, rows,
  };
}

function opLength(bytes, at) {
  const op = bytes[at];
  if (op === 0x47 || op === 0x50) return op === 0x47 ? 3 : 2;
  if (op === 0x53) return 5;
  if (op === 0x51) return 9;
  if (op === 0xc5) return 13;
  if (op === 0xc8) return 17 + bytes.readUInt16LE(at + 11);
  if (op === 0x84) return 7 + bytes[at + 6];
  if (op === 0x06) return 10 + bytes[at + 9];
  if (op === 0xc2) return 12 + bytes[at + 11];
  throw new Error(`unexpected opcode 0x${op.toString(16)} at ${at}`);
}

/* Opcode + payload only: framing (seq, length, END_FRAME, CRC) and segment
 * boundaries are excluded so the mutation proof measures PAYLOADS. */
function opPayloads(stream) {
  let at = 0;
  const segments = [];
  while (at < stream.length) {
    const n = stream.readUInt16LE(at);
    at += 2;
    const frame = stream.subarray(at, at + n);
    at += n;
    let i = 6;
    const ops = [];
    while (i < frame.length && frame[i] !== 0) {
      const size = opLength(frame, i);
      assert.ok(i + size <= frame.length,
                `op 0x${frame[i].toString(16)} at ${i} size ${size} overruns ${frame.length}`);
      ops.push(Buffer.from(frame.subarray(i, i + size)));
      i += size;
    }
    assert.equal(frame[i], 0, "the segment ends at END_FRAME");
    segments.push(ops);
  }
  return segments;
}

function segmentCount(stream) {
  let at = 0, n = 0;
  while (at < stream.length) {
    const size = stream.readUInt16LE(at);
    at += 2 + size;
    n++;
  }
  assert.equal(at, stream.length, "the op stream ends on a segment boundary");
  return n;
}

const parity = [];

test("HISTORY: AssemblyScript op bytes and frame hash match C, both cursors", async () => {
  requireNative();
  const fixture = run(native, [tmp]);
  assert.equal(fixture.status, 0,
               `the C fixture writer failed:\n${fixture.stdout}\n${fixture.stderr}`);
  assert.match(fixture.stdout,
               /CAPTURE segments=\d+ lines=15 rows=4 texts=9 runs=\d+ cov_rows=\d+/);
  assert.equal((fixture.stdout.match(/FIXTURE case=/g) || []).length, 2,
               "the fixture wrote both cursor cases");

  const binary = compile("as/entry.ts", path.join(tmp, "leafos-as-history.wasm"));
  const x = await instantiate(binary);
  for (const name of ["draw", "drawPage", "input_ptr", "input_cap", "ops_ptr",
                      "ops_len", "ops_segments", "overflow", "memory"]) {
    assert.ok(x[name], `the module exports ${name}`);
  }
  const inputPtr = x.input_ptr();
  const opsPtr = x.ops_ptr();

  for (const caseNo of [0, 1]) {
    const input = fs.readFileSync(path.join(tmp, `inputs${caseNo}.bin`));
    const cOps = fs.readFileSync(path.join(tmp, `c_ops${caseNo}.bin`));
    const facts = packedFacts(input);
    assert.equal(facts.visibleRows, 4, "four visible rows are a fact");
    assert.equal(facts.rowCount, 7, "the committed image's row count is a fact");
    assert.ok(facts.menuLayer === 1 && facts.menuPolar === 1,
              "both menu gates are facts");
    assert.equal(facts.cursorStored, caseNo === 0 ? 1 : 5,
                 "the chosen stored cursor is a fact");
    assert.equal(facts.cursorClamped, facts.cursorStored, "the cursor is in range");
    assert.equal(facts.firstRow, caseNo === 0 ? 0 : 2,
                 "the scrolled window's first row is a fact");
    assert.equal(facts.title.name, "TITLE", "the title is a named blob");
    assert.equal(facts.title.blob, "HISTORY", "the title's string is a fact");
    assert.equal(facts.rows.length, 4, "one stamp and one entry per visible row");
    assert.deepEqual(facts.rows.map((r) => r.stamp.name),
                     ["STAMP0", "STAMP1", "STAMP2", "STAMP3"]);
    assert.deepEqual(facts.rows.map((r) => r.entry.name),
                     ["ENTRY0", "ENTRY1", "ENTRY2", "ENTRY3"]);
    assert.ok(facts.rows.every((r) => r.entry.align === 2),
              "the entry runs are right-aligned facts");
    assert.ok(facts.title.covs.length > 0 &&
              facts.rows.every((r) => r.stamp.covs.length > 0 && r.stamp.runs.length > 0),
              "coverage rows and run intents are facts");

    assert.ok(input.length <= x.input_cap(), "the packed input fits the module");
    const memory = new Uint8Array(x.memory.buffer);
    memory.set(input, inputPtr);
    const opsLen = x.drawPage(input.length);
    assert.ok(opsLen > 0, `drawPage returned a positive ops length, got ${opsLen}`);
    assert.equal(x.overflow(), 0, "the AS writer did not overflow");
    assert.equal(x.ops_len(), opsLen, "ops_len agrees with drawPage's return");
    assert.equal(x.ops_segments(), segmentCount(cOps),
                 "every C segment, including the final flush");
    const asOps = Buffer.from(memory.slice(opsPtr, opsPtr + opsLen));

    /* A hosted page draws every frame: a per-record allocation would grow the
     * stub runtime's memory and detach the host's view on a later draw. */
    const bufferBefore = x.memory.buffer;
    for (let frame = 0; frame < 40; frame++) {
      new Uint8Array(x.memory.buffer).set(input, inputPtr);
      assert.equal(x.drawPage(input.length), opsLen, `draw ${frame + 2} is stable`);
    }
    assert.equal(x.memory.buffer, bufferBefore, "draw never grows linear memory");
    assert.equal(memory.buffer, bufferBefore, "the host's view stays attached");
    assert.equal(x.overflow(), 0, "no overflow across 41 draws");
    assert.deepEqual(Buffer.from(memory.slice(opsPtr, opsPtr + opsLen)), asOps,
                     "41 draws of the same packed facts produce the same ops");

    fs.writeFileSync(path.join(tmp, `as_ops${caseNo}.bin`), asOps);
    const at = firstDifference(cOps, asOps);
    const hex = (buf, i) => (i >= 0 && i < buf.length ? buf[i].toString(16) : "-");
    assert.equal(at, -1,
                 `op byte ${at}: C=${hex(cOps, at)} AS=${hex(asOps, at)}` +
                 ` (C ${cOps.length} B, AS ${asOps.length} B, fixture ${tmp})`);
    assert.deepEqual(asOps, cOps, "complete op streams are byte-identical");

    /* The proof cannot be a whole-frame copy: no captured header or CRC was
     * packed, only scalar facts and named blobs. */
    assert.equal(input.indexOf(cOps.subarray(2, 11)), -1,
                 "no captured frame header was copied into the packed input");

    const verify = run(native, ["verify", tmp, String(caseNo)]);
    assert.equal(verify.status, 0,
                 `the native verifier failed:\n${verify.stdout}\n${verify.stderr}`);
    assert.match(verify.stdout, /identical=1 hash_equal=1/);
    parity.push({ caseNo, input, ops: asOps, x, facts });
  }
  console.log("HISTORY_PARITY identical=1 hash_equal=1");
});

test("ONE fact per payload: a string byte and a line coordinate, then restore", () => {
  assert.equal(parity.length, 2, "the parity fixture ran");
  const { x, input, ops, facts } = parity[1]; /* the scrolled window */
  const inputPtr = x.input_ptr();
  const opsPtr = x.ops_ptr();
  const memory = new Uint8Array(x.memory.buffer);
  const before = opPayloads(ops);

  /* A one-byte run names exactly one byte of a named blob. The title's glyphs
   * are unique, so mutating one byte can move exactly one text run payload. */
  const allRuns = [facts.title, ...facts.rows.flatMap((r) => [r.stamp, r.entry])]
    .flatMap((t) => t.runs.map((r) => ({ at: t.blobAt + r.blobAt, r })));
  const uses = new Map();
  for (const run of allRuns) uses.set(run.at, (uses.get(run.at) || 0) + 1);
  const chosen = allRuns.find((run) => run.r.n === 1 && uses.get(run.at) === 1);
  assert.ok(chosen, "a single-byte glyph names one byte used by one run");

  function changedPayloads(mutateAt, value) {
    memory.set(input, inputPtr);
    memory[inputPtr + mutateAt] = value;
    const len = x.drawPage(input.length);
    assert.equal(x.overflow(), 0, "the mutated draw did not overflow");
    const after = opPayloads(Buffer.from(memory.slice(opsPtr, opsPtr + len)));
    assert.equal(after.length, before.length, "segment count did not change");
    const changed = [];
    for (let s = 0; s < before.length; s++) {
      assert.equal(after[s].length, before[s].length, `op count in segment ${s}`);
      for (let i = 0; i < before[s].length; i++) {
        const d = firstDifference(before[s][i], after[s][i]);
        if (d !== -1) changed.push({ segment: s, op: i, byte: d,
                                     was: before[s][i][d], now: after[s][i][d],
                                     code: before[s][i][0] });
      }
    }
    return changed;
  }

  const original = input[chosen.at];
  const changed = changedPayloads(chosen.at, (original + 1) & 0xff);
  assert.equal(changed.length, 1,
               `exactly one op payload follows the named blob: ${JSON.stringify(changed)}`);
  assert.equal(changed[0].code, 0x06, "the changed payload is a text run");
  assert.equal(changed[0].byte, 10, "only the run's UTF-8 byte changed");
  assert.equal(changed[0].now, (original + 1) & 0xff);

  /* A line fact is equally direct: one coordinate byte, one line_rgba payload. */
  const row = facts.rows[1]; /* a rule row: cursor 5 / first row 2 selects index 3 */
  const lineAt = row.lineAt;
  const x0Low = input[lineAt];
  const lineChanges = changedPayloads(lineAt, (x0Low + 1) & 0xff);
  assert.equal(lineChanges.length, 1,
               `exactly one op payload follows the line fact: ${JSON.stringify(lineChanges)}`);
  assert.equal(lineChanges[0].code, 0xc5, "the changed payload is a line_rgba");
  assert.equal(lineChanges[0].byte, 1, "only the line's x0 low byte changed");
  assert.equal(lineChanges[0].now, (x0Low + 1) & 0xff);

  memory.set(input, inputPtr);
  const restoredLen = x.drawPage(input.length);
  const restored = Buffer.from(memory.slice(opsPtr, opsPtr + restoredLen));
  assert.deepEqual(restored, ops, "restoring both facts restores every byte");
});
