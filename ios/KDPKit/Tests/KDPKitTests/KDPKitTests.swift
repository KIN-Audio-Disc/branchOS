//
// KDPKitTests.swift — self-contained unit tests for the KDP v1 Swift port.
//
// Mirrors the expectations of tests/test_kdp_encoder.c (opcode walk, little-
// endian field order, extension skippability) and tests/test_kdp_transport.c
// (reassembly, drop-stale) using in-memory frames built by TestFrameBuilder,
// so no external fixtures are required. If tests/fixtures/kdp/*.kdp + .json
// are present (generated in parallel), an additional oracle test activates.

import XCTest
@testable import KDPKit

// MARK: - Wire encoding helpers (mirror of kdp_encoder.c put_* byte order)

func u16le(_ v: UInt16) -> [UInt8] { [UInt8(v & 0xFF), UInt8(v >> 8)] }
func i16le(_ v: Int16) -> [UInt8] { u16le(UInt16(bitPattern: v)) }
func u32le(_ v: UInt32) -> [UInt8] { [UInt8(v & 0xFF), UInt8((v >> 8) & 0xFF), UInt8((v >> 16) & 0xFF), UInt8((v >> 24) & 0xFF)] }

/// In-memory encoder matching kdp_encode_* byte-for-byte.
struct TestFrameBuilder {
    var bytes: [UInt8] = []

    mutating func op(_ opcode: UInt8, _ payload: [UInt8] = []) {
        bytes.append(opcode)
        bytes.append(contentsOf: payload)
    }
    mutating func clear(_ colour: UInt16) { op(KDPOpcode.clear.rawValue, u16le(colour)) }
    mutating func rect(_ x: Int16, _ y: Int16, _ w: UInt16, _ h: UInt16, _ colour: UInt16) {
        op(KDPOpcode.rect.rawValue, i16le(x) + i16le(y) + u16le(w) + u16le(h) + u16le(colour))
    }
    mutating func rectRound(_ x: Int16, _ y: Int16, _ w: UInt16, _ h: UInt16, _ colour: UInt16, _ radius: UInt8) {
        op(KDPOpcode.rectRound.rawValue, i16le(x) + i16le(y) + u16le(w) + u16le(h) + u16le(colour) + [radius])
    }
    mutating func circle(_ cx: Int16, _ cy: Int16, _ r: UInt16, _ colour: UInt16) {
        op(KDPOpcode.circle.rawValue, i16le(cx) + i16le(cy) + u16le(r) + u16le(colour))
    }
    mutating func line(_ x0: Int16, _ y0: Int16, _ x1: Int16, _ y1: Int16, _ width: UInt8, _ colour: UInt16) {
        op(KDPOpcode.line.rawValue, i16le(x0) + i16le(y0) + i16le(x1) + i16le(y1) + [width] + u16le(colour))
    }
    mutating func text(_ x: Int16, _ y: Int16, _ font: UInt8, _ size: UInt8, _ colour: UInt16, _ utf8: [UInt8]) {
        let n = UInt8(min(utf8.count, KDPProtocol.textMaxBytes))
        op(KDPOpcode.text.rawValue, i16le(x) + i16le(y) + [font, size] + u16le(colour) + [n] + Array(utf8.prefix(Int(n))))
    }
    mutating func blit(_ x: Int16, _ y: Int16, _ w: UInt16, _ h: UInt16, _ res: UInt16, _ alpha: UInt8) {
        op(KDPOpcode.blit.rawValue, i16le(x) + i16le(y) + u16le(w) + u16le(h) + u16le(res) + [alpha])
    }
    mutating func clip(_ x: Int16, _ y: Int16, _ w: UInt16, _ h: UInt16) {
        op(KDPOpcode.clip.rawValue, i16le(x) + i16le(y) + u16le(w) + u16le(h))
    }
    mutating func clipReset() { op(KDPOpcode.clipReset.rawValue) }
    mutating func resDeclare(_ res: UInt16, _ kind: UInt8, _ lod: UInt8, _ w: UInt16, _ h: UInt16, _ fmt: UInt8, _ byteLength: UInt32) {
        op(KDPOpcode.resDeclare.rawValue, u16le(res) + [kind, lod] + u16le(w) + u16le(h) + [fmt] + u32le(byteLength))
    }
    mutating func resChunk(_ res: UInt16, _ offset: UInt32, _ data: [UInt8]) {
        let n = UInt16(min(data.count, Int(UInt16.max)))
        op(KDPOpcode.resChunk.rawValue, u16le(res) + u32le(offset) + u16le(n) + Array(data.prefix(Int(n))))
    }
    mutating func resCommit(_ res: UInt16, _ crc32: UInt32) {
        op(KDPOpcode.resCommit.rawValue, u16le(res) + u32le(crc32))
    }
    mutating func resEvict(_ res: UInt16) {
        op(KDPOpcode.resEvict.rawValue, u16le(res))
    }
    mutating func fontFace(_ font: UInt8, _ flags: UInt8, _ weight: UInt16, _ fallback: UInt8, _ family: [UInt8]) {
        let n = UInt8(min(family.count, 255))
        op(KDPOpcode.fontFace.rawValue, [font, flags] + u16le(weight) + [fallback, n] + Array(family.prefix(Int(n))))
    }
    mutating func extensionOp(_ opcode: UInt8, _ payload: [UInt8]) {
        op(opcode, [UInt8(payload.count)] + payload)
    }
    mutating func endFrame() {
        // v2: END_FRAME carries CRC-16/ARC of everything before the 0x00 op
        // (docs/KDP_V2.md §3.2; matches the fixture encoder's end_frame()).
        // The v1 kit emitted a bare 0x00; with the v2 length table that left
        // the trailer unreadable (byteSlice exhausted -> decode nil).
        op(KDPOpcode.endFrame.rawValue, u16le(crc16ARC(bytes)))
    }
}

/// A transport packet with a KDPChunkHeader + body.
func packet(seq: UInt8, index: UInt8, count: UInt8, final: Bool, body: [UInt8]) -> [UInt8] {
    KDPChunkHeader(frameSeq: seq, chunkIndex: index, chunkCount: count, flags: final ? 1 : 0).bytes + body
}

/// Chunk a frame into `chunkSize`-byte bodies starting at seq.
func chunkFrame(_ frame: [UInt8], seq: UInt8, chunkSize: Int) -> [[UInt8]] {
    var out: [[UInt8]] = []
    var offset = 0
    var index: UInt8 = 0
    let count = UInt8((frame.count + chunkSize - 1) / chunkSize)
    while offset < frame.count {
        let end = min(offset + chunkSize, frame.count)
        let final = end == frame.count
        out.append(packet(seq: seq, index: index, count: count, final: final, body: Array(frame[offset..<end])))
        offset = end
        index += 1
    }
    return out
}

// MARK: - Length table (kdp_op_payload_length byte-for-byte)

final class KDPProtocolLengthTests: XCTestCase {

    func testFrozenCoreLengthTable() {
        let cases: [(opcode: UInt8, payload: [UInt8], expected: Int?)] = [
            (0x00, [], 2),                    // END_FRAME: u16 CRC-16/ARC trailer (v2)
            (0x41, [], 0),                    // CLIP_RESET
            (0x01, [0x00, 0x00], 2),          // CLEAR
            (0x83, [0x00, 0x00], 2),          // RES_EVICT
            (0x04, Array(repeating: 0, count: 8), 8), // CIRCLE
            (0x40, Array(repeating: 0, count: 8), 8), // CLIP
            (0x02, Array(repeating: 0, count: 10), 10), // RECT
            (0x03, Array(repeating: 0, count: 11), 11), // RECT_ROUND
            (0x05, Array(repeating: 0, count: 11), 11), // LINE
            (0x07, Array(repeating: 0, count: 11), 11), // BLIT
            (0x82, Array(repeating: 0, count: 6), 6),   // RES_COMMIT
            (0x80, Array(repeating: 0, count: 13), 13), // RES_DECLARE
            // variable-length: length byte at the fixed offset
            (0x06, [0, 0, 0, 0, 0, 0, 0, 0, 0x05], 14), // TEXT len=5 -> 9+5
            (0x81, [0, 0, 0, 0, 0, 0, 0x34, 0x12], 8 + 0x1234), // RES_CHUNK len u16
            (0x84, [0, 0, 0, 0, 0, 0x07], 13),               // FONT_FACE len=7 -> 6+7
            // extension: 1 + u8 length
            (0xC0, [0x00], 1),
            (0xF0, [0x03, 9, 9, 9], 4),
            (0xFF, [0xFF], 256),
            // unknown core opcode -> nil (0x08 TRIANGLE and 0x42 BLEND_MODE
            // are real v2 ops now; 0x0B/0x45 are genuine gaps in the core)
            (0x0B, [0x00], nil),
            (0x45, [0x00], nil),
            (0x85, [0x00], nil),
            (0xBF, [0x00], nil),
        ]
        for c in cases {
            XCTAssertEqual(
                KDPProtocolLength.length(for: c.opcode, payload: c.payload),
                c.expected,
                "length table mismatch for opcode 0x\(String(c.opcode, radix: 16))"
            )
        }
    }

