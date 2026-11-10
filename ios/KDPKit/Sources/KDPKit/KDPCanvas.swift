//
// KDPCanvas.swift — renderer model for the KDP v1 display list.
//
// Pure Swift: no UIKit, no AppKit, no CoreGraphics. KDPKit rasterises shapes
// (clear/rect/rounded-rect/circle/line and RGB565/RGB565A blits) into a
// row-major [KDPPixel] framebuffer itself; TEXT glyph rasterisation and
// JPEG/PNG decoding are delegated to protocols the host app implements
// (KINView supplies real SwiftUI drawing). This keeps the model deterministic
// and host-testable while leaving presentation to the platform.
//
// Semantics mirrored from docs/KDP.md:
//   * 240x240 canvas. Coordinates are signed; every draw CLIPS to the canvas
//     and the current CLIP rect — never clamps.
//   * A BLIT of a resource with no committed LOD draws nothing.
//   * TEXT resolves the §5 font fallback chain through KDPFontStore; hosts
//     re-layout when `fonts.layoutVersion` changes (bumped on glyph-atlas
//     commit).

import Foundation

// MARK: - Fonts (§5)

/// A declared font face (FONT_FACE op payload, decoded).
public struct KDPFontFaceDecl: Equatable, Sendable {
    public let font: UInt8
    public let flags: UInt8
    public let weight: UInt16
    public let fallback: UInt8
    public let family: String

    public init(font: UInt8, flags: UInt8, weight: UInt16, fallback: UInt8, family: String) {
        self.font = font; self.flags = flags; self.weight = weight; self.fallback = fallback; self.family = family
    }

    public var hasAtlas: Bool { flags & KDPProtocol.fontFlagHasAtlas != 0 }
    public var isItalic: Bool { flags & KDPProtocol.fontFlagItalic != 0 }
    public var isMonospace: Bool { flags & KDPProtocol.fontFlagMonospace != 0 }
}

/// A local-font candidate for §5 rule 2: family + weight + italic/monospace.
public struct KDPFontDescriptor: Equatable, Sendable {
    public let family: String
    public let weight: UInt16
    public let italic: Bool
    public let monospace: Bool

    public init(family: String, weight: UInt16, italic: Bool, monospace: Bool) {
        self.family = family; self.weight = weight; self.italic = italic; self.monospace = monospace
    }
}

/// The outcome of resolving a TEXT op's font (§5 resolution order).
public enum KDPFontSelection: Equatable, Sendable {
    /// A committed glyph atlas for the face — the highest-priority source.
    case atlas(resource: UInt16)
    /// A local font matching family + weight + style flags.
    case local(KDPFontDescriptor)
    /// The client's system font.
    case system
}

/// Font registry implementing the §5 fallback chain.
public final class KDPFontStore {
    private var faces: [UInt8: KDPFontFaceDecl] = [:]

    /// Increments whenever a glyph atlas commits; hosts re-layout on change.
    public private(set) var layoutVersion: Int = 0

    /// The host decides whether a local family actually exists. Default: yes.
    /// Tests override this to drive the fallback chain.
    public var localFontMatcher: (KDPFontDescriptor) -> Bool = { _ in true }

    public init() {}

    public func declare(_ face: KDPFontFaceDecl) {
        faces[face.font] = face
    }

    public func face(_ fontId: UInt8) -> KDPFontFaceDecl? {
        faces[fontId]
    }

    public func removeAll() {
        faces.removeAll()
    }

    /// Resolve a font id to a selection using the §5 order:
    ///   1. committed glyph atlas for the face (if HAS_ATLAS and committed)
    ///   2. local font matching family + weight + italic/monospace
    ///   3. fallback_font_id, resolved by the same rules
    ///   4. system font
    public func resolve(fontId: UInt8, resources: KDPResourceStore) -> KDPFontSelection {
        var visited: Set<UInt8> = []
        var current = fontId

        while true {
            // A missing face, or a fallback cycle, ends at the system font.
            guard !visited.contains(current), let face = faces[current] else { return .system }
            visited.insert(current)

            // Rule 1: committed glyph atlas.
            if face.hasAtlas,
               let atlasRes = resources.glyphAtlasResource(forFont: current),
               resources.hasCommittedLOD(res: atlasRes) {
                return .atlas(resource: atlasRes)
            }

            // Rule 2: local font matching this face.
            let descriptor = KDPFontDescriptor(
                family: face.family,
                weight: face.weight,
                italic: face.isItalic,
                monospace: face.isMonospace
            )
            if localFontMatcher(descriptor) {
                return .local(descriptor)
            }

            // Rule 3: follow the fallback chain; 0xFF terminates at system.
            if face.fallback == KDPProtocol.fontFallbackSystem { return .system }
            current = face.fallback
        }
    }

