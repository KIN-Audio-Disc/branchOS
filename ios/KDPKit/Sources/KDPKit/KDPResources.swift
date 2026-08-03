//
// KDPResources.swift — resource registry with per-LOD commit gating.
//
// Mirrors §4 of docs/KDP.md:
//   1. Render the highest committed LOD held for a resource.
//   2. Never render a partially received LOD. RES_COMMIT is the barrier; until
//      it arrives the new LOD does not exist as far as drawing is concerned.
//   3. A BLIT of a resource with no committed LOD draws nothing.
//   4. RES_EVICT frees a resource.
//
// RES_COMMIT carries only `res` + crc32, so it commits the LOD most recently
// declared for that resource (the one being streamed), matching the device
// flow: DECLARE(lod=0) -> CHUNK* -> COMMIT -> DECLARE(lod=1) -> CHUNK* -> COMMIT.

import Foundation

/// A single declared level of detail for a resource.
public final class KDPResourceLOD {
    public let width: UInt16
    public let height: UInt16
    public let format: UInt8
    public let byteLength: UInt32

    /// Payload received so far, in declaration order (holes are zero-filled).
    public private(set) var data: [UInt8]
    public private(set) var isCommitted: Bool = false

    init(width: UInt16, height: UInt16, format: UInt8, byteLength: UInt32) {
        self.width = width
        self.height = height
        self.format = format
        self.byteLength = byteLength
        self.data = []
        data.reserveCapacity(Int(min(byteLength, 1 << 20)))
    }

    /// Write a chunk at `offset` within the declared byte_length. Out-of-range
    /// writes are silently dropped (defensive; the device never sends them).
    func appendData(_ bytes: [UInt8], at offset: UInt32) {
        let start = Int(offset)
        let byteLen = Int(byteLength)
        guard start >= 0, start < byteLen, !bytes.isEmpty else { return }
        let end = min(start + bytes.count, byteLen)
        if end > data.count {
            data.append(contentsOf: repeatElement(0, count: end - data.count))
        }
        data.replaceSubrange(start..<end, with: bytes.prefix(end - start))
    }

    /// True once the declared byte_length has been fully received.
    /// RES_COMMIT is still required to make the LOD renderable.
    public var isComplete: Bool { data.count >= Int(byteLength) }

    fileprivate func commit() {
        isCommitted = true
    }
}

/// A declared resource. `lods` maps LOD index to the LOD object.
public final class KDPResource {
    public let id: UInt16
    public let kind: UInt8
    public private(set) var lods: [UInt8: KDPResourceLOD] = [:]
    /// The LOD index the device is currently streaming (last declared).
    public private(set) var streamingLOD: UInt8?
    public private(set) var highestCommittedLOD: UInt8?

    init(id: UInt16, kind: UInt8) {
        self.id = id
        self.kind = kind
    }

    func declare(lod: UInt8, width: UInt16, height: UInt16, format: UInt8, byteLength: UInt32) {
        // Re-declaring an existing LOD resets it (a new stream starts over).
        lods[lod] = KDPResourceLOD(width: width, height: height, format: format, byteLength: byteLength)
        streamingLOD = lod
        recomputeHighestCommitted()
    }

    /// RES_COMMIT applies to the LOD being streamed (most recently declared).
    func commitStreaming() {
        guard let streamingLOD else { return }
        lods[streamingLOD]?.commit()
        recomputeHighestCommitted()
    }

    func evictAll() {
        lods.removeAll()
        streamingLOD = nil
        highestCommittedLOD = nil
    }

    private func recomputeHighestCommitted() {
        var highest: UInt8?
        for (lod, value) in lods where value.isCommitted {
            if highest == nil || lod > highest! {
                highest = lod
            }
        }
        highestCommittedLOD = highest
    }
}

/// Result of resolving a BLIT against the resource store.
public struct KDPBlitSource: Equatable, Sendable {
    /// The committed LOD that will be drawn.
    public let lod: UInt8
    public let data: [UInt8]
    public let width: UInt16
    public let height: UInt16
    public let format: UInt8
}

/// The registry. Drives DECLARE/CHUNK/COMMIT/EVICT and answers BLIT lookups.
public final class KDPResourceStore {

    public private(set) var resources: [UInt16: KDPResource] = [:]

    public init() {}

    /// RES_DECLARE: (re)declare a LOD for a resource.
    public func declare(res: UInt16, kind: UInt8, lod: UInt8, width: UInt16, height: UInt16,
                        format: UInt8, byteLength: UInt32) {
        let resource: KDPResource
        if let existing = resources[res] {
            resource = existing
        } else {
            resource = KDPResource(id: res, kind: kind)
            resources[res] = resource
        }
        resource.declare(lod: lod, width: width, height: height, format: format, byteLength: byteLength)
    }

    /// RES_CHUNK: write payload bytes into the streaming LOD.
    public func chunk(res: UInt16, offset: UInt32, data: [UInt8]) {
        guard let resource = resources[res], let streamingLOD = resource.streamingLOD,
              let lod = resource.lods[streamingLOD] else { return }
        lod.appendData(data, at: offset)
    }

    /// RES_COMMIT: mark the streaming LOD committed. Returns true when a LOD
    /// became renderable (or a previously committed LOD remained renderable).
    @discardableResult
    public func commit(res: UInt16, crc32: UInt32) -> Bool {
        guard let resource = resources[res] else { return false }
        resource.commitStreaming()
        return resource.highestCommittedLOD != nil
    }

    /// RES_EVICT: free a resource entirely.
    public func evict(res: UInt16) {
        resources.removeValue(forKey: res)
    }

    /// Highest committed LOD for a resource, or nil.
    public func highestCommittedLOD(res: UInt16) -> UInt8? {
        resources[res]?.highestCommittedLOD
    }

    /// Resolve a BLIT: the highest committed LOD's data, or nil when there is
    /// no committed LOD (draw nothing — the §4 rule).
    public func resolveBlit(res: UInt16) -> KDPBlitSource? {
        guard let resource = resources[res], let lodIndex = resource.highestCommittedLOD,
              let lod = resource.lods[lodIndex], lod.isCommitted else { return nil }
        return KDPBlitSource(lod: lodIndex, data: lod.data, width: lod.width, height: lod.height, format: lod.format)
    }

    /// True when the resource exists and has at least one committed LOD.
    public func hasCommittedLOD(res: UInt16) -> Bool {
        resolveBlit(res: res) != nil
    }

    /// Glyph atlas resource for a font, if one has been declared.
    ///
    /// The v1 protocol carries no explicit font<->atlas binding on the wire:
    /// RES_DECLARE(kind=GLYPH_ATLAS) carries only a u16 resource id. KDPKit
    /// follows the convention that the atlas resource id equals the font id.
    /// Hosts that know a different mapping can override `atlasResourceOverride`.
    public var atlasResourceOverride: ((_ fontId: UInt8) -> UInt16?)?

    public func glyphAtlasResource(forFont fontId: UInt8) -> UInt16? {
        if let override = atlasResourceOverride, let id = override(fontId) {
            return id
        }
        let candidate = UInt16(fontId)
        guard let resource = resources[candidate], resource.kind == KDPProtocol.resKindGlyphAtlas else {
            return nil
        }
        return candidate
    }
}