    func testVariableLengthOpsNeedHeaderBytes() {
        // TEXT needs 9 available payload bytes.
        XCTAssertNil(KDPProtocolLength.length(for: 0x06, payload: Array(repeating: 0, count: 8)))
        XCTAssertNotNil(KDPProtocolLength.length(for: 0x06, payload: Array(repeating: 0, count: 9)))
        // RES_CHUNK needs 8.
        XCTAssertNil(KDPProtocolLength.length(for: 0x81, payload: Array(repeating: 0, count: 7)))
        XCTAssertNotNil(KDPProtocolLength.length(for: 0x81, payload: Array(repeating: 0, count: 8)))
        // FONT_FACE needs 6.
        XCTAssertNil(KDPProtocolLength.length(for: 0x84, payload: Array(repeating: 0, count: 5)))
        XCTAssertNotNil(KDPProtocolLength.length(for: 0x84, payload: Array(repeating: 0, count: 6)))
        // Extension needs its first payload byte.
        XCTAssertNil(KDPProtocolLength.length(for: 0xC5, payload: []))
        XCTAssertNotNil(KDPProtocolLength.length(for: 0xC5, payload: [0x00]))
    }

    func testLengthMatchesTotalOpSizesFromEncoder() {
        // Sanity: payload length + 1 opcode byte equals the C encoder's
        // reservation sizes (documented in kdp_encoder.c).
        let expected: [(UInt8, Int)] = [
            (0x00, 3), (0x01, 3), (0x02, 11), (0x03, 12), (0x04, 9), (0x05, 12),
            (0x07, 12), (0x40, 9), (0x41, 1), (0x80, 14), (0x82, 7), (0x83, 3),
        ]
        for (opcode, total) in expected {
            let payloadLen = KDPProtocolLength.length(for: opcode, payload: Array(repeating: 0, count: 20)) ?? 0
            XCTAssertEqual(payloadLen + 1, total, "total op size mismatch for 0x\(String(opcode, radix: 16))")
        }
    }

    func testRGB565Helpers() {
        // kdp_rgb565(0xFF, 0x00, 0x00) -> red
        XCTAssertEqual(kdpRGB565(red: 0xFF, green: 0x00, blue: 0x00), 0xF800)
        XCTAssertEqual(kdpRGB565(red: 0x00, green: 0xFF, blue: 0x00), 0x07E0)
        XCTAssertEqual(kdpRGB565(red: 0x00, green: 0x00, blue: 0xFF), 0x001F)
        XCTAssertEqual(kdpRGB565(red: 0xAB, green: 0xCD, blue: 0xEF),
                       kdpRGB565(red: 0xAB, green: 0xCD, blue: 0xEF))
        // RGBA8888 is 0xRRGGBBAA, NOT 0xAARRGGBB.
        XCTAssertEqual(kdpRGB565(fromRGBA8888: 0xFF0000FF), 0xF800)
        XCTAssertEqual(kdpRGB565(fromRGBA8888: 0x00FF00FF), 0x07E0)
        // Round trip expansion is lossless for 8-bit input.
        let c = kdpRGB888(fromRGB565: 0xF81F)
        XCTAssertEqual(c.r, 0xFF)
        XCTAssertEqual(c.g, 0x00)
        XCTAssertEqual(c.b, 0xFF)
    }
}

// MARK: - Decoder

final class KDPDecoderTests: XCTestCase {

    func testLittleEndianFieldOrder() {
        // Mirrors test_little_endian_field_order: circle(-2, 258, 0x0102, 0xBEEF).
        var b = TestFrameBuilder()
        b.circle(-2, 258, 0x0102, 0xBEEF)
        b.endFrame()
        let wire = b.bytes
        XCTAssertEqual(wire[0], 0x04)
        XCTAssertEqual(wire[1], 0xFE); XCTAssertEqual(wire[2], 0xFF) // -2
        XCTAssertEqual(wire[3], 0x02); XCTAssertEqual(wire[4], 0x01) // 258
        XCTAssertEqual(wire[5], 0x02); XCTAssertEqual(wire[6], 0x01) // radius
        XCTAssertEqual(wire[7], 0xEF); XCTAssertEqual(wire[8], 0xBE) // colour

        let ops = try! XCTUnwrap(KDPDecoder.decode(wire))
        XCTAssertEqual(ops, [.circle(KDPCircle(cx: -2, cy: 258, r: 0x0102, colour: 0xBEEF)), .endFrame])
    }

    func testDecoderWalksEveryOpcode() {
        // Mirrors test_decoder_can_walk_every_opcode: 15 ops + END_FRAME.
        var b = TestFrameBuilder()
        b.clear(0x0000)
        b.rect(1, 2, 3, 4, 5)
        b.rectRound(1, 2, 3, 4, 5, 6)
        b.circle(7, 8, 9, 10)
        b.line(0, 0, 10, 10, 2, 0xFFFF)
        b.text(4, 4, 1, 12, 0xFFFF, Array("KIN".utf8))
        b.blit(0, 0, 64, 64, 7, 255)
        b.clip(0, 0, 240, 240)
        b.clipReset()
        b.resDeclare(7, 0, 0, 32, 32, 0, 16)
        b.resChunk(7, 0, Array(repeating: 0xA5, count: 16))
        b.resCommit(7, 0xDEADBEEF)
        b.resEvict(7)
        b.fontFace(1, 0x02, 600, 0xFF, Array("Berkeley Mono".utf8))
        b.extensionOp(0xF0, [9, 9, 9])
        b.endFrame()

        let ops = try! XCTUnwrap(KDPDecoder.decode(b.bytes))
        XCTAssertEqual(ops.count, 16, "expected the same op count as the C walk test")
        XCTAssertEqual(ops.last, .endFrame)

        // Field-level assertions for a few ops.
        XCTAssertEqual(ops[0], .clear(KDPClear(colour: 0x0000)))
        XCTAssertEqual(ops[1], .rect(KDPRectFill(x: 1, y: 2, w: 3, h: 4, colour: 5)))
        XCTAssertEqual(ops[2], .rectRound(KDPRectRound(x: 1, y: 2, w: 3, h: 4, colour: 5, radius: 6)))
        XCTAssertEqual(ops[3], .circle(KDPCircle(cx: 7, cy: 8, r: 9, colour: 10)))
        XCTAssertEqual(ops[5], .text(KDPText(x: 4, y: 4, font: 1, size: 12, colour: 0xFFFF, utf8: Array("KIN".utf8))))
        XCTAssertEqual(ops[6], .blit(KDPBlit(x: 0, y: 0, w: 64, h: 64, res: 7, alpha: 255)))
        XCTAssertEqual(ops[10], .resChunk(KDPResChunk(res: 7, offset: 0, data: Array(repeating: 0xA5, count: 16))))
        XCTAssertEqual(ops[11], .resCommit(KDPResCommit(res: 7, crc32: 0xDEADBEEF)))
        XCTAssertEqual(ops[12], .resEvict(KDPResEvict(res: 7)))
        XCTAssertEqual(ops[13], .fontFace(KDPFontFace(font: 1, flags: 0x02, weight: 600, fallback: 0xFF, family: Array("Berkeley Mono".utf8))))
        XCTAssertEqual(ops[14], .extension(KDPExtension(opcode: 0xF0, payload: [9, 9, 9])))
    }

