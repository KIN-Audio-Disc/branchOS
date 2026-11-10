//
// KDPTransport.swift — chunk reassembly for the KDP transport framing.
//
// Wire header (6 bytes, before the payload — v2, src/kdp_protocol.h
// kdp_chunk_header_t):
//     u8 version       KDP_VERSION (2); any other version is dropped
//     u8 frame_seq     increments per frame, wraps
//     u8 chunk_index   0-based
//     u8 chunk_count   known up front
//     u8 flags         bit 0 = FINAL
//     u8 reserved      = 0
//
// The single load-bearing rule from §3.3: **a client accumulates chunks for one
// frame_seq; if a chunk arrives whose seq differs from the partial frame in
// hand, that partial frame is discarded.** That is what makes a dropped chunk
// cost exactly one frame, never a desynchronised stream. A frame is delivered
// only on FINAL; the caller then runs KDPDecoder, which enforces the trailing
// END_FRAME requirement.

import Foundation

/// Decoded 6-byte chunk header. Mirrors `kdp_chunk_header_t`.
public struct KDPChunkHeader: Equatable, Sendable {
    public let version: UInt8
    public let frameSeq: UInt8
    public let chunkIndex: UInt8
    public let chunkCount: UInt8
    public let flags: UInt8
    public let reserved: UInt8

    /// defaulted to the protocol version so callers that only need a header
    /// for a v2 stream cannot accidentally emit a stale version byte.
    public init(
        frameSeq: UInt8, chunkIndex: UInt8, chunkCount: UInt8, flags: UInt8,
        version: UInt8 = KDPProtocol.version, reserved: UInt8 = 0
    ) {
        self.version = version
        self.frameSeq = frameSeq
        self.chunkIndex = chunkIndex
        self.chunkCount = chunkCount
        self.flags = flags
        self.reserved = reserved
    }

    /// Parse a packet's leading 6 bytes. Returns nil when the packet is shorter
    /// than the header size.
    public init?(bytes: [UInt8]) {
        guard bytes.count >= KDPProtocol.chunkHeaderSize else { return nil }
        self.init(
            frameSeq: bytes[1],
            chunkIndex: bytes[2],
            chunkCount: bytes[3],
            flags: bytes[4],
            version: bytes[0],
            reserved: bytes[5]
        )
    }

    /// True when bit 0 is set — the last chunk of the frame.
    public var isFinal: Bool { flags & KDPProtocol.chunkFlagFinal != 0 }

    /// Serialize the header for test/emitter use. Version and reserved come
    /// from the stored values, so a v1 header round-trips as v1.
    public var bytes: [UInt8] {
        [version, frameSeq, chunkIndex, chunkCount, flags, reserved]
    }
}

/// Chunk reassembly state machine implementing the drop-stale rule.
///
/// Not thread-safe by design; drive it from a single serial queue (the BLE
/// callback queue in KINView).
public final class KDPTransport {

    /// Diagnostic counters, in the spirit of the C transport's telemetry.
    public struct Stats: Equatable, Sendable {
        public var framesReceived: Int = 0
        public var framesDiscarded: Int = 0      /// malformed / incomplete reassembly
        public var staleDropped: Int = 0         /// seq mismatch discarded a partial frame
        public var packetsDropped: Int = 0       /// undecodable or out-of-sequence packet

        public init() {}
    }

    public private(set) var stats = Stats()

    private var pendingSeq: UInt8?
    private var expectedCount: Int = 0
    private var nextIndex: Int = 0
    private var accumulated: [UInt8] = []

    public init() {}

    /// Drop any partial frame (call on connection loss or stream reset).
    public func reset() {
        pendingSeq = nil
        expectedCount = 0
        nextIndex = 0
        accumulated.removeAll(keepingCapacity: true)
    }

    /// Feed one BLE notification.
    ///
    /// - Parameter packet: header + payload, exactly as received on the wire.
    /// - Returns: the reassembled frame display list when the packet completed
    ///   a frame (FINAL on the expected last chunk), otherwise nil.
    public func receive(_ packet: [UInt8]) -> [UInt8]? {
        guard packet.count >= KDPProtocol.chunkHeaderSize,
              let header = KDPChunkHeader(bytes: packet) else {
            stats.packetsDropped += 1
            return nil
        }
        // Version gate (kdp_protocol.h): a chunk whose version differs is not
        // this protocol; drop it and the partial frame it might have joined.
        // v2 replaced v1 in one lockstep release, so there is no tolerance.
        guard header.version == KDPProtocol.version else {
            stats.packetsDropped += 1
            reset()
            return nil
        }
        let body = Array(packet.dropFirst(KDPProtocol.chunkHeaderSize))
        guard header.chunkCount > 0, Int(header.chunkCount) <= KDPProtocol.maxChunksPerFrame else {
            stats.packetsDropped += 1
            return nil
        }

        // Drop-stale rule: a chunk whose seq differs from the partial frame in
        // hand discards that partial frame immediately.
        if let pending = pendingSeq, pending != header.frameSeq {
            reset()
            stats.staleDropped += 1
        }

        if pendingSeq == nil {
            // A new frame can only start at chunk_index 0; a mid-frame first
            // packet is a desync and is dropped without starting anything.
            guard header.chunkIndex == 0 else {
                stats.packetsDropped += 1
                return nil
            }
            pendingSeq = header.frameSeq
            expectedCount = Int(header.chunkCount)
            nextIndex = 0
        }

        // Out-of-order or inconsistent chunk count: the frame in hand is
        // unrecoverable, discard it. (The encoder emits strictly sequential
        // chunks, so this is a transport error, not a normal path.)
        guard header.chunkIndex == UInt8(nextIndex),
              Int(header.chunkCount) == expectedCount else {
            stats.framesDiscarded += 1
            reset()
            return nil
        }

        accumulated.append(contentsOf: body)
        nextIndex += 1

        // Render only on FINAL. The encoder sets FINAL exactly when the last
        // payload byte ships, so on a healthy stream isFinal implies
        // nextIndex == expectedCount.
        guard header.isFinal else { return nil }

        // A FINAL before all expected chunks is a truncated frame — drop it
        // rather than render an incomplete display list.
        guard nextIndex == expectedCount else {
            stats.framesDiscarded += 1
            reset()
            return nil
        }

        let frame = accumulated
        stats.framesReceived += 1
        reset()
        return frame
    }
}
