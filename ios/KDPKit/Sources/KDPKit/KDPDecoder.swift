//
// KDPDecoder.swift — walks a transport-reassembled frame payload into [KDPOp].
//
// This is the byte-exact port of the C walk in tests/test_kdp_encoder.c:
// the decoder knows nothing but the frozen length table (KDPProtocolLength)
// and the payload layouts. Unknown extension opcodes (0xC0-0xFF) are stepped
// over blind — that is the forward-compatibility contract of §3.2.
//
// Failure semantics (mirroring "a lost chunk costs one frame"):
//   * An opcode in the core range that is not in the frozen table -> nil
//     (the stream is undecodable; drop the frame).
//   * A payload truncated by the wire -> nil.
//   * No trailing END_FRAME -> nil (incomplete frame).
//   * Bytes remaining after END_FRAME -> nil (trailing garbage, matches the
//     C walk test asserting cursor == total).
//
// The frame payload passed in here is the transport-reassembled *display list*,
// which never includes the 4-byte chunk header — KDPTransport strips that.

public enum KDPDecoder {

    /// Decode a complete frame display list into ops.
    ///
    /// - Parameter frame: the reassembled frame payload (no transport header).
    /// - Returns: the ops including a trailing `.endFrame`, or nil when the
    ///   frame is malformed or incomplete.
    public static func decode(_ frame: [UInt8]) -> [KDPOp]? {
        var reader = KDPByteReader(frame)
        var ops: [KDPOp] = []
        var sawEnd = false

        while true {
            // END_FRAME's CRC covers everything BEFORE the 0x00 opcode byte
            // (docs/KDP_V2.md §3.2; fixture end_frame()), so capture the
            // reader position before consuming the opcode.
            let opcodeStart = reader.index
            guard let opcodeByte = reader.u8() else { break }
            guard let length = KDPProtocolLength.length(for: opcodeByte, payload: reader.remainingBytes) else {
                return nil
            }
            guard let payloadBytes = reader.byteSlice(length) else {
                return nil
            }
            guard let op = Self.parse(opcode: opcodeByte, payload: payloadBytes) else {
                return nil
            }
            ops.append(op)

            if opcodeByte == KDPOpcode.endFrame.rawValue {
                // v2 integrity (docs/KDP_V2.md §3.2): END_FRAME carries the
                // u16 CRC-16/ARC of everything before the 0x00 opcode. A
                // mismatch is a corrupt/foreign frame — discard it. (kit's
                // v1 predecessor had a bare 0x00 and skipped the check.)
                guard payloadBytes.count == 2 else { return nil }
                let wire = UInt16(payloadBytes[0]) | (UInt16(payloadBytes[1]) << 8)
                guard wire == KDPCRC16.arc(Array(frame[..<opcodeStart])) else {
                    return nil
                }
                sawEnd = true
                break
            }
        }

        // A frame without END_FRAME is incomplete and must be discarded.
        guard sawEnd else { return nil }
        // END_FRAME must terminate the display list exactly.
        guard reader.isAtEnd else { return nil }
        return ops
    }

