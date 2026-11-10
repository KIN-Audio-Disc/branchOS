//
// KDPGeometry.swift — integer geometry helpers for the KDP renderer model.
//
// Pure Swift, no Foundation required. Coordinates are signed (the wire carries
// i16 and primitives may be positioned partly offscreen); every draw clips to
// both the canvas bounds and the current clip rect. Clipping, never clamping:
// clamping an offscreen origin to the canvas edge would draw the wrong shape.

/// An axis-aligned rectangle with integer extents.
public struct KDPRect: Equatable, Sendable {
    public var x: Int
    public var y: Int
    public var w: Int
    public var h: Int

    public init(x: Int, y: Int, w: Int, h: Int) {
        self.x = x; self.y = y; self.w = w; self.h = h
    }

    /// True when the rect has non-negative extent (a valid clip region).
    public var isValid: Bool { w >= 0 && h >= 0 }

    /// Empty rect at the origin.
    public static let zero = KDPRect(x: 0, y: 0, w: 0, h: 0)

    /// Maximum x exclusive bound.
    public var maxX: Int { x + w }

    /// Maximum y exclusive bound.
    public var maxY: Int { y + h }

    public func contains(x: Int, y: Int) -> Bool {
        x >= self.x && x < maxX && y >= self.y && y < maxY
    }

    /// Intersection with `other`. Returns nil when the rects do not overlap.
    public func intersection(_ other: KDPRect) -> KDPRect? {
        let ix = Swift.max(x, other.x)
        let iy = Swift.max(y, other.y)
        let ix2 = Swift.min(maxX, other.maxX)
        let iy2 = Swift.min(maxY, other.maxY)
        guard ix2 > ix, iy2 > iy else { return nil }
        return KDPRect(x: ix, y: iy, w: ix2 - ix, h: iy2 - iy)
    }
}

/// Integer point.
public struct KDPPoint: Equatable, Sendable {
    public var x: Int
    public var y: Int
    public init(x: Int, y: Int) {
        self.x = x; self.y = y
    }
}

/// A single RGBA8888 pixel in the renderer model's framebuffer.
public struct KDPPixel: Equatable, Sendable {
    public var r: UInt8
    public var g: UInt8
    public var b: UInt8
    public var a: UInt8

    public init(r: UInt8, g: UInt8, b: UInt8, a: UInt8 = 255) {
        self.r = r; self.g = g; self.b = b; self.a = a
    }

    /// Expand an RGB565 wire colour with full alpha.
    public init(rgb565: UInt16) {
        let c = kdpRGB888(fromRGB565: rgb565)
        self.init(r: c.r, g: c.g, b: c.b, a: 255)
    }

    public static let transparent = KDPPixel(r: 0, g: 0, b: 0, a: 0)
    public static let black = KDPPixel(r: 0, g: 0, b: 0, a: 255)
    public static let white = KDPPixel(r: 255, g: 255, b: 255, a: 255)
}

/// Source-aligned (non-premultiplied) alpha blend of `src` over `dst`.
/// `alpha` is 0...255; 255 means src replaces dst.
public func kdpBlend(_ src: KDPPixel, _ dst: KDPPixel, alpha: UInt8) -> KDPPixel {
    let a = Int(alpha)
    let inv = 255 - a
    let sr = Int(src.r) * a + Int(dst.r) * inv
    let sg = Int(src.g) * a + Int(dst.g) * inv
    let sb = Int(src.b) * a + Int(dst.b) * inv
    let sa = Int(src.a) * a + Int(dst.a) * inv
    return KDPPixel(
        r: UInt8((sr + 127) / 255),
        g: UInt8((sg + 127) / 255),
        b: UInt8((sb + 127) / 255),
        a: UInt8((sa + 127) / 255)
    )
}
