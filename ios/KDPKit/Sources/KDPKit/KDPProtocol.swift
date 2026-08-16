//
// KDPProtocol.swift — wire definitions for KDP v1 (KIN Display Protocol).
//
// Byte-exact Swift port of src/kdp_protocol.h. The load-bearing contract is
// `KDPProtocol.opPayloadLength(_:_:)`, which MUST match the C function
// `kdp_op_payload_length()` byte-for-byte — a client decoder walks a display
// list using nothing else, so any divergence makes the stream undecodable from
// the first mismatched opcode.
//
// Wire conventions (frozen, v2):
//   * Little-endian throughout. No alignment is assumed.
//   * Colours are RGB565 (0xRRRRRGGGGGBBBBB).
//   * Coordinates are signed 16-bit and may fall outside the canvas; clients
//     clip, they never clamp.
//   * Opcodes 0x00-0xBF (core) have a frozen length table.
//   * Opcodes 0xC0-0xFF (extension) carry an explicit u8 payload length, so any
//     decoder can step over them blind.
//
// This file imports nothing beyond Foundation (for Data/String bridging). It is
// pure Swift and safe to share between macOS host tests and the iOS mirror app.

import Foundation

/// Namespaced protocol constants. All values mirror `src/kdp_protocol.h`.
public enum KDPProtocol {
    /// KDP_VERSION — bumped only for a breaking change.
    public static let version: UInt8 = 2

    /// Panel geometry the protocol is specified against.
    public static let canvasWidth: Int = 240
    public static let canvasHeight: Int = 240

    /// Transport header size in bytes.
    public static let chunkHeaderSize: Int = 6

    /// `flags` bit 0 — marks the last chunk of a frame.
    public static let chunkFlagFinal: UInt8 = 0x01

    /// chunk_count is a u8, so this bounds a single frame.
    public static let maxChunksPerFrame: Int = 255

    /// Longest UTF-8 byte string a single TEXT op can carry.
    public static let textMaxBytes: Int = 255

    /// First opcode of the extension range.
    public static let extensionFirst: UInt8 = 0xC0

    /// Terminates a font fallback chain: resolve against the client system font.
    public static let fontFallbackSystem: UInt8 = 0xFF

    /// Resource kinds (RES_DECLARE `kind` field).
    public static let resKindImage: UInt8 = 0
    public static let resKindGlyphAtlas: UInt8 = 1

    /// Resource payload formats (RES_DECLARE `format` field).
    public static let resFormatRGB565: UInt8 = 0
    public static let resFormatRGB565A: UInt8 = 1 /// RGB565 followed by an 8-bit alpha plane
    public static let resFormatJPEG: UInt8 = 2
    public static let resFormatPNG: UInt8 = 3

    /// Levels of detail. LOD 0 is the thumbnail; higher LODs replace it once
    /// committed. A client renders the highest committed LOD only.
    public static let lodThumbnail: UInt8 = 0
    public static let lodMax: UInt8 = 3

    /// Font flags (FONT_FACE `flags` field).
    public static let fontFlagItalic: UInt8 = 0x01
    public static let fontFlagMonospace: UInt8 = 0x02
    /// The device streams a glyph atlas for this face; prefer it once committed.
    public static let fontFlagHasAtlas: UInt8 = 0x04
}

// >>> GENERATED from tools/kdp_table.py — do not edit by hand.
// GENERATED from tools/kdp_table.py — do not edit by hand.
// Regenerate with: python3 tools/gen_kdp_tables.py
//
// KDP v2 opcode enum + frozen core length table, generated from
// tools/kdp_table.py. Raw values mirror the `kdp_opcode_t` enum in
// src/kdp_protocol_table.inc exactly.
/// Opcodes. Raw values mirror the `kdp_opcode_t` enum exactly.
public enum KDPOpcode: UInt8, Equatable, CaseIterable, Sendable {
    // --- core drawing, 0x00-0x3F ---
    case endFrame = 0x00
    case clear = 0x01
    case rect = 0x02
    case rectRound = 0x03
    case circle = 0x04
    case line = 0x05
    case text = 0x06
    case blit = 0x07
    case triangle = 0x08
    case gradientLinear = 0x09
    case gradientRadial = 0x0A