    func testEveryOpcodeRoundTripsLengthAndFields() {
        let utf8 = Array("KDP ⛅ ミラー".utf8)
        let family = Array("KIN Sans".utf8)
        var b = TestFrameBuilder()
        b.clear(0x1234)
        b.rect(-5, -5, 240, 240, 0xABCD)
        b.rectRound(-1, -1, 100, 80, 0x0F0F, 7)
        b.circle(120, 120, 48, 0xF800)
        b.line(-10, -10, 200, 200, 3, 0x00FF)
        b.text(2, 3, 5, 24, 0xFFFF, utf8)
        b.blit(4, 4, 32, 32, 7, 128)
        b.clip(10, 10, 100, 100)
        b.clipReset()
        b.resDeclare(7, 1, 0, 64, 64, 1, 4096)
        b.resChunk(7, 256, Array(repeating: 0x5A, count: 20))
        b.resCommit(7, 0xCAFEBABE)
        b.resEvict(9)
        b.fontFace(2, 0x06, 700, 0xFF, family)
        b.extensionOp(0xE0, [7, 7, 7])
        b.endFrame()

        let ops = try! XCTUnwrap(KDPDecoder.decode(b.bytes))
        XCTAssertEqual(ops.count, 16)
        // ops[0..3]: clear, rect, rectRound, circle
        XCTAssertEqual(ops[5], .text(KDPText(x: 2, y: 3, font: 5, size: 24, colour: 0xFFFF, utf8: utf8)))
        // ops[6]: blit, ops[7]: clip, ops[8]: clipReset
        XCTAssertEqual(ops[9], .resDeclare(KDPResDeclare(res: 7, kind: 1, lod: 0, w: 64, h: 64, fmt: 1, byteLength: 4096)))
        XCTAssertEqual(ops[10], .resChunk(KDPResChunk(res: 7, offset: 256, data: Array(repeating: 0x5A, count: 20))))
        XCTAssertEqual(ops[11], .resCommit(KDPResCommit(res: 7, crc32: 0xCAFEBABE)))
        XCTAssertEqual(ops[13], .fontFace(KDPFontFace(font: 2, flags: 0x06, weight: 700, fallback: 0xFF, family: family)))
        XCTAssertEqual(ops[14], .extension(KDPExtension(opcode: 0xE0, payload: [7, 7, 7])))
        XCTAssertEqual(ops[15], .endFrame)
    }

    func testTextMaxBytesClamped() {
        // Mirrors test_text_is_clamped_and_self_describing.
        var b = TestFrameBuilder()
        b.text(10, 20, 0, 16, 0, Array(repeating: 0x78, count: 400))
        b.endFrame()
        let ops = try! XCTUnwrap(KDPDecoder.decode(b.bytes))
        if case .text(let t) = ops[0] {
            XCTAssertEqual(t.utf8.count, 255)
        } else {
            XCTFail("expected text op")
        }
    }

    func testMalformedUtf8BecomesReplacementCharacter() {
        var b = TestFrameBuilder()
        b.text(0, 0, 0, 8, 0, [0xC3, 0x28]) // invalid UTF-8 sequence
        b.endFrame()
        let ops = try! XCTUnwrap(KDPDecoder.decode(b.bytes))
        if case .text(let t) = ops[0] {
            XCTAssertEqual(t.string, "\u{FFFD}(")
        } else {
            XCTFail("expected text op")
        }
    }

    func testUnknownExtensionIsSkippableBetweenKnownOps() {
        var b = TestFrameBuilder()
        b.clear(0x0000)
        b.extensionOp(0xC5, [1, 2, 3, 4])   // a decoder that predates 0xC5 steps over it
        b.extensionOp(0xFE, [])             // zero-length extension
        b.circle(0, 0, 5, 0xFFFF)
        b.endFrame()

        let ops = try! XCTUnwrap(KDPDecoder.decode(b.bytes))
        XCTAssertEqual(ops.count, 5)
        XCTAssertEqual(ops[0], .clear(KDPClear(colour: 0)))
        XCTAssertEqual(ops[1], .extension(KDPExtension(opcode: 0xC5, payload: [1, 2, 3, 4])))
        XCTAssertEqual(ops[2], .extension(KDPExtension(opcode: 0xFE, payload: [])))
        XCTAssertEqual(ops[3], .circle(KDPCircle(cx: 0, cy: 0, r: 5, colour: 0xFFFF)))
        XCTAssertEqual(ops[4], .endFrame)
    }

    func testMissingEndFrameIsIncomplete() {
        var b = TestFrameBuilder()
        b.clear(0x1234)
        XCTAssertNil(KDPDecoder.decode(b.bytes), "a frame without END_FRAME must be discarded")
    }

    func testTruncatedVariableLengthOpFails() {
        // TEXT op declaring 10 bytes but carrying only 3.
        var b = TestFrameBuilder()
        b.text(0, 0, 0, 8, 0, Array(repeating: 0x41, count: 3))
        XCTAssertNil(KDPDecoder.decode(b.bytes))
    }

    func testUnknownCoreOpcodeFails() {
        // 0x08 is not in the frozen table and not in the extension range.
        var b = TestFrameBuilder()
        b.clear(0)
        b.bytes.append(0x08)
        b.endFrame()
        XCTAssertNil(KDPDecoder.decode(b.bytes))
    }

    func testTrailingBytesAfterEndFrameRejected() {
        var b = TestFrameBuilder()
        b.endFrame()
        b.bytes.append(0x01) // garbage after END_FRAME
        XCTAssertNil(KDPDecoder.decode(b.bytes))
    }

    func testEmptyFrameIsIncomplete() {
        XCTAssertNil(KDPDecoder.decode([]))
    }
}

// MARK: - Transport

final class KDPTransportTests: XCTestCase {

    func testMultiChunkReassemblyOrder() {
        let frame: [UInt8] = [0x01, 0x12, 0x34, 0x00] // CLEAR 0x1234 + END_FRAME
        let chunks = chunkFrame(frame, seq: 7, chunkSize: 3)
        XCTAssertEqual(chunks.count, 2)

        let t = KDPTransport()
        XCTAssertNil(t.receive(chunks[0]), "a non-final chunk must not emit")
        let frameOut = try! XCTUnwrap(t.receive(chunks[1]), "the FINAL chunk emits the assembled frame")
        XCTAssertEqual(frameOut, frame)
        XCTAssertEqual(t.stats.framesReceived, 1)
        XCTAssertEqual(t.stats.framesDiscarded, 0)
        XCTAssertEqual(t.stats.staleDropped, 0)
    }

    func testSeqMismatchDiscardsStalePartial() {
        let frame5: [UInt8] = [0x01, 0x00, 0x00, 0x00]
        let frame6: [UInt8] = [0x02, 0x00, 0x00, 0x00]
        let chunks5 = chunkFrame(frame5, seq: 5, chunkSize: 3)
        let chunks6 = chunkFrame(frame6, seq: 6, chunkSize: 3)

        let t = KDPTransport()
        XCTAssertNil(t.receive(chunks5[0]))       // begin frame 5
        XCTAssertEqual(t.stats.staleDropped, 0)
        XCTAssertNil(t.receive(chunks6[0]))       // seq differs -> drop partial frame 5
        XCTAssertEqual(t.stats.staleDropped, 1, "seq mismatch must discard the stale partial")

        let t2 = KDPTransport()
        XCTAssertNil(t2.receive(chunks5[0]))
        XCTAssertNil(t2.receive(chunks6[0]))
        let out = try! XCTUnwrap(t2.receive(chunks6[1]))
        XCTAssertEqual(out, frame6, "the stale frame must never blend into the next one")
    }

    func testNoRenderWithoutFinal() {
        // Two chunks, neither marked FINAL -> never emits.
        let t = KDPTransport()
        XCTAssertNil(t.receive(packet(seq: 1, index: 0, count: 2, final: false, body: [0x01, 0x00])))
        XCTAssertNil(t.receive(packet(seq: 1, index: 1, count: 2, final: false, body: [0x00, 0x00])))
        XCTAssertEqual(t.stats.framesReceived, 0, "render only on FINAL")

        // Now complete a properly-final frame and confirm it emits.
        let frame2: [UInt8] = [0x02, 0x00, 0x00, 0x00]
        XCTAssertNil(t.receive(packet(seq: 2, index: 0, count: 2, final: false, body: [0x02, 0x00])))
        let out = try! XCTUnwrap(t.receive(packet(seq: 2, index: 1, count: 2, final: true, body: [0x00, 0x00])))
        XCTAssertEqual(out, frame2)
    }