    /// Hosts call this when a glyph atlas resource commits, or the canvas does
    /// automatically when applying RES_COMMIT for a GLYPH_ATLAS resource.
    public func noteAtlasCommit() {
        layoutVersion += 1
    }
}

// MARK: - Host-supplied drawing

/// A text span the canvas resolved, so hosts can re-layout when the font
/// selection changes (atlas commit) without re-walking the whole frame.
public struct KDPTextSpan: Equatable, Sendable {
    public let text: KDPText
    public let selection: KDPFontSelection
    public let colour: KDPPixel
}

/// Rasterises TEXT ops. The host implements this; KDPKit never draws glyphs.
public protocol KDPGlyphRenderer: AnyObject {
    func draw(
        text: String,
        atX: Int16,
        atY: Int16,
        sizePx: Int,
        colour: KDPPixel,
        selection: KDPFontSelection,
        pixels: inout [KDPPixel],
        canvasWidth: Int,
        canvasHeight: Int,
        clip: KDPRect?
    )
}

/// Decodes and draws JPEG/PNG (and any host-specific) blit payloads.
/// RGB565 and RGB565A are handled inside KDPKit and never reach this protocol.
public protocol KDPImageRenderer: AnyObject {
    func draw(
        source: KDPBlitSource,
        atX: Int16,
        atY: Int16,
        width: UInt16,
        height: UInt16,
        alpha: UInt8,
        pixels: inout [KDPPixel],
        canvasWidth: Int,
        canvasHeight: Int,
        clip: KDPRect?
    )
}

// MARK: - Canvas

public final class KDPCanvas {
    public let width: Int
    public let height: Int
    public let resources: KDPResourceStore
    public let fonts: KDPFontStore

    /// Row-major framebuffer, `pixels[y * width + x]`.
    public private(set) var pixels: [KDPPixel]

    /// Host-supplied text rasteriser (KINView supplies one).
    public var glyphRenderer: KDPGlyphRenderer?

    /// Host-supplied JPEG/PNG decoder.
    public var imageRenderer: KDPImageRenderer?

    /// Text spans resolved while applying the current frame, in draw order.
    public private(set) var textSpans: [KDPTextSpan] = []

    private var clipRect: KDPRect?

    public init(width: Int = KDPProtocol.canvasWidth,
                height: Int = KDPProtocol.canvasHeight,
                resources: KDPResourceStore = KDPResourceStore(),
                fonts: KDPFontStore = KDPFontStore()) {
        self.width = width
        self.height = height
        self.resources = resources
        self.fonts = fonts
        self.pixels = Array(repeating: .transparent, count: width * height)
    }

    // MARK: Frame application

    /// Apply a complete decoded frame. The clip region starts fresh (each frame
    /// is an independent display list), matching the on-device renderer.
    public func applyFrame(_ ops: [KDPOp]) {
        clipRect = nil
        textSpans.removeAll()
        for op in ops {
            apply(op)
        }
    }