    // --- render state, 0x40-0x7F ---
    case clip = 0x40
    case clipReset = 0x41
    case blendMode = 0x42
    case transform = 0x43
    case transformReset = 0x44

    // --- resource streaming, 0x80-0xBF ---
    case resDeclare = 0x80
    case resChunk = 0x81
    case resCommit = 0x82
    case resEvict = 0x83
    case fontFace = 0x84

    // --- extension range, 0xC0-0xFF ---
    // Pinned by the firmware (KDP_V2.md sections 3.4/3.5); the length
    // walk skips them blind via their explicit u8 length byte.
    case inputDesc = 0xC0
    case inputState = 0xC1

    /// True for the extension range 0xC0-0xFF.
    public var isExtension: Bool { rawValue >= KDPProtocol.extensionFirst }
}

/// The frozen core length table, as `kdp_op_payload_length()`.
///
/// - Parameters:
///   - opcode: the opcode byte.
///   - payload: the bytes that follow the opcode (`available` in the C port).
/// - Returns: the payload length in bytes, or `nil` when the opcode is unknown
///   (outside the frozen table) or when `payload` is too short to determine the
///   length of a variable-length opcode.
public enum KDPProtocolLength {
    public static func length(for opcode: UInt8, payload: [UInt8]) -> Int? {
        let available = payload.count

        // Extension opcodes report the length stored in their first payload
        // byte, plus that byte itself.
        if opcode >= KDPProtocol.extensionFirst {
            guard available >= 1 else { return nil }
            return Int(payload[0]) + 1
        }

        switch opcode {
        case KDPOpcode.clipReset.rawValue, KDPOpcode.transformReset.rawValue:
            return 0
        case KDPOpcode.blendMode.rawValue:
            return 1
        case KDPOpcode.endFrame.rawValue, KDPOpcode.clear.rawValue, KDPOpcode.resEvict.rawValue:
            return 2
        case KDPOpcode.resCommit.rawValue:
            return 6
        case KDPOpcode.circle.rawValue, KDPOpcode.clip.rawValue:
            return 8
        case KDPOpcode.rect.rawValue:
            return 10
        case KDPOpcode.rectRound.rawValue, KDPOpcode.line.rawValue, KDPOpcode.blit.rawValue:
            return 11
        case KDPOpcode.resDeclare.rawValue:
            return 13
        case KDPOpcode.triangle.rawValue:
            return 14
        case KDPOpcode.transform.rawValue:
            return 36
        case KDPOpcode.text.rawValue:
            guard available >= 9 else { return nil }
            return 9 + Int(payload[8])
        case KDPOpcode.gradientLinear.rawValue:
            guard available >= 9 else { return nil }
            return 10 + 3 * Int(payload[8])
        case KDPOpcode.gradientRadial.rawValue:
            guard available >= 7 else { return nil }
            return 8 + 3 * Int(payload[6])
        case KDPOpcode.resChunk.rawValue:
            guard available >= 8 else { return nil }
            return 8 + Int(payload[6]) + (Int(payload[7]) << 8)
        case KDPOpcode.fontFace.rawValue:
            guard available >= 6 else { return nil }
            return 6 + Int(payload[5])
        default:
            return nil
        }
    }
}
// <<< END GENERATED (tools/kdp_table.py)

// MARK: - Little-endian byte reader

/// Sequential little-endian reader over an opcode payload. All multi-byte
/// fields are written byte-wise on the wire, so no alignment is assumed.
public struct KDPByteReader {
    public let bytes: [UInt8]
    public private(set) var index: Int = 0

    public init(_ bytes: [UInt8]) {
        self.bytes = bytes
    }