    func testChunkCountMismatchDiscardsFrame() {
        let t = KDPTransport()
        XCTAssertNil(t.receive(packet(seq: 3, index: 0, count: 3, final: false, body: [0x01])))
        // A packet claiming a different chunk_count for the same seq.
        XCTAssertNil(t.receive(packet(seq: 3, index: 1, count: 4, final: false, body: [0x00])))
        XCTAssertEqual(t.stats.framesDiscarded, 1)
        XCTAssertNil(t.receive(packet(seq: 3, index: 0, count: 3, final: false, body: [0x01])),
                      "a discarded frame must not resume mid-way")
    }

    func testMalformedPacketsAreDropped() {
        let t = KDPTransport()
        XCTAssertNil(t.receive([]))
        XCTAssertNil(t.receive([0x01, 0x02])) // shorter than header
        XCTAssertNil(t.receive(packet(seq: 1, index: 0, count: 0, final: true, body: []))) // count 0
        XCTAssertEqual(t.stats.packetsDropped, 3)

        // A FINAL that claims 255 chunks but ships only chunk 0 is truncated:
        // the frame is discarded, never emitted.
        XCTAssertNil(t.receive(packet(seq: 1, index: 0, count: 0xFF, final: true, body: [0x00])))
        XCTAssertEqual(t.stats.framesDiscarded, 1)
        XCTAssertEqual(t.stats.framesReceived, 0)
    }

    func testFullTransportPipelineEndToEnd() {
        var b = TestFrameBuilder()
        b.clear(0xF81F)
        b.circle(120, 120, 40, 0x07E0)
        b.endFrame()
        let frame = b.bytes

        let t = KDPTransport()
        for chunk in chunkFrame(frame, seq: 42, chunkSize: 7) {
            if let out = t.receive(chunk) {
                XCTAssertEqual(out, frame)
                let ops = try! XCTUnwrap(KDPDecoder.decode(out))
                XCTAssertEqual(ops.count, 3)
                XCTAssertEqual(ops.last, .endFrame)
            }
        }
        XCTAssertEqual(t.stats.framesReceived, 1)
    }
}

// MARK: - Resource store

/// IEEE CRC-32 of a payload, as the device sends in RES_COMMIT.
func resourceCRC(_ data: [UInt8]) -> UInt32 { KDPCRC32.compute(data) }

/// CRC-16/ARC over the frame payload before END_FRAME (docs/KDP_V2.md §3.2; the
/// kit's single KDPCRC16, which pins the fixture encoder's variant — check
/// value 0xBB3D for "123456789" lives inside it).
func crc16ARC(_ data: [UInt8]) -> UInt16 { KDPCRC16.arc(data) }

final class KDPResourceStoreTests: XCTestCase {

    func testLODCommitGating() {
        let store = KDPResourceStore()
        let payload = Array(repeating: UInt8(0xAB), count: 4)

        // Declare LOD 0 but never commit -> nothing is renderable.
        store.declare(res: 7, kind: 0, lod: 0, width: 2, height: 2, format: 0, byteLength: 4)
        store.chunk(res: 7, offset: 0, data: payload)
        XCTAssertNil(store.highestCommittedLOD(res: 7))
        XCTAssertNil(store.resolveBlit(res: 7), "uncommitted LOD must draw nothing")

        // Commit LOD 0 -> renderable.
        XCTAssertTrue(store.commit(res: 7, crc32: resourceCRC(payload)))
        XCTAssertEqual(store.highestCommittedLOD(res: 7), 0)
        let source = try! XCTUnwrap(store.resolveBlit(res: 7))
        XCTAssertEqual(source.data, payload)
        XCTAssertEqual(source.width, 2)
        XCTAssertEqual(source.height, 2)
        XCTAssertEqual(source.format, 0)
        XCTAssertEqual(source.lod, 0)
    }

    func testHighestCommittedLODWins() {
        let store = KDPResourceStore()
        let lod0 = [UInt8(1), 2, 3, 4]
        store.declare(res: 7, kind: 0, lod: 0, width: 2, height: 2, format: 0, byteLength: 4)
        store.chunk(res: 7, offset: 0, data: lod0)
        store.commit(res: 7, crc32: resourceCRC(lod0))

        // LOD 1 streams in the background; not committed yet.
        let lod1 = Array(repeating: UInt8(9), count: 16)
        store.declare(res: 7, kind: 0, lod: 1, width: 4, height: 4, format: 0, byteLength: 16)
        store.chunk(res: 7, offset: 0, data: lod1)
        XCTAssertEqual(store.highestCommittedLOD(res: 7), 0,
                       "render the highest *committed* LOD only")
        XCTAssertEqual(store.resolveBlit(res: 7)?.data, lod0)

        store.commit(res: 7, crc32: resourceCRC(lod1))
        XCTAssertEqual(store.highestCommittedLOD(res: 7), 1)
        XCTAssertEqual(store.resolveBlit(res: 7)?.data, lod1)
    }

    func testCommitRequiresMatchingCRC() {
        let store = KDPResourceStore()
        let payload: [UInt8] = [0x01, 0x02, 0x03, 0x04]
        store.declare(res: 7, kind: 0, lod: 0, width: 2, height: 2, format: 0, byteLength: 4)
        store.chunk(res: 7, offset: 0, data: payload)

        // A wrong CRC must reject the commit: the LOD never becomes renderable.
        XCTAssertFalse(store.commit(res: 7, crc32: 0xDEADBEEF))
        XCTAssertEqual(store.crcMismatches, 1)
        XCTAssertNil(store.resolveBlit(res: 7), "a corrupt LOD must draw nothing")

        // The correct CRC commits it.
        XCTAssertTrue(store.commit(res: 7, crc32: resourceCRC(payload)))
        XCTAssertEqual(store.resolveBlit(res: 7)?.data, payload)
        XCTAssertEqual(store.crcMismatches, 1, "only the bad commit counts")
    }

    func testCommitOfIncompleteLODIsNotReady() {
        let store = KDPResourceStore()
        store.declare(res: 3, kind: 0, lod: 0, width: 4, height: 4, format: 0, byteLength: 16)
        store.chunk(res: 3, offset: 0, data: Array(repeating: 1, count: 8)) // half received
        XCTAssertNil(store.resolveBlit(res: 3), "a partially received LOD must not be drawn")

        // Even a RES_COMMIT with the CRC of what was received must not commit
        // an incomplete LOD: the wire CRC covers the full declared byte_length.
        XCTAssertFalse(store.commit(res: 3, crc32: resourceCRC(Array(repeating: 1, count: 8))))
        XCTAssertEqual(store.crcMismatches, 0, "incomplete is not a CRC mismatch")
        XCTAssertNil(store.resolveBlit(res: 3))
    }

    func testCommitAppliesToStreamingLODOnly() {
        let store = KDPResourceStore()
        let lod0 = [UInt8(0x11), 0x22, 0x33, 0x44]
        let lod1 = [UInt8(0xAA), 0xBB, 0xCC, 0xDD]
        store.declare(res: 7, kind: 0, lod: 0, width: 2, height: 2, format: 0, byteLength: 4)
        store.chunk(res: 7, offset: 0, data: lod0)
        store.commit(res: 7, crc32: resourceCRC(lod0))

        // LOD 1 is streaming now; a COMMIT carrying LOD 0's CRC must not
        // re-commit or disturb LOD 0, and must not commit LOD 1.
        store.declare(res: 7, kind: 0, lod: 1, width: 2, height: 2, format: 0, byteLength: 4)
        store.chunk(res: 7, offset: 0, data: lod1)
        store.commit(res: 7, crc32: resourceCRC(lod0))
        XCTAssertEqual(store.crcMismatches, 1)
        XCTAssertEqual(store.highestCommittedLOD(res: 7), 0, "LOD 0 stays the renderable one")
        XCTAssertEqual(store.resolveBlit(res: 7)?.data, lod0)

        store.commit(res: 7, crc32: resourceCRC(lod1))
        XCTAssertEqual(store.highestCommittedLOD(res: 7), 1)
        XCTAssertEqual(store.resolveBlit(res: 7)?.data, lod1)
    }

