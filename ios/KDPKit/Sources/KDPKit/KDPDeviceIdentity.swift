//
// KDPDeviceIdentity.swift — BLE device identity constants for KIN clients.
//
// >>> GENERATED from tools/ble_ids.py — do not edit by hand.
// GENERATED from tools/ble_ids.py — do not edit by hand.
// Regenerate with: python3 tools/gen_ble_ids.py
//
// The advertised device names and the KDP / Device Information UUIDs are
// the single-source tools/ble_ids.py table, emitted byte-for-byte (the
// 16-byte arrays are the little-endian wire order). KINView's scan filter
// accepts every name in deviceNames — the firmware advertises
// "KIN Media", never the historical "AP510DL-BLE" alternate.
//
// This file imports nothing beyond Foundation and stays pure Swift.

import Foundation

/// BLE device identity constants for the KIN peripheral.
public enum KDPDeviceIdentity {
    /// Primary advertised local name (both the Cordio and miniBLE hosts).
    public static let deviceName = "KIN Media"

    /// Historical alternate name, kept for scan compatibility.
    public static let deviceNameAlternate = "AP510DL-BLE"

    /// Every name the firmware may advertise; scan filters match this set.
    public static let deviceNames: Set<String> = ["KIN Media", "AP510DL-BLE"]

    // MARK: - UUIDs (canonical strings)
    /// KDP service — the 128-bit UUID in the P0 adv data — 19b10000-0000-537e-4f6c-d104768a1214.
    public static let kdpServiceUUIDString = "19b10000-0000-537e-4f6c-d104768a1214"
    /// Status …1001 — read + notify (4-byte report) — 19b10000-1001-537e-4f6c-d104768a1214.
    public static let statusUUIDString = "19b10000-1001-537e-4f6c-d104768a1214"
    /// Command …1002 — read/write, 20 B fixed, ENC — 19b10000-1002-537e-4f6c-d104768a1214.
    public static let commandUUIDString = "19b10000-1002-537e-4f6c-d104768a1214"
    /// KDP chunk …1003 — notify only — 19b10000-1003-537e-4f6c-d104768a1214.
    public static let kdpChunkUUIDString = "19b10000-1003-537e-4f6c-d104768a1214"
    /// Uplink …1004 — write / write-no-rsp, ENC — 19b10000-1004-537e-4f6c-d104768a1214.
    public static let uplinkUUIDString = "19b10000-1004-537e-4f6c-d104768a1214"
    /// Device Information service — standard 0x180A — 0000180a-0000-1000-8000-00805f9b34fb.
    public static let disServiceUUIDString = "0000180a-0000-1000-8000-00805f9b34fb"

    /// 16-byte little-endian wire order of kdpServiceUUIDString (what the firmware advertises).
    public static let kdpServiceUUIDBytes: [UInt8] = [0x14, 0x12, 0x8A, 0x76, 0x04, 0xD1, 0x6C, 0x4F, 0x7E, 0x53, 0x00, 0x00, 0x00, 0x00, 0xB1, 0x19]
    /// 16-byte little-endian wire order of statusUUIDString (what the firmware advertises).
    public static let statusUUIDBytes: [UInt8] = [0x14, 0x12, 0x8A, 0x76, 0x04, 0xD1, 0x6C, 0x4F, 0x7E, 0x53, 0x01, 0x10, 0x00, 0x00, 0xB1, 0x19]
    /// 16-byte little-endian wire order of commandUUIDString (what the firmware advertises).
    public static let commandUUIDBytes: [UInt8] = [0x14, 0x12, 0x8A, 0x76, 0x04, 0xD1, 0x6C, 0x4F, 0x7E, 0x53, 0x02, 0x10, 0x00, 0x00, 0xB1, 0x19]
    /// 16-byte little-endian wire order of kdpChunkUUIDString (what the firmware advertises).
    public static let kdpChunkUUIDBytes: [UInt8] = [0x14, 0x12, 0x8A, 0x76, 0x04, 0xD1, 0x6C, 0x4F, 0x7E, 0x53, 0x03, 0x10, 0x00, 0x00, 0xB1, 0x19]
    /// 16-byte little-endian wire order of uplinkUUIDString (what the firmware advertises).
    public static let uplinkUUIDBytes: [UInt8] = [0x14, 0x12, 0x8A, 0x76, 0x04, 0xD1, 0x6C, 0x4F, 0x7E, 0x53, 0x04, 0x10, 0x00, 0x00, 0xB1, 0x19]
    /// 16-byte little-endian wire order of disServiceUUIDString (what the firmware advertises).
    public static let disServiceUUIDBytes: [UInt8] = [0xFB, 0x34, 0x9B, 0x5F, 0x80, 0x00, 0x00, 0x80, 0x00, 0x10, 0x00, 0x00, 0x0A, 0x18, 0x00, 0x00]
// <<< END GENERATED (tools/ble_ids.py)
}