    public var remaining: Int { bytes.count - index }
    public var isAtEnd: Bool { index >= bytes.count }

    public mutating func u8() -> UInt8? {
        guard index < bytes.count else { return nil }
        defer { index += 1 }
        return bytes[index]
    }

    public mutating func u16LE() -> UInt16? {
        guard index + 2 <= bytes.count else { return nil }
        let lo = UInt16(bytes[index])
        let hi = UInt16(bytes[index + 1])
        index += 2
        return lo | (hi << 8)
    }

    public mutating func i16LE() -> Int16? {
        u16LE().map { Int16(bitPattern: $0) }
    }

    public mutating func u32LE() -> UInt32? {
        guard index + 4 <= bytes.count else { return nil }
        let b0 = UInt32(bytes[index])
        let b1 = UInt32(bytes[index + 1])
        let b2 = UInt32(bytes[index + 2])
        let b3 = UInt32(bytes[index + 3])
        index += 4
        return b0 | (b1 << 8) | (b2 << 16) | (b3 << 24)
    }

    public mutating func byteSlice(_ count: Int) -> [UInt8]? {
        guard count >= 0, index + count <= bytes.count else { return nil }
        defer { index += count }
        return Array(bytes[index..<(index + count)])
    }

    /// The remaining bytes without advancing (used to probe length headers).
    public var remainingBytes: [UInt8] { Array(bytes[index...]) }
}

// MARK: - Opcode payload structs

/// Payload of CLEAR (0x01): `u16 colour`.
public struct KDPClear: Equatable, Sendable {
    public let colour: UInt16
    public init(colour: UInt16) { self.colour = colour }
}

/// Payload of RECT (0x02): `i16 x, y · u16 w, h, colour`.
public struct KDPRectFill: Equatable, Sendable {
    public let x: Int16
    public let y: Int16
    public let w: UInt16
    public let h: UInt16
    public let colour: UInt16
    public init(x: Int16, y: Int16, w: UInt16, h: UInt16, colour: UInt16) {
        self.x = x; self.y = y; self.w = w; self.h = h; self.colour = colour
    }
}

/// Payload of RECT_ROUND (0x03): as RECT + `u8 radius`.
public struct KDPRectRound: Equatable, Sendable {
    public let x: Int16
    public let y: Int16
    public let w: UInt16
    public let h: UInt16
    public let colour: UInt16
    public let radius: UInt8
    public init(x: Int16, y: Int16, w: UInt16, h: UInt16, colour: UInt16, radius: UInt8) {
        self.x = x; self.y = y; self.w = w; self.h = h; self.colour = colour; self.radius = radius
    }
}

/// Payload of CIRCLE (0x04): `i16 cx, cy · u16 r, colour`.
public struct KDPCircle: Equatable, Sendable {
    public let cx: Int16
    public let cy: Int16
    public let r: UInt16
    public let colour: UInt16
    public init(cx: Int16, cy: Int16, r: UInt16, colour: UInt16) {
        self.cx = cx; self.cy = cy; self.r = r; self.colour = colour
    }
}

/// Payload of LINE (0x05): `i16 x0,y0,x1,y1 · u8 width · u16 colour`.
public struct KDPLine: Equatable, Sendable {
    public let x0: Int16
    public let y0: Int16
    public let x1: Int16
    public let y1: Int16
    public let width: UInt8
    public let colour: UInt16
    public init(x0: Int16, y0: Int16, x1: Int16, y1: Int16, width: UInt8, colour: UInt16) {
        self.x0 = x0; self.y0 = y0; self.x1 = x1; self.y1 = y1; self.width = width; self.colour = colour
    }
}