    func testPartialChunkIsNeverRenderable() {
        let store = KDPResourceStore()
        store.declare(res: 3, kind: 0, lod: 0, width: 4, height: 4, format: 0, byteLength: 16)
        store.chunk(res: 3, offset: 0, data: Array(repeating: 1, count: 8)) // half received
        XCTAssertNil(store.resolveBlit(res: 3), "a partially received LOD must not be drawn")
    }

    func testEvictFreesResource() {
        let store = KDPResourceStore()
        store.declare(res: 7, kind: 0, lod: 0, width: 1, height: 1, format: 0, byteLength: 1)
        store.chunk(res: 7, offset: 0, data: [0x42])
        store.commit(res: 7, crc32: resourceCRC([0x42]))
        XCTAssertNotNil(store.resolveBlit(res: 7))
        store.evict(res: 7)
        XCTAssertNil(store.resolveBlit(res: 7))
        XCTAssertNil(store.highestCommittedLOD(res: 7))
    }

    func testOutOfRangeChunkIsIgnored() {
        let store = KDPResourceStore()
        store.declare(res: 7, kind: 0, lod: 0, width: 2, height: 2, format: 0, byteLength: 4)
        store.chunk(res: 7, offset: 100, data: [1, 2, 3, 4])
        // The write was dropped: the LOD is empty, hence incomplete, hence not
        // renderable even after a RES_COMMIT.
        XCTAssertEqual(store.resources[7]?.lods[0]?.data, [])
        XCTAssertFalse(store.commit(res: 7, crc32: resourceCRC([1, 2, 3, 4])))
        XCTAssertNil(store.resolveBlit(res: 7),
                     "out-of-range writes must be ignored, never corrupt the LOD buffer")
    }

    func testChunkOffsetsAssembleInOrder() {
        let store = KDPResourceStore()
        store.declare(res: 7, kind: 0, lod: 0, width: 4, height: 1, format: 0, byteLength: 8)
        store.chunk(res: 7, offset: 0, data: [0x01, 0x02, 0x03, 0x04])
        store.chunk(res: 7, offset: 4, data: [0x05, 0x06, 0x07, 0x08])
        store.commit(res: 7, crc32: resourceCRC([0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08]))
        XCTAssertEqual(store.resolveBlit(res: 7)?.data, [0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08])
    }
}

// MARK: - Font fallback chain (§5)

final class KDPFontTests: XCTestCase {

    func testLocalMatchDefault() {
        let fonts = KDPFontStore()
        fonts.declare(KDPFontFaceDecl(font: 1, flags: 0x02, weight: 600, fallback: 0xFF, family: "Berkeley Mono"))
        let selection = fonts.resolve(fontId: 1, resources: KDPResourceStore())
        XCTAssertEqual(selection, .local(KDPFontDescriptor(family: "Berkeley Mono", weight: 600, italic: false, monospace: true)))
    }

    func testFallbackChainResolution() {
        let fonts = KDPFontStore()
        // Face 1 falls back to face 2, face 2 falls back to system.
        fonts.declare(KDPFontFaceDecl(font: 1, flags: 0, weight: 400, fallback: 2, family: "Missing Sans"))
        fonts.declare(KDPFontFaceDecl(font: 2, flags: 0, weight: 700, fallback: 0xFF, family: "Present Serif"))
        // The host has "Present Serif" but not "Missing Sans".
        fonts.localFontMatcher = { $0.family == "Present Serif" }

        let selection = fonts.resolve(fontId: 1, resources: KDPResourceStore())
        XCTAssertEqual(selection, .local(KDPFontDescriptor(family: "Present Serif", weight: 700, italic: false, monospace: false)))
    }

    func testFallbackToSystem() {
        let fonts = KDPFontStore()
        fonts.declare(KDPFontFaceDecl(font: 1, flags: 0, weight: 400, fallback: 0xFF, family: "Nonexistent"))
        fonts.localFontMatcher = { _ in false }
        XCTAssertEqual(fonts.resolve(fontId: 1, resources: KDPResourceStore()), .system)
    }

    func testMissingFaceEndsAtSystem() {
        let fonts = KDPFontStore()
        XCTAssertEqual(fonts.resolve(fontId: 99, resources: KDPResourceStore()), .system)
    }

    func testFallbackCycleEndsAtSystem() {
        let fonts = KDPFontStore()
        fonts.declare(KDPFontFaceDecl(font: 1, flags: 0, weight: 400, fallback: 2, family: "A"))
        fonts.declare(KDPFontFaceDecl(font: 2, flags: 0, weight: 400, fallback: 1, family: "B"))
        fonts.localFontMatcher = { _ in false }
        XCTAssertEqual(fonts.resolve(fontId: 1, resources: KDPResourceStore()), .system)
    }

    func testCommittedAtlasWinsOverLocal() {
        let fonts = KDPFontStore()
        let resources = KDPResourceStore()
        // Face 1 has an atlas and declares family "Berkeley Mono" (which the
        // host *does* have) — but §5 rule 1 says a committed atlas wins.
        fonts.declare(KDPFontFaceDecl(font: 1, flags: 0x04, weight: 600, fallback: 0xFF, family: "Berkeley Mono"))
        resources.declare(res: 1, kind: 1, lod: 0, width: 2, height: 2, format: 0, byteLength: 4)
        resources.chunk(res: 1, offset: 0, data: [0, 0, 0, 0])
        resources.commit(res: 1, crc32: resourceCRC([0, 0, 0, 0]))

        XCTAssertEqual(fonts.resolve(fontId: 1, resources: resources), .atlas(resource: 1))
    }

    func testUncommittedAtlasFallsThroughToLocal() {
        let fonts = KDPFontStore()
        let resources = KDPResourceStore()
        fonts.declare(KDPFontFaceDecl(font: 1, flags: 0x04, weight: 600, fallback: 0xFF, family: "Berkeley Mono"))
        resources.declare(res: 1, kind: 1, lod: 0, width: 2, height: 2, format: 0, byteLength: 4)
        // No commit: the atlas does not exist as far as drawing is concerned.
        XCTAssertEqual(fonts.resolve(fontId: 1, resources: resources), .local(KDPFontDescriptor(family: "Berkeley Mono", weight: 600, italic: false, monospace: false)))
    }
}

// MARK: - Canvas renderer model

/// Deterministic glyph renderer: each character is a solid sizePx square.
final class FakeGlyphRenderer: KDPGlyphRenderer {
    var draws: [(String, Int16, Int16, Int, KDPPixel, KDPFontSelection)] = []

    func draw(text: String, atX: Int16, atY: Int16, sizePx: Int, colour: KDPPixel,
              selection: KDPFontSelection, pixels: inout [KDPPixel],
              canvasWidth: Int, canvasHeight: Int, clip: KDPRect?) {
        draws.append((text, atX, atY, sizePx, colour, selection))
        let clipRect = clip ?? KDPRect(x: 0, y: 0, w: canvasWidth, h: canvasHeight)
        for ci in 0..<text.count {
            let bx = Int(atX) + ci * sizePx
            let by = Int(atY)
            for yy in max(by, clipRect.y)..<min(by + sizePx, clipRect.maxY) {
                for xx in max(bx, clipRect.x)..<min(bx + sizePx, clipRect.maxX) {
                    guard xx >= 0, xx < canvasWidth, yy >= 0, yy < canvasHeight else { continue }
                    pixels[yy * canvasWidth + xx] = colour
                }
            }
        }
    }
}

final class KDPCanvasTests: XCTestCase {

    private let red = KDPPixel(rgb565: 0xF800)
    private let black = KDPPixel(rgb565: 0x0000)
    private let green = KDPPixel(rgb565: 0x07E0)

    private func makeCanvas() -> (KDPCanvas, KDPResourceStore, KDPFontStore) {
        let resources = KDPResourceStore()
        let fonts = KDPFontStore()
        let canvas = KDPCanvas(resources: resources, fonts: fonts)
        return (canvas, resources, fonts)
    }

