//
// KINView.swift — macOS mirror terminal for the KDP display protocol.
//
// SwiftUI app shell for the KDPKit Swift package: scans for the KIN
// peripheral (advertising name "KIN Media", alternate "AP510DL-BLE"),
// subscribes to the KDP notify characteristic (…1003), feeds every
// notification through KDPKit.KDPTransport + KDPDecoder, and renders the
// decoded display list with SwiftUI Canvas.
//
// This file is the *presentation* half: KDPKit stays pure Swift (no AppKit/
// UIKit), and KINView supplies the drawing. Full on-device bring-up is not
// required for this wave — the shell compiles and is ready to pair.
//
// Build/typecheck (macOS, no simulator, no Xcode project):
//     swiftc -typecheck -swift-version 5 \
//         -I ios/KDPKit/.build/debug/Modules ios/KINView/KINView.swift

import SwiftUI
import CoreBluetooth
import Combine
import KDPKit

// MARK: - Colour bridging

extension Color {
    /// Bridge a KDPKit pixel (0-255 components) into a SwiftUI Color.
    init(kdp pixel: KDPPixel) {
        self.init(
            red: Double(pixel.r) / 255.0,
            green: Double(pixel.g) / 255.0,
            blue: Double(pixel.b) / 255.0
        )
    }
}

// MARK: - SwiftUI renderer (draws KDP ops with Canvas primitives)

/// Draws a decoded KDP frame. Handles CLIP/CLIP_RESET by splitting the op list
/// into clip segments and rendering each segment inside its own drawLayer, so a
/// reset can never be undone incorrectly.
struct MirrorCanvasView: View {
    let ops: [KDPOp]
    let resources: KDPResourceStore

    private static let canvasSize = CGFloat(KDPProtocol.canvasWidth)

    var body: some View {
        Canvas { context, size in
            let scale = min(size.width / Self.canvasSize, size.height / Self.canvasSize)
            let offsetX = (size.width - Self.canvasSize * scale) / 2
            let offsetY = (size.height - Self.canvasSize * scale) / 2
            context.translateBy(x: offsetX, y: offsetY)
            context.scaleBy(x: scale, y: scale)

            // Split into clip segments so CLIP_RESET restores the full canvas.
            for segment in Self.clipSegments(from: ops) {
                drawSegment(segment, in: &context)
            }
        }
        .frame(minWidth: Self.canvasSize, minHeight: Self.canvasSize)
    }

    /// [(clipRect?, ops)] — ops grouped by the CLIP region in force at the time.
    private static func clipSegments(from ops: [KDPOp]) -> [(KDPRect?, [KDPOp])] {
        var segments: [(KDPRect?, [KDPOp])] = []
        var currentClip: KDPRect?
        var current: [KDPOp] = []
        for op in ops {
            switch op {
            case .clip(let c):
                segments.append((currentClip, current))
                current = []
                currentClip = KDPRect(x: Int(c.x), y: Int(c.y), w: Int(c.w), h: Int(c.h))
            case .clipReset:
                segments.append((currentClip, current))
                current = []
                currentClip = nil
            default:
                current.append(op)
            }
        }
        segments.append((currentClip, current))
        return segments
    }

    private func drawSegment(_ segment: (KDPRect?, [KDPOp]), in context: inout GraphicsContext) {
        let (clip, ops) = segment
        if let clip {
            context.drawLayer { layer in
                layer.clip(to: Path(CGRect(x: clip.x, y: clip.y, width: clip.w, height: clip.h)))
                for op in ops { draw(op, in: &layer) }
            }
        } else {
            for op in ops { draw(op, in: &context) }
        }
    }