/// Payload of TEXT (0x06): `i16 x, y · u8 font, size · u16 colour · u8 n · u8[n] UTF-8`.
public struct KDPText: Equatable, Sendable {
    public let x: Int16
    public let y: Int16
    public let font: UInt8
    public let size: UInt8
    public let colour: UInt16
    public let utf8: [UInt8]
    public init(x: Int16, y: Int16, font: UInt8, size: UInt8, colour: UInt16, utf8: [UInt8]) {
        self.x = x; self.y = y; self.font = font; self.size = size; self.colour = colour; self.utf8 = utf8
    }

    /// The text decoded as a Swift String, substituting U+FFFD for malformed
    /// input rather than rejecting the frame (matches the C encoder contract).
    public var string: String {
        String(decoding: utf8, as: UTF8.self)
    }
}

/// Payload of BLIT (0x07): `i16 x, y · u16 w, h, res · u8 alpha`.
public struct KDPBlit: Equatable, Sendable {
    public let x: Int16
    public let y: Int16
    public let w: UInt16
    public let h: UInt16
    public let res: UInt16
    public let alpha: UInt8
    public init(x: Int16, y: Int16, w: UInt16, h: UInt16, res: UInt16, alpha: UInt8) {
        self.x = x; self.y = y; self.w = w; self.h = h; self.res = res; self.alpha = alpha
    }
}

/// Payload of CLIP (0x40): `i16 x, y · u16 w, h`.
public struct KDPClip: Equatable, Sendable {
    public let x: Int16
    public let y: Int16
    public let w: UInt16
    public let h: UInt16
    public init(x: Int16, y: Int16, w: UInt16, h: UInt16) {
        self.x = x; self.y = y; self.w = w; self.h = h
    }
}

/// Payload of RES_DECLARE (0x80): `u16 res · u8 kind, lod · u16 w, h · u8 fmt · u32 bytes`.
public struct KDPResDeclare: Equatable, Sendable {
    public let res: UInt16
    public let kind: UInt8
    public let lod: UInt8
    public let w: UInt16
    public let h: UInt16
    public let fmt: UInt8
    public let byteLength: UInt32
    public init(res: UInt16, kind: UInt8, lod: UInt8, w: UInt16, h: UInt16, fmt: UInt8, byteLength: UInt32) {
        self.res = res; self.kind = kind; self.lod = lod
        self.w = w; self.h = h; self.fmt = fmt; self.byteLength = byteLength
    }
}

/// Payload of RES_CHUNK (0x81): `u16 res · u32 offset · u16 n · u8[n] data`.
public struct KDPResChunk: Equatable, Sendable {
    public let res: UInt16
    public let offset: UInt32
    public let data: [UInt8]
    public init(res: UInt16, offset: UInt32, data: [UInt8]) {
        self.res = res; self.offset = offset; self.data = data
    }
}

/// Payload of RES_COMMIT (0x82): `u16 res · u32 crc32`.
public struct KDPResCommit: Equatable, Sendable {
    public let res: UInt16
    public let crc32: UInt32
    public init(res: UInt16, crc32: UInt32) {
        self.res = res; self.crc32 = crc32
    }
}

/// Payload of RES_EVICT (0x83): `u16 res`.
public struct KDPResEvict: Equatable, Sendable {
    public let res: UInt16
    public init(res: UInt16) { self.res = res }
}

/// Payload of FONT_FACE (0x84): `u8 font, flags · u16 weight · u8 fallback · u8 n · char[n] family`.
public struct KDPFontFace: Equatable, Sendable {
    public let font: UInt8
    public let flags: UInt8
    public let weight: UInt16
    public let fallback: UInt8
    public let family: [UInt8]
    public init(font: UInt8, flags: UInt8, weight: UInt16, fallback: UInt8, family: [UInt8]) {
        self.font = font; self.flags = flags; self.weight = weight; self.fallback = fallback; self.family = family
    }

    public var familyString: String { String(decoding: family, as: UTF8.self) }
    public var hasAtlas: Bool { flags & KDPProtocol.fontFlagHasAtlas != 0 }
    public var isItalic: Bool { flags & KDPProtocol.fontFlagItalic != 0 }
    public var isMonospace: Bool { flags & KDPProtocol.fontFlagMonospace != 0 }
}