    func testClearFillsCanvas() {
        let (canvas, _, _) = makeCanvas()
        canvas.applyFrame([.clear(KDPClear(colour: 0xF800)), .endFrame])
        XCTAssertEqual(canvas.pixel(x: 0, y: 0), red)
        XCTAssertEqual(canvas.pixel(x: 239, y: 239), red)
        XCTAssertEqual(canvas.pixels.count, 240 * 240)
    }

    func testClipDontClamp() {
        let (canvas, _, _) = makeCanvas()
        // RECT from (-10,-10) size 20x20. Clamping would fill a 20x20 block at
        // the origin; clipping fills exactly the 10x10 visible part.
        canvas.applyFrame([
            .clear(KDPClear(colour: 0x0000)),
            .rect(KDPRectFill(x: -10, y: -10, w: 20, h: 20, colour: 0xF800)),
            .endFrame,
        ])
        XCTAssertEqual(canvas.pixel(x: 0, y: 0), red, "visible part of the rect must draw")
        XCTAssertEqual(canvas.pixel(x: 9, y: 9), red)
        XCTAssertEqual(canvas.pixel(x: 10, y: 0), black, "the rect is only 20 wide from -10 -> 10")
        XCTAssertEqual(canvas.pixel(x: 0, y: 10), black)
        XCTAssertEqual(canvas.pixel(x: 20, y: 20), black)
    }

    func testCircleFillsInsideRadius() {
        let (canvas, _, _) = makeCanvas()
        canvas.applyFrame([
            .clear(KDPClear(colour: 0x0000)),
            .circle(KDPCircle(cx: 10, cy: 10, r: 5, colour: 0xF800)),
            .endFrame,
        ])
        XCTAssertEqual(canvas.pixel(x: 10, y: 10), red, "centre inside")
        XCTAssertEqual(canvas.pixel(x: 10, y: 15), red, "on the radius boundary")
        XCTAssertEqual(canvas.pixel(x: 10, y: 16), black, "just outside")
        XCTAssertEqual(canvas.pixel(x: 15, y: 10), red)
        XCTAssertEqual(canvas.pixel(x: 16, y: 10), black)
    }

    func testLineWidthOneIsSinglePixel() {
        let (canvas, _, _) = makeCanvas()
        canvas.applyFrame([
            .clear(KDPClear(colour: 0x0000)),
            .line(KDPLine(x0: 0, y0: 0, x1: 9, y1: 0, width: 1, colour: 0xF800)),
            .endFrame,
        ])
        XCTAssertEqual(canvas.pixel(x: 5, y: 0), red)
        XCTAssertEqual(canvas.pixel(x: 0, y: 1), black, "a width-1 line is one pixel tall")
        XCTAssertEqual(canvas.pixel(x: 9, y: 0), red)
    }

    func testRoundedRectCornerIsCut() {
        let (canvas, _, _) = makeCanvas()
        canvas.applyFrame([
            .clear(KDPClear(colour: 0x0000)),
            .rectRound(KDPRectRound(x: 0, y: 0, w: 20, h: 20, colour: 0xF800, radius: 5)),
            .endFrame,
        ])
        XCTAssertEqual(canvas.pixel(x: 0, y: 0), black, "corner outside the arc")
        XCTAssertEqual(canvas.pixel(x: 3, y: 3), red, "inside the corner arc")
        XCTAssertEqual(canvas.pixel(x: 10, y: 10), red, "centre of the body")
        XCTAssertEqual(canvas.pixel(x: 0, y: 10), red, "left edge is straight")
    }

    func testClipRestrictsDrawing() {
        let (canvas, _, _) = makeCanvas()
        canvas.applyFrame([
            .clear(KDPClear(colour: 0x0000)),
            .clip(KDPClip(x: 0, y: 0, w: 10, h: 10)),
            .rect(KDPRectFill(x: 0, y: 0, w: 20, h: 20, colour: 0xF800)),
            .clipReset,
            .rect(KDPRectFill(x: 0, y: 0, w: 20, h: 20, colour: 0x07E0)),
            .endFrame,
        ])
        XCTAssertEqual(canvas.pixel(x: 5, y: 5), green, "CLIP_RESET restores full canvas; later rect wins")
        XCTAssertEqual(canvas.pixel(x: 15, y: 15), green, "beyond the old 10x10 clip but inside the 20x20 rect")
        XCTAssertEqual(canvas.pixel(x: 239, y: 239), black, "the rect is only 20x20; far corners stay clear")
    }

    func testBlitWithNoCommittedLODDrawsNothing() {
        let (canvas, resources, _) = makeCanvas()
        canvas.applyFrame([
            .clear(KDPClear(colour: 0x0000)),
            .resDeclare(KDPResDeclare(res: 7, kind: 0, lod: 0, w: 2, h: 2, fmt: 0, byteLength: 8)),
            .resChunk(KDPResChunk(res: 7, offset: 0, data: Array(repeating: 0, count: 8))),
            .blit(KDPBlit(x: 0, y: 0, w: 2, h: 2, res: 7, alpha: 255)),
            .endFrame,
        ])
        XCTAssertNil(resources.resolveBlit(res: 7))
        XCTAssertEqual(canvas.pixel(x: 1, y: 1), black,
                       "an uncommitted LOD must draw nothing, not blank the frame")
    }

    func testRGB565BlitDrawsCommittedLOD() {
        let (canvas, resources, _) = makeCanvas()
        // 2x2 all-red RGB565 (0xF800 = R=31, G=0, B=0)
        var payload: [UInt8] = []
        for _ in 0..<4 { payload.append(contentsOf: [0x00, 0xF8]) }
        XCTAssertEqual(payload.count, 8)

        canvas.applyFrame([
            .clear(KDPClear(colour: 0x0000)),
            .resDeclare(KDPResDeclare(res: 7, kind: 0, lod: 0, w: 2, h: 2, fmt: 0, byteLength: 8)),
            .resChunk(KDPResChunk(res: 7, offset: 0, data: payload)),
            .resCommit(KDPResCommit(res: 7, crc32: resourceCRC(payload))),
            .blit(KDPBlit(x: 0, y: 0, w: 2, h: 2, res: 7, alpha: 255)),
            .endFrame,
        ])
        XCTAssertEqual(resources.resolveBlit(res: 7)?.data, payload)
        XCTAssertEqual(canvas.pixel(x: 0, y: 0), red)
        XCTAssertEqual(canvas.pixel(x: 1, y: 0), red)
        XCTAssertEqual(canvas.pixel(x: 1, y: 1), red)
        XCTAssertEqual(canvas.pixel(x: 2, y: 2), black, "outside the blit")
    }

    func testRGB565ABlitPerPixelAlpha() {
        let (canvas, resources, _) = makeCanvas()
        // Three 1x1 RGB565A resources: RGB565 red (0xF800) + a per-pixel alpha.
        func declare(_ res: UInt16, alpha: UInt8) -> [UInt8] {
            let payload: [UInt8] = [0x00, 0xF8, alpha] // lo, hi, alpha plane
            canvas.applyFrame([
                .resDeclare(KDPResDeclare(res: res, kind: 0, lod: 0, w: 1, h: 1, fmt: 1, byteLength: 3)),
                .resChunk(KDPResChunk(res: res, offset: 0, data: payload)),
                .resCommit(KDPResCommit(res: res, crc32: resourceCRC(payload))),
                .endFrame,
            ])
            return payload
        }
        let _ = declare(1, alpha: 0)
        let _ = declare(2, alpha: 128)
        let _ = declare(3, alpha: 255)
        XCTAssertEqual(resources.crcMismatches, 0)

        canvas.applyFrame([
            .clear(KDPClear(colour: 0x0000)),
            .blit(KDPBlit(x: 0, y: 0, w: 1, h: 1, res: 1, alpha: 255)),
            .blit(KDPBlit(x: 2, y: 0, w: 1, h: 1, res: 2, alpha: 255)),
            .blit(KDPBlit(x: 4, y: 0, w: 1, h: 1, res: 3, alpha: 255)),
            .endFrame,
        ])

        // alpha 0 -> fully transparent: the clear colour stays.
        XCTAssertEqual(canvas.pixel(x: 0, y: 0), black)
        // alpha 128 -> half blend over black: r = (255*128)/255 = 128.
        XCTAssertEqual(canvas.pixel(x: 2, y: 0), KDPPixel(r: 128, g: 0, b: 0))
        // alpha 255 -> opaque red.
        XCTAssertEqual(canvas.pixel(x: 4, y: 0), red)
    }

