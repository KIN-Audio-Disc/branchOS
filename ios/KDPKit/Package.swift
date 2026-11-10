// swift-tools-version: 5.9
//
// KDPKit — byte-exact Swift port of the frozen KDP v1 display protocol.
//
// Pure SwiftPM, macOS only. No Xcode project, no simulator, no UIKit/AppKit.
// The library mirrors src/kdp_protocol.h + src/kdp_encoder.c semantics; the
// test target mirrors tests/test_kdp_encoder.c and tests/test_kdp_transport.c.
import PackageDescription

let package = Package(
    name: "KDPKit",
    platforms: [
        .macOS(.v13)
    ],
    products: [
        .library(name: "KDPKit", targets: ["KDPKit"])
    ],
    targets: [
        .target(name: "KDPKit"),
        .testTarget(name: "KDPKitTests", dependencies: ["KDPKit"])
    ]
)