    private func draw(_ op: KDPOp, in context: inout GraphicsContext) {
        switch op {
        case .endFrame, .clip, .clipReset, .resDeclare, .resChunk, .resCommit,
             .resEvict, .fontFace, .extension:
            break // state ops are handled by KDPKit; nothing to paint

        case .clear(let c):
            context.fill(
                Path(CGRect(x: 0, y: 0, width: Self.canvasSize, height: Self.canvasSize)),
                with: .color(Color(kdp: KDPPixel(rgb565: c.colour)))
            )

        case .rect(let r):
            context.fill(
                Path(CGRect(x: CGFloat(r.x), y: CGFloat(r.y), width: CGFloat(r.w), height: CGFloat(r.h))),
                with: .color(Color(kdp: KDPPixel(rgb565: r.colour)))
            )

        case .rectRound(let r):
            context.fill(
                Path(roundedRect: CGRect(x: CGFloat(r.x), y: CGFloat(r.y),
                                         width: CGFloat(r.w), height: CGFloat(r.h)),
                     cornerRadius: CGFloat(r.radius)),
                with: .color(Color(kdp: KDPPixel(rgb565: r.colour)))
            )

        case .circle(let c):
            context.fill(
                Path(ellipseIn: CGRect(x: CGFloat(c.cx - Int16(c.r)), y: CGFloat(c.cy - Int16(c.r)),
                                       width: CGFloat(c.r) * 2, height: CGFloat(c.r) * 2)),
                with: .color(Color(kdp: KDPPixel(rgb565: c.colour)))
            )

        case .line(let l):
            var path = Path()
            path.move(to: CGPoint(x: CGFloat(l.x0), y: CGFloat(l.y0)))
            path.addLine(to: CGPoint(x: CGFloat(l.x1), y: CGFloat(l.y1)))
            context.stroke(path, with: .color(Color(kdp: KDPPixel(rgb565: l.colour))),
                           lineWidth: CGFloat(max(1, Int(l.width))))

        case .text(let t):
            // §5 fallback chain lives in KDPFontStore; KINView draws with the
            // system font (final fallback) until an atlas renderer is added.
            let text = Text(t.string)
                .font(.system(size: CGFloat(t.size)))
                .foregroundColor(Color(kdp: KDPPixel(rgb565: t.colour)))
            context.draw(text, at: CGPoint(x: CGFloat(t.x), y: CGFloat(t.y)), anchor: .topLeading)

        case .blit(let b):
            // A BLIT of a resource with no committed LOD draws nothing (§4).
            guard let source = resources.resolveBlit(res: b.res) else { return }
            if source.format == KDPProtocol.resFormatRGB565
                || source.format == KDPProtocol.resFormatRGB565A {
                drawRawBlit(source, at: b, in: &context)
            }
            // JPEG/PNG decode is a follow-up; draw nothing rather than a blank.
        }
    }

    /// Nearest-neighbour scaled RGB565/RGB565A blit. Painted as a single
    /// rectangle image so Canvas handles the scaling and interpolation.
    private func drawRawBlit(_ source: KDPBlitSource, at b: KDPBlit, in context: inout GraphicsContext) {
        let srcW = Int(source.width)
        let srcH = Int(source.height)
        let pixelCount = srcW * srcH
        let rgbBytes = pixelCount * 2
        guard source.data.count >= rgbBytes, srcW > 0, srcH > 0 else { return }

        let hasAlphaPlane = source.format == KDPProtocol.resFormatRGB565A
        var image = [KDPPixel](repeating: .transparent, count: pixelCount)
        for i in 0..<pixelCount {
            let rgb = UInt16(source.data[i * 2]) | (UInt16(source.data[i * 2 + 1]) << 8)
            var px = KDPPixel(rgb565: rgb)
            if hasAlphaPlane {
                let aIndex = rgbBytes + i
                if aIndex < source.data.count { px.a = source.data[aIndex] }
            }
            image[i] = px
        }

        // Downsample to a small CGImage so Canvas can draw it scaled.
        guard let cgImage = Self.makeCGImage(pixels: image, width: srcW, height: srcH) else { return }
        context.draw(Image(decorative: cgImage, scale: 1.0),
                     in: CGRect(x: CGFloat(b.x), y: CGFloat(b.y),
                                width: CGFloat(b.w), height: CGFloat(b.h)))
    }