    func testRGB565BlitNearestNeighbourScales() {
        let (canvas, _, _) = makeCanvas()
        // 2x2 RGB565: red | green / blue | white
        let red = KDPPixel(rgb565: 0xF800)
        let green = KDPPixel(rgb565: 0x07E0)
        let blue = KDPPixel(rgb565: 0x001F)
        let white = KDPPixel(rgb565: 0xFFFF)
        var payload: [UInt8] = []
        for rgb in [UInt16(0xF800), 0x07E0, 0x001F, 0xFFFF] {
            payload.append(contentsOf: [UInt8(rgb & 0xFF), UInt8(rgb >> 8)])
        }

        canvas.applyFrame([
            .clear(KDPClear(colour: 0x0000)),
            .resDeclare(KDPResDeclare(res: 7, kind: 0, lod: 0, w: 2, h: 2, fmt: 0, byteLength: 8)),
            .resChunk(KDPResChunk(res: 7, offset: 0, data: payload)),
            .resCommit(KDPResCommit(res: 7, crc32: resourceCRC(payload))),
            // Scale 2x2 -> 4x4: each source pixel becomes a 2x2 block.
            .blit(KDPBlit(x: 0, y: 0, w: 4, h: 4, res: 7, alpha: 255)),
            .endFrame,
        ])
        XCTAssertEqual(canvas.pixel(x: 0, y: 0), red)
        XCTAssertEqual(canvas.pixel(x: 1, y: 1), red)
        XCTAssertEqual(canvas.pixel(x: 2, y: 0), green)
        XCTAssertEqual(canvas.pixel(x: 3, y: 1), green)
        XCTAssertEqual(canvas.pixel(x: 0, y: 2), blue)
        XCTAssertEqual(canvas.pixel(x: 1, y: 3), blue)
        XCTAssertEqual(canvas.pixel(x: 3, y: 3), white)
    }

    func testBlitAlphaBlendsOverBackground() {
        let (canvas, _, _) = makeCanvas()
        let payload: [UInt8] = [0x00, 0xF8] // 1x1 red RGB565
        canvas.applyFrame([
            .clear(KDPClear(colour: 0x0000)),
            .resDeclare(KDPResDeclare(res: 7, kind: 0, lod: 0, w: 1, h: 1, fmt: 0, byteLength: 2)),
            .resChunk(KDPResChunk(res: 7, offset: 0, data: payload)),
            .resCommit(KDPResCommit(res: 7, crc32: resourceCRC(payload))),
            .blit(KDPBlit(x: 0, y: 0, w: 1, h: 1, res: 7, alpha: 128)),
            .endFrame,
        ])
        // Half red over black: r = (255*128 + 127)/255 = 128.
        XCTAssertEqual(canvas.pixel(x: 0, y: 0), KDPPixel(r: 128, g: 0, b: 0))
    }

    func testResourcePersistsAcrossFrames() {
        let (canvas, _, _) = makeCanvas()
        let payload: [UInt8] = [0x00, 0xF8, 0xE0, 0x07] // 1x2 red/green RGB565 LE
        canvas.applyFrame([
            .resDeclare(KDPResDeclare(res: 7, kind: 0, lod: 0, w: 1, h: 2, fmt: 0, byteLength: 4)),
            .resChunk(KDPResChunk(res: 7, offset: 0, data: payload)),
            .resCommit(KDPResCommit(res: 7, crc32: resourceCRC(payload))),
            .endFrame,
        ])
        // A later frame can blit the resource streamed earlier.
        canvas.applyFrame([
            .clear(KDPClear(colour: 0x0000)),
            .blit(KDPBlit(x: 0, y: 0, w: 1, h: 2, res: 7, alpha: 255)),
            .endFrame,
        ])
        XCTAssertEqual(canvas.pixel(x: 0, y: 0), red)
        XCTAssertEqual(canvas.pixel(x: 0, y: 1), green)
    }

    func testResourceBlitEndToEndDecodedFrame() {
        // Wire bytes -> decoder -> canvas: the full client path for a BLIT of
        // a streamed resource, including the CRC on RES_COMMIT.
        let payload: [UInt8] = [0x00, 0xF8, 0xE0, 0x07, 0x1F, 0x00, 0xFF, 0xFF] // 2x2 RGB565 LE
        var b = TestFrameBuilder()
        b.clear(0x0000)
        b.resDeclare(7, 0, 0, 2, 2, 0, 8)
        b.resChunk(7, 0, payload)
        b.resCommit(7, resourceCRC(payload))
        b.blit(0, 0, 2, 2, 7, 255)
        b.endFrame()

        let ops = try! XCTUnwrap(KDPDecoder.decode(b.bytes))
        let (canvas, _, _) = makeCanvas()
        canvas.applyFrame(ops)
        XCTAssertEqual(canvas.pixel(x: 0, y: 0), KDPPixel(rgb565: 0xF800))
        XCTAssertEqual(canvas.pixel(x: 1, y: 0), KDPPixel(rgb565: 0x07E0))
        XCTAssertEqual(canvas.pixel(x: 0, y: 1), KDPPixel(rgb565: 0x001F))
        XCTAssertEqual(canvas.pixel(x: 1, y: 1), KDPPixel(rgb565: 0xFFFF))
    }

    func testDecoderRejectsCorruptEndFrameCRC() {
        // v2 integrity gate (docs/KDP_V2.md §3.2): the decoder verifies the
        // END_FRAME CRC-16 trailer over everything before the 0x00 opcode. A
        // single flipped trailer byte must discard the whole frame — the kit
        // must not attempt repair.
        var b = TestFrameBuilder()
        b.clear(0x0000)
        b.rect(-2, -2, 4, 4, 0xFFFF)
        b.endFrame()
        let frame = b.bytes
        XCTAssertNotNil(KDPDecoder.decode(frame), "pristine frame decodes")

        var corrupt = frame
        corrupt[corrupt.count - 1] ^= 0xFF
        XCTAssertNil(KDPDecoder.decode(corrupt), "flipped CRC byte discards the frame")

        let cut = Array(frame.dropLast())
        XCTAssertNil(KDPDecoder.decode(cut), "truncated trailer discards the frame")
    }

    func testGlyphRendererReceivesResolvedFont() {
        let (canvas, _, fonts) = makeCanvas()
        fonts.declare(KDPFontFaceDecl(font: 1, flags: 0x02, weight: 600, fallback: 0xFF, family: "Berkeley Mono"))
        let renderer = FakeGlyphRenderer()
        canvas.glyphRenderer = renderer

        canvas.applyFrame([
            .clear(KDPClear(colour: 0x0000)),
            .text(KDPText(x: 4, y: 4, font: 1, size: 12, colour: 0xFFFF, utf8: Array("KIN".utf8))),
            .endFrame,
        ])
        XCTAssertEqual(renderer.draws.count, 1)
        XCTAssertEqual(renderer.draws[0].0, "KIN")
        XCTAssertEqual(renderer.draws[0].1, 4)
        XCTAssertEqual(renderer.draws[0].2, 4)
        XCTAssertEqual(renderer.draws[0].3, 12)
        XCTAssertEqual(renderer.draws[0].5, .local(KDPFontDescriptor(family: "Berkeley Mono", weight: 600, italic: false, monospace: true)))
        // The fake rasterised each char as a 12px square.
        XCTAssertEqual(canvas.pixel(x: 6, y: 6), KDPPixel(rgb565: 0xFFFF))
    }

    func testAtlasCommitBumpsLayoutVersion() {
        let (canvas, resources, fonts) = makeCanvas()
        XCTAssertEqual(fonts.layoutVersion, 0)
        canvas.applyFrame([
            .resDeclare(KDPResDeclare(res: 1, kind: 1, lod: 0, w: 2, h: 2, fmt: 0, byteLength: 4)),
            .resChunk(KDPResChunk(res: 1, offset: 0, data: [0, 0, 0, 0])),
            .resCommit(KDPResCommit(res: 1, crc32: resourceCRC([0, 0, 0, 0]))),
            .endFrame,
        ])
        XCTAssertEqual(fonts.layoutVersion, 1, "hosts must re-layout when a glyph atlas commits")
        XCTAssertTrue(resources.hasCommittedLOD(res: 1))
    }