    /// Parse one opcode's payload into a KDPOp. Returns nil for an opcode the
    /// frozen table cannot map to a payload layout.
    private static func parse(opcode: UInt8, payload: [UInt8]) -> KDPOp? {
        var r = KDPByteReader(payload)
        switch opcode {
        case KDPOpcode.endFrame.rawValue:
            return .endFrame

        case KDPOpcode.clear.rawValue:
            guard let colour = r.u16LE() else { return nil }
            return .clear(KDPClear(colour: colour))

        case KDPOpcode.rect.rawValue:
            guard let x = r.i16LE(), let y = r.i16LE(),
                  let w = r.u16LE(), let h = r.u16LE(), let colour = r.u16LE() else { return nil }
            return .rect(KDPRectFill(x: x, y: y, w: w, h: h, colour: colour))

        case KDPOpcode.rectRound.rawValue:
            guard let x = r.i16LE(), let y = r.i16LE(),
                  let w = r.u16LE(), let h = r.u16LE(), let colour = r.u16LE(),
                  let radius = r.u8() else { return nil }
            return .rectRound(KDPRectRound(x: x, y: y, w: w, h: h, colour: colour, radius: radius))

        case KDPOpcode.circle.rawValue:
            guard let cx = r.i16LE(), let cy = r.i16LE(),
                  let radius = r.u16LE(), let colour = r.u16LE() else { return nil }
            return .circle(KDPCircle(cx: cx, cy: cy, r: radius, colour: colour))

        case KDPOpcode.line.rawValue:
            guard let x0 = r.i16LE(), let y0 = r.i16LE(),
                  let x1 = r.i16LE(), let y1 = r.i16LE(),
                  let width = r.u8(), let colour = r.u16LE() else { return nil }
            return .line(KDPLine(x0: x0, y0: y0, x1: x1, y1: y1, width: width, colour: colour))

        case KDPOpcode.text.rawValue:
            guard let x = r.i16LE(), let y = r.i16LE(),
                  let font = r.u8(), let size = r.u8(),
                  let colour = r.u16LE(), let len = r.u8(),
                  let utf8 = r.byteSlice(Int(len)) else { return nil }
            return .text(KDPText(x: x, y: y, font: font, size: size, colour: colour, utf8: utf8))

        case KDPOpcode.blit.rawValue:
            guard let x = r.i16LE(), let y = r.i16LE(),
                  let w = r.u16LE(), let h = r.u16LE(),
                  let res = r.u16LE(), let alpha = r.u8() else { return nil }
            return .blit(KDPBlit(x: x, y: y, w: w, h: h, res: res, alpha: alpha))

        case KDPOpcode.clip.rawValue:
            guard let x = r.i16LE(), let y = r.i16LE(),
                  let w = r.u16LE(), let h = r.u16LE() else { return nil }
            return .clip(KDPClip(x: x, y: y, w: w, h: h))

        case KDPOpcode.clipReset.rawValue:
            return .clipReset

        case KDPOpcode.resDeclare.rawValue:
            guard let res = r.u16LE(), let kind = r.u8(), let lod = r.u8(),
                  let w = r.u16LE(), let h = r.u16LE(), let fmt = r.u8(),
                  let byteLength = r.u32LE() else { return nil }
            return .resDeclare(KDPResDeclare(res: res, kind: kind, lod: lod, w: w, h: h, fmt: fmt, byteLength: byteLength))

        case KDPOpcode.resChunk.rawValue:
            guard let res = r.u16LE(), let offset = r.u32LE(),
                  let len = r.u16LE(), let data = r.byteSlice(Int(len)) else { return nil }
            return .resChunk(KDPResChunk(res: res, offset: offset, data: data))

        case KDPOpcode.resCommit.rawValue:
            guard let res = r.u16LE(), let crc32 = r.u32LE() else { return nil }
            return .resCommit(KDPResCommit(res: res, crc32: crc32))

        case KDPOpcode.resEvict.rawValue:
            guard let res = r.u16LE() else { return nil }
            return .resEvict(KDPResEvict(res: res))

        case KDPOpcode.fontFace.rawValue:
            guard let font = r.u8(), let flags = r.u8(),
                  let weight = r.u16LE(), let fallback = r.u8(),
                  let len = r.u8(), let family = r.byteSlice(Int(len)) else { return nil }
            return .fontFace(KDPFontFace(font: font, flags: flags, weight: weight, fallback: fallback, family: family))

        default:
            // Extension opcodes: the walk consumed `n + 1` payload bytes, the
            // first of which is the explicit length byte. The op carries the
            // remaining `n` opaque data bytes (what the emitter intended to
            // send), matching kdp_encode_extension's payload argument.
            if opcode >= KDPProtocol.extensionFirst {
                let data = payload.count > 1 ? Array(payload.dropFirst()) : []
                return .extension(KDPExtension(opcode: opcode, payload: data))
            }
            return nil
        }
    }
}