    private static func makeCGImage(pixels: [KDPPixel], width: Int, height: Int) -> CGImage? {
        guard width > 0, height > 0, pixels.count == width * height else { return nil }
        var data = [UInt8](repeating: 0, count: width * height * 4)
        for (i, px) in pixels.enumerated() {
            data[i * 4 + 0] = px.r
            data[i * 4 + 1] = px.g
            data[i * 4 + 2] = px.b
            data[i * 4 + 3] = px.a
        }
        let colorSpace = CGColorSpaceCreateDeviceRGB()
        let bitmapInfo = CGBitmapInfo(rawValue: CGImageAlphaInfo.premultipliedLast.rawValue)
        guard let provider = CGDataProvider(data: Data(data) as CFData) else { return nil }
        return CGImage(width: width, height: height, bitsPerComponent: 8, bitsPerPixel: 32,
                       bytesPerRow: width * 4, space: colorSpace, bitmapInfo: bitmapInfo,
                       provider: provider, decode: nil, shouldInterpolate: true,
                       intent: .defaultIntent)
    }
}

// MARK: - BLE session

/// CoreBluetooth session for the AP510DL-BLE mirror. One chunk per notify
/// callback is fed to KDPKit.KDPTransport; complete frames are decoded and
/// published for the SwiftUI layer.
final class KDPBluetoothSession: NSObject, ObservableObject {
    @Published var state: String = "Idle"
    @Published var frameCount: Int = 0
    @Published var ops: [KDPOp] = []

    /// Shared with the renderer so BLIT ops resolve against streamed LODs.
    let resources = KDPResourceStore()
    let fonts = KDPFontStore()

    private let transport = KDPTransport()
    private var central: CBCentralManager!
    private var peripheral: CBPeripheral?
    private var kdpCharacteristic: CBCharacteristic?

    /// Service UUID, from the single-source identity table (tools/ble_ids.py
    /// -> KDPDeviceIdentity, see src/ble_peripheral.c).
    private static let serviceUUID = CBUUID(string: KDPDeviceIdentity.kdpServiceUUIDString)
    /// KDP notify characteristic …1003.
    private static let kdpUUID = CBUUID(string: KDPDeviceIdentity.kdpChunkUUIDString)

    override init() {
        super.init()
        central = CBCentralManager(delegate: self, queue: .main)
    }

    var isScanning: Bool {
        central.isScanning
    }

    func toggle() {
        if central.isScanning {
            central.stopScan()
            state = "Idle"
        } else {
            startScanning()
        }
    }

    private func startScanning() {
        guard central.state == .poweredOn else {
            state = "Bluetooth is off"
            return
        }
        state = "Scanning for \(KDPDeviceIdentity.deviceName)…"
        central.scanForPeripherals(withServices: nil, options: [CBCentralManagerScanOptionAllowDuplicatesKey: false])
    }

    private func handle(packet: [UInt8]) {
        guard let frame = transport.receive(packet) else { return }
        guard let decoded = KDPDecoder.decode(frame) else {
            state = "Incomplete frame dropped"
            return
        }
        // Apply resource/font state through the renderer model.
        let canvas = KDPCanvas(resources: resources, fonts: fonts)
        canvas.applyFrame(decoded)
        ops = decoded
        frameCount += 1
    }
}

// MARK: - CBCentralManagerDelegate

extension KDPBluetoothSession: CBCentralManagerDelegate {
    func centralManagerDidUpdateState(_ central: CBCentralManager) {
        switch central.state {
        case .poweredOn:
            startScanning()
        case .poweredOff:
            state = "Bluetooth is off"
        case .unauthorized:
            state = "Bluetooth not authorized"
        case .unsupported:
            state = "Bluetooth unsupported"
        default:
            state = "Bluetooth unavailable"
        }
    }