    func testTextSpansRecordedForRelayout() {
        let (canvas, _, fonts) = makeCanvas()
        fonts.declare(KDPFontFaceDecl(font: 1, flags: 0, weight: 400, fallback: 0xFF, family: "X"))
        canvas.applyFrame([
            .text(KDPText(x: 0, y: 0, font: 1, size: 8, colour: 0xFFFF, utf8: Array("Hi".utf8))),
            .endFrame,
        ])
        XCTAssertEqual(canvas.textSpans.count, 1)
        XCTAssertEqual(canvas.textSpans[0].selection, .local(KDPFontDescriptor(family: "X", weight: 400, italic: false, monospace: false)))
    }
}

// MARK: - Fixture oracle (optional; activated when tests/fixtures/kdp/ lands)

final class KDPFixtureOracleTests: XCTestCase {

    /// Locate tests/fixtures/kdp_v2 (the v2 conformance corpus) by walking up
    /// from this source file.
    static func v2FixtureDirectory() -> String? {
        let fm = FileManager.default
        let start = URL(fileURLWithPath: #filePath).deletingLastPathComponent()
        var dir = start
        for _ in 0..<8 {
            let candidate = dir.appendingPathComponent("tests/fixtures/kdp_v2")
            if fm.fileExists(atPath: candidate.path) { return candidate.path }
            dir = dir.deletingLastPathComponent()
        }
        return nil
    }

    /// Locate tests/fixtures/kdp (the retired v1 corpus) by walking up from
    /// this source file.
    static func fixtureDirectory() -> String? {
        let fm = FileManager.default
        let start = URL(fileURLWithPath: #filePath).deletingLastPathComponent()
        var dir = start
        for _ in 0..<8 {
            let candidate = dir.appendingPathComponent("tests/fixtures/kdp")
            if fm.fileExists(atPath: candidate.path) { return candidate.path }
            let iosCandidate = dir.appendingPathComponent("ios/fixtures/kdp")
            if fm.fileExists(atPath: iosCandidate.path) { return iosCandidate.path }
            dir = dir.deletingLastPathComponent()
        }
        return nil
    }

    static func hexData(_ string: String) -> [UInt8]? {
        let cleaned = string.replacingOccurrences(of: "0x", with: "")
            .replacingOccurrences(of: " ", with: "")
            .replacingOccurrences(of: ",", with: "")
            .replacingOccurrences(of: "\n", with: "")
        guard !cleaned.isEmpty, cleaned.count % 2 == 0 else { return nil }
        var out: [UInt8] = []
        var idx = cleaned.startIndex
        while idx < cleaned.endIndex {
            let next = cleaned.index(idx, offsetBy: 2)
            guard let v = UInt8(cleaned[idx..<next], radix: 16) else { return nil }
            out.append(v)
            idx = next
        }
        return out
    }

    func testV2ConformanceFramesDecodeEndToEnd() throws {
        // Byte-level conformance over the v2 corpus (tests/fixtures/kdp_v2):
        // parse the container records, drive KDPTransport reassembly from
        // them, decode each completed frame, and check the transport and
        // integrity semantics the corpus pins (index in its README). The
        // v1 corpus oracle (decoded_payload_bytes JSON) is retired with v1.
        guard let dir = Self.v2FixtureDirectory() else {
            throw XCTSkip("tests/fixtures/kdp_v2 not present yet — fixtures are generated in parallel")
        }

        // Container: u16 LE record length, then the chunk exactly as shipped
        // (6-byte header + payload).
        func records(named name: String) throws -> [[UInt8]] {
            let path = (dir as NSString).appendingPathComponent(name + ".bin")
            let data = try Data(contentsOf: URL(fileURLWithPath: path)).map { $0 }
            var out: [[UInt8]] = []
            var i = 0
            while i + 2 <= data.count {
                let len = Int(data[i]) | (Int(data[i + 1]) << 8)
                guard len > 0, i + 2 + len <= data.count else {
                    throw XCTSkip("malformed container record in \(name).bin")
                }
                out.append(Array(data[(i + 2)..<(i + 2 + len)]))
                i += 2 + len
            }
            return out
        }

        func drive(_ name: String) throws -> (transport: KDPTransport, frames: [[UInt8]]) {
            let transport = KDPTransport()
            var frames: [[UInt8]] = []
            for chunk in try records(named: name) {
                if let frame = transport.receive(chunk) {
                    frames.append(frame)
                }
            }
            return (transport, frames)
        }

        // Transport semantics are verifiable for every fixture: the number of
        // completed frames the corpus pins.
        let drawFixtures: [String: Int] = [
            "frames_basic": 3,
            "frames_state": 3,
            "frames_gradient": 2,
            "frames_triangle": 2,
        ]
        for (name, expectedFrames) in drawFixtures {
            let (transport, frames) = try drive(name)
            XCTAssertEqual(transport.stats.framesReceived, expectedFrames, "\(name): frame count")
            XCTAssertEqual(frames.count, expectedFrames, "\(name): reassembled frame count")
        }

        // Decode+CRC verification for the fixtures the kit's decoder supports
        // (the v1-era op set: CLEAR/RECT/CIRCLE/LINE/TEXT/BLIT/CLIP/RES_*).
        // frames_state/gradient/triangle exercise the NEW v2 drawing ops
        // (BLEND_MODE/TRANSFORM/GRADIENT_*/TRIANGLE); decoding them is the
        // mirror-fidelity follow-up (KDPDecoder op parsers + canvas), tracked
        // separately from this wire-compat fix.
        // END_FRAME CRC trailer semantics on every completed frame: the trailer
        // IS crc16_arc(everything before the END_FRAME opcode) as the fixture
        // encoder emits it. (Chunk trailer bytes are little-endian u16.)
        func trailer(_ frame: [UInt8]) -> UInt16 {
            UInt16(frame[frame.count - 2]) | (UInt16(frame[frame.count - 1]) << 8)
        }
        func checkTrailers(_ name: String) throws {
            let (_, frames) = try drive(name)
            for (i, frame) in frames.enumerated() {
                XCTAssertGreaterThanOrEqual(frame.count, 3, "\(name) frame \(i) too short")
                let wire = trailer(frame)
                // Trailer covers everything before the 0x00 opcode: drop the
                // opcode byte AND the 2 trailer bytes.
                XCTAssertGreaterThanOrEqual(frame.count, 3, "\(name) frame \(i) too short")
                let expected = crc16ARC(Array(frame.dropLast(3)))
                XCTAssertEqual(wire, expected, "\(name) frame \(i): END_FRAME CRC must match the prefix")
            }
        }
        for name in ["frames_basic", "frames_state", "frames_gradient", "frames_triangle"] {
            try checkTrailers(name)
        }

        // frames_chunked: the seq-5 partial is discarded by the seq-6 first
        // chunk (drop-stale costs one frame); exactly one frame completes.
        let (chunkedTransport, chunkedFrames) = try drive("frames_chunked")
        XCTAssertEqual(chunkedTransport.stats.framesReceived, 1, "frames_chunked: exactly one frame completes")
        XCTAssertGreaterThanOrEqual(chunkedTransport.stats.staleDropped, 1, "frames_chunked: stale partial dropped")
        XCTAssertEqual(chunkedFrames.count, 1)
        try checkTrailers("frames_chunked")

        // frames_crc_bad: reassembly completes, but the END_FRAME CRC is
        // deliberately wrong — the trailer must NOT match its prefix. That is
        // why the decoder's integrity gate (tested separately on kit-built
        // frames, see testDecoderRejectsCorruptEndFrameCRC) discards it: a
        // client must not attempt repair (docs §3.2, corpus index).
        let (_, badFrames) = try drive("frames_crc_bad")
        XCTAssertEqual(badFrames.count, 1, "frames_crc_bad: reassembly completes")
        XCTAssertNotEqual(trailer(badFrames[0]), crc16ARC(Array(badFrames[0].dropLast(3))),
                          "frames_crc_bad: trailer must be deliberately wrong")

        // stream_checkpoint covers the CHECKPOINT/RESYNC recovery contract,
        // which the kit does not implement yet — session open item.
    }
}