/// Payload of an extension opcode (0xC0-0xFF): `u8 n · u8[n] payload`.
public struct KDPExtension: Equatable, Sendable {
    public let opcode: UInt8
    public let payload: [UInt8]
    public init(opcode: UInt8, payload: [UInt8]) {
        self.opcode = opcode; self.payload = payload
    }
}

// MARK: - Decoded op

/// A fully decoded operation, as produced by `KDPDecoder.decode`.
public enum KDPOp: Equatable, Sendable {
    case endFrame
    case clear(KDPClear)
    case rect(KDPRectFill)
    case rectRound(KDPRectRound)
    case circle(KDPCircle)
    case line(KDPLine)
    case text(KDPText)
    case blit(KDPBlit)
    case clip(KDPClip)
    case clipReset
    case resDeclare(KDPResDeclare)
    case resChunk(KDPResChunk)
    case resCommit(KDPResCommit)
    case resEvict(KDPResEvict)
    case fontFace(KDPFontFace)
    case `extension`(KDPExtension)

    /// The opcode byte that produced this op.
    public var opcode: UInt8 {
        switch self {
        case .endFrame: return KDPOpcode.endFrame.rawValue
        case .clear: return KDPOpcode.clear.rawValue
        case .rect: return KDPOpcode.rect.rawValue
        case .rectRound: return KDPOpcode.rectRound.rawValue
        case .circle: return KDPOpcode.circle.rawValue
        case .line: return KDPOpcode.line.rawValue
        case .text: return KDPOpcode.text.rawValue
        case .blit: return KDPOpcode.blit.rawValue
        case .clip: return KDPOpcode.clip.rawValue
        case .clipReset: return KDPOpcode.clipReset.rawValue
        case .resDeclare: return KDPOpcode.resDeclare.rawValue
        case .resChunk: return KDPOpcode.resChunk.rawValue
        case .resCommit: return KDPOpcode.resCommit.rawValue
        case .resEvict: return KDPOpcode.resEvict.rawValue
        case .fontFace: return KDPOpcode.fontFace.rawValue
        case .extension(let ext): return ext.opcode
        }
    }
}

// MARK: - RGB565 helpers (mirror of kdp_rgb565 / kdp_rgb565_from_rgba8888)

/// Pack 8-8-8 into the RGB565 the wire and panel both use.
public func kdpRGB565(red: UInt8, green: UInt8, blue: UInt8) -> UInt16 {
    let r = UInt16(red & 0xF8) << 8
    let g = UInt16(green & 0xFC) << 3
    let b = UInt16(blue >> 3)
    return r | g | b
}

/// Pack a 0xRRGGBBAA value into RGB565, alpha discarded.
///
/// Note the byte order: this is NemaGFX's convention (0xRRGGBBAA, NOT
/// 0xAARRGGBB) — having two colour conventions in one codebase is how a mirror
/// ends up with red and blue swapped relative to the panel.
public func kdpRGB565(fromRGBA8888 rgba: UInt32) -> UInt16 {
    kdpRGB565(
        red: UInt8((rgba >> 24) & 0xFF),
        green: UInt8((rgba >> 16) & 0xFF),
        blue: UInt8((rgba >> 8) & 0xFF)
    )
}

/// Expand a 5-6-5 value to 8-8-8 with full alpha.
public func kdpRGB888(fromRGB565 rgb565: UInt16) -> (r: UInt8, g: UInt8, b: UInt8) {
    let r5 = (rgb565 >> 11) & 0x1F
    let g6 = (rgb565 >> 5) & 0x3F
    let b5 = rgb565 & 0x1F
    let r = UInt8((r5 << 3) | (r5 >> 2))
    let g = UInt8((g6 << 2) | (g6 >> 4))
    let b = UInt8((b5 << 3) | (b5 >> 2))
    return (r, g, b)
}