    func centralManager(_ central: CBCentralManager,
                        didDiscover peripheral: CBPeripheral,
                        advertisementData: [String: Any],
                        rssi RSSI: NSNumber) {
        // The firmware advertises "KIN Media" (both hosts); the historical
        // "AP510DL-BLE" alternate is accepted for scan compatibility (F-06:
        // this used to filter strictly on the alternate, which no firmware
        // advertises, so the device was invisible).
        guard let name = peripheral.name, KDPDeviceIdentity.deviceNames.contains(name) else { return }
        state = "Found \(name) — connecting"
        self.peripheral = peripheral
        peripheral.delegate = self
        central.stopScan()
        central.connect(peripheral, options: nil)
    }

    func centralManager(_ central: CBCentralManager, didConnect peripheral: CBPeripheral) {
        state = "Connected — discovering service"
        peripheral.discoverServices([Self.serviceUUID])
    }

    func centralManager(_ central: CBCentralManager,
                        didFailToConnect peripheral: CBPeripheral,
                        error: Error?) {
        state = "Connection failed: \(error?.localizedDescription ?? "unknown")"
        startScanning()
    }

    func centralManager(_ central: CBCentralManager,
                        didDisconnectPeripheral peripheral: CBPeripheral,
                        error: Error?) {
        state = "Disconnected — reconnecting"
        transport.reset()
        startScanning()
    }
}

// MARK: - CBPeripheralDelegate

extension KDPBluetoothSession: CBPeripheralDelegate {
    func peripheral(_ peripheral: CBPeripheral, didDiscoverServices error: Error?) {
        guard error == nil else {
            state = "Service discovery failed"
            return
        }
        for service in peripheral.services ?? [] where service.uuid == Self.serviceUUID {
            peripheral.discoverCharacteristics([Self.kdpUUID], for: service)
        }
    }

    func peripheral(_ peripheral: CBPeripheral,
                    didDiscoverCharacteristicsFor service: CBService,
                    error: Error?) {
        guard error == nil else {
            state = "Characteristic discovery failed"
            return
        }
        for characteristic in service.characteristics ?? [] where characteristic.uuid == Self.kdpUUID {
            kdpCharacteristic = characteristic
            peripheral.setNotifyValue(true, for: characteristic)
            state = "Subscribed to KDP notify (…1003)"
        }
    }

    func peripheral(_ peripheral: CBPeripheral,
                    didUpdateNotificationStateFor characteristic: CBCharacteristic,
                    error: Error?) {
        state = (characteristic.isNotifying && error == nil)
            ? "KDP notify active"
            : "Notify subscribe failed: \(error?.localizedDescription ?? "?")"
    }

    func peripheral(_ peripheral: CBPeripheral,
                    didUpdateValueFor characteristic: CBCharacteristic,
                    error: Error?) {
        guard error == nil, characteristic == kdpCharacteristic,
              let value = characteristic.value else { return }
        handle(packet: Array(value))
    }
}

// MARK: - App shell

struct ContentView: View {
    @EnvironmentObject private var session: KDPBluetoothSession

    var body: some View {
        VStack(spacing: 12) {
            HStack {
                Circle()
                    .fill(session.isScanning ? Color.green : Color.gray)
                    .frame(width: 10, height: 10)
                Text(session.state)
                    .font(.callout)
                Spacer()
                Text("\(session.frameCount) frames")
                    .font(.callout)
                    .monospacedDigit()
            }
            .padding(.horizontal, 16)

            MirrorCanvasView(ops: session.ops, resources: session.resources)
                .aspectRatio(1, contentMode: .fit)
                .background(Color.black)
                .clipShape(RoundedRectangle(cornerRadius: 12))

            Button(session.isScanning ? "Stop scanning" : "Connect / rescan") {
                session.toggle()
            }
            .keyboardShortcut("c", modifiers: .command)
        }
        .padding(20)
        .frame(minWidth: 420, minHeight: 420)
    }
}

@main
struct KINViewApp: App {
    @StateObject private var session = KDPBluetoothSession()

    var body: some Scene {
        WindowGroup("KINView") {
            ContentView()
                .environmentObject(session)
        }
    }
}