    /// Apply a single op, preserving render state (used for streaming hosts).
    public func apply(_ op: KDPOp) {
        switch op {
        case .endFrame:
            break

        case .clear(let c):
            let colour = KDPPixel(rgb565: c.colour)
            pixels = Array(repeating: colour, count: width * height)

        case .rect(let r):
            fillRect(KDPRect(x: Int(r.x), y: Int(r.y), w: Int(r.w), h: Int(r.h)),
                     colour: KDPPixel(rgb565: r.colour))

        case .rectRound(let r):
            fillRoundedRect(KDPRect(x: Int(r.x), y: Int(r.y), w: Int(r.w), h: Int(r.h)),
                            radius: Int(r.radius),
                            colour: KDPPixel(rgb565: r.colour))

        case .circle(let c):
            fillCircle(cx: Int(c.cx), cy: Int(c.cy), radius: Int(c.r),
                       colour: KDPPixel(rgb565: c.colour))

        case .line(let l):
            drawLine(x0: Int(l.x0), y0: Int(l.y0), x1: Int(l.x1), y1: Int(l.y1),
                     width: Int(l.width),
                     colour: KDPPixel(rgb565: l.colour))

        case .text(let t):
            let selection = fonts.resolve(fontId: t.font, resources: resources)
            let colour = KDPPixel(rgb565: t.colour)
            textSpans.append(KDPTextSpan(text: t, selection: selection, colour: colour))
            glyphRenderer?.draw(text: t.string, atX: t.x, atY: t.y, sizePx: Int(t.size),
                                colour: colour, selection: selection,
                                pixels: &pixels, canvasWidth: width, canvasHeight: height,
                                clip: effectiveClip)

        case .blit(let b):
            applyBlit(b)

        case .clip(let c):
            clipRect = KDPRect(x: Int(c.x), y: Int(c.y), w: Int(c.w), h: Int(c.h))

        case .clipReset:
            clipRect = nil

        case .resDeclare(let d):
            resources.declare(res: d.res, kind: d.kind, lod: d.lod, width: d.w, height: d.h,
                              format: d.fmt, byteLength: d.byteLength)

        case .resChunk(let c):
            resources.chunk(res: c.res, offset: c.offset, data: c.data)

        case .resCommit(let c):
            resources.commit(res: c.res, crc32: c.crc32)
            // §5: re-layout when a glyph atlas becomes available.
            if resources.resources[c.res]?.kind == KDPProtocol.resKindGlyphAtlas {
                fonts.noteAtlasCommit()
            }

        case .resEvict(let e):
            resources.evict(res: e.res)

        case .fontFace(let f):
            fonts.declare(KDPFontFaceDecl(
                font: f.font, flags: f.flags, weight: f.weight, fallback: f.fallback,
                family: f.familyString
            ))

        case .`extension`:
            break // unknown extension ops are skipped by the decoder already
        }
    }

    // MARK: Pixel access

    public func pixel(x: Int, y: Int) -> KDPPixel {
        guard x >= 0, x < width, y >= 0, y < height else { return .transparent }
        return pixels[y * width + x]
    }

    /// The clip region in canvas space: the current CLIP rect, or the whole canvas.
    public var effectiveClip: KDPRect {
        let full = KDPRect(x: 0, y: 0, w: width, h: height)
        return clipRect?.intersection(full) ?? full
    }

    // MARK: Rasterisation

    @inline(__always)
    private func setPixel(_ x: Int, _ y: Int, _ colour: KDPPixel) {
        guard x >= 0, x < width, y >= 0, y < height else { return }
        pixels[y * width + x] = colour
    }

    private func fillRect(_ rect: KDPRect, colour: KDPPixel) {
        guard let r = rect.intersection(effectiveClip) else { return }
        for y in r.y..<r.maxY {
            var i = y * width + r.x
            for _ in 0..<r.w {
                pixels[i] = colour
                i += 1
            }
        }
    }

    private func fillCircle(cx: Int, cy: Int, radius: Int, colour: KDPPixel) {
        guard radius >= 0 else { return }
        let bounds = KDPRect(x: cx - radius, y: cy - radius, w: 2 * radius + 1, h: 2 * radius + 1)
        guard let r = bounds.intersection(effectiveClip) else { return }
        let r2 = radius * radius
        for y in r.y..<r.maxY {
            let dy = y - cy
            let i = y * width
            for x in r.x..<r.maxX {
                let dx = x - cx
                if dx * dx + dy * dy <= r2 {
                    pixels[i + x] = colour
                }
            }
        }
    }

    private func fillRoundedRect(_ rect: KDPRect, radius: Int, colour: KDPPixel) {
        guard let r = rect.intersection(effectiveClip) else { return }
        let rad = min(radius, min(rect.w, rect.h) / 2)
        for y in r.y..<r.maxY {
            let i = y * width
            for x in r.x..<r.maxX {
                if insideRoundedRect(x: x, y: y, rect: rect, radius: rad) {
                    pixels[i + x] = colour
                }
            }
        }
    }

    private func insideRoundedRect(x: Int, y: Int, rect: KDPRect, radius: Int) -> Bool {
        let x1 = rect.maxX - 1
        let y1 = rect.maxY - 1
        let r = radius
        let d2 = r * r
        if x < rect.x + r && y < rect.y + r {
            return dist2(x - (rect.x + r), y - (rect.y + r)) <= d2
        }
        if x > x1 - r && y < rect.y + r {
            return dist2(x - (x1 - r), y - (rect.y + r)) <= d2
        }
        if x < rect.x + r && y > y1 - r {
            return dist2(x - (rect.x + r), y - (y1 - r)) <= d2
        }
        if x > x1 - r && y > y1 - r {
            return dist2(x - (x1 - r), y - (y1 - r)) <= d2
        }
        return true
    }

    @inline(__always)
    private func dist2(_ dx: Int, _ dy: Int) -> Int {
        dx * dx + dy * dy
    }

    /// Bresenham line, stamped with a disc of radius width/2 so a width-2 line
    /// is a clean 2px band. Fully clipped via fillCircle.
    private func drawLine(x0: Int, y0: Int, x1: Int, y1: Int, width: Int, colour: KDPPixel) {
        let half = max(0, width / 2)
        var x = x0, y = y0
        let dx = abs(x1 - x0)
        let dy = -abs(y1 - y0)
        let sx = x0 < x1 ? 1 : -1
        let sy = y0 < y1 ? 1 : -1
        var err = dx + dy
        while true {
            fillCircle(cx: x, cy: y, radius: half, colour: colour)
            if x == x1 && y == y1 { break }
            let e2 = 2 * err
            if e2 >= dy { err += dy; x += sx }
            if e2 <= dx { err += dx; y += sy }
        }
    }

    // MARK: BLIT

    private func applyBlit(_ b: KDPBlit) {
        // §4 rule 3: no committed LOD -> draw nothing.
        guard let source = resources.resolveBlit(res: b.res) else { return }

        switch source.format {
        case KDPProtocol.resFormatRGB565, KDPProtocol.resFormatRGB565A:
            drawRawImage(source: source, atX: Int(b.x), atY: Int(b.y),
                         destW: Int(b.w), destH: Int(b.h), alpha: Int(b.alpha))
        default:
            // JPEG/PNG/host formats are the host's job.
            imageRenderer?.draw(source: source, atX: b.x, atY: b.y, width: b.w, height: b.h,
                                alpha: b.alpha, pixels: &pixels,
                                canvasWidth: width, canvasHeight: height, clip: effectiveClip)
        }
    }

    /// Nearest-neighbour scaled blit of an RGB565 or RGB565A payload.
    private func drawRawImage(source: KDPBlitSource, atX: Int, atY: Int, destW: Int, destH: Int, alpha: Int) {
        let srcW = Int(source.width)
        let srcH = Int(source.height)
        let pixelCount = srcW * srcH
        let rgbBytes = pixelCount * 2
        guard source.data.count >= rgbBytes else { return }

        let hasAlphaPlane = source.format == KDPProtocol.resFormatRGB565A
        let target = KDPRect(x: atX, y: atY, w: destW, h: destH)
        guard let r = target.intersection(effectiveClip) else { return }

        // Reject zero-scale to avoid division by zero below.
        guard destW > 0, destH > 0 else { return }

        for y in r.y..<r.maxY {
            let sy = min(srcH - 1, (y - atY) * srcH / destH)
            let i = y * width
            for x in r.x..<r.maxX {
                let sx = min(srcW - 1, (x - atX) * srcW / destW)
                let pixelIndex = sy * srcW + sx
                let rgbOffset = pixelIndex * 2
                let rgb565 = UInt16(source.data[rgbOffset]) | (UInt16(source.data[rgbOffset + 1]) << 8)
                var colour = KDPPixel(rgb565: rgb565)
                if hasAlphaPlane {
                    let aIndex = rgbBytes + pixelIndex
                    if aIndex < source.data.count {
                        let perPixelAlpha = Int(source.data[aIndex])
                        let effective = (perPixelAlpha * alpha + 127) / 255
                        colour = kdpBlend(colour, pixels[i + x], alpha: UInt8(effective))
                        pixels[i + x] = colour
                        continue
                    }
                }
                if alpha < 255 {
                    colour = kdpBlend(colour, pixels[i + x], alpha: UInt8(alpha))
                }
                pixels[i + x] = colour
            }
        }
    }
}
