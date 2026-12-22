// swift-tools-version: 6.0
// The swift-tools-version declares the minimum version of Swift required to build this package.

import PackageDescription

let package = Package(
    name: "IPR",
    platforms: [
        .iOS(.v15),
        .macOS(.v12),
    ],
    products: [
        .library(name: "IPR", targets: ["IPR"]),
        .library(name: "IPRPlatform", targets: ["IPRPlatform"]),
        .library(name: "IPRCore", targets: ["IPRCore"]),
        .library(name: "Clipper2", targets: ["Clipper2"]),
    ],
    targets: [
        .target(
            name: "IPR",
            dependencies: [
                "IPRPlatform",
            ],
            path: "Source/IPR"
        ),
        .target(
            name: "Clipper2",
            path: "Source/Clipper2",
            exclude: ["LICENSE", "VERSION"],
            sources: ["src"],
            publicHeadersPath: "include"
        ),
        // The portable C++ core: scene model, geometry, precision and caching policy. No Apple headers.
        .target(
            name: "IPRCore",
            dependencies: ["Clipper2"],
            path: "Source/Core",
            exclude: ["RTree/LICENSE", "MaxRects/LICENSE"],
            publicHeadersPath: ".",
            cxxSettings: [
                .define("IPR_DEBUG", to: "1", .when(configuration: .debug)),
            ]
        ),
        // The Apple platform layer: Metal execution in `Metal/`, the Objective-C API in `include/`
        // and its bridge in `Bridge/`. Includes are spelled relative to `Source/Platform`.
        .target(
            name: "IPRPlatform",
            dependencies: ["IPRCore"],
            path: "Source/Platform",
            exclude: ["Vulkan", "Android", "WebGPU", "WebGL"],
            publicHeadersPath: "include",
            cSettings: [
                // C settings reach every C-family source, including the Objective-C bundle lookup.
                .headerSearchPath("."),
                .define("IPR_DEBUG", to: "1", .when(configuration: .debug)),
            ],
            linkerSettings: [
                .linkedFramework("Metal"),
                .linkedFramework("QuartzCore"),
            ]
        ),
        .target(
            name: "IPRTestSupport",
            dependencies: ["IPRCore", "Clipper2"],
            path: "Tests/Support",
            publicHeadersPath: ".",
            cxxSettings: [
                .headerSearchPath(".."),
                .define("IPR_DEBUG", to: "1", .when(configuration: .debug)),
            ]
        ),
        .testTarget(
            name: "IPRPlatformTests",
            dependencies: ["IPRPlatform", "IPRCore", "Clipper2", "IPRTestSupport"],
            path: "Tests/PlatformTests",
            cxxSettings: [
                // Tests are Objective-C++ and reach the platform layer's private headers by their
                // root-relative names (`Bridge/…`, `Metal/…`).
                .headerSearchPath(".."),
                .headerSearchPath("../../Source/Platform"),
                .define("IPR_DEBUG", to: "1", .when(configuration: .debug)),
            ],
            linkerSettings: [
                .linkedFramework("Metal"),
                .linkedFramework("QuartzCore"),
            ]
        ),
    ],
    cxxLanguageStandard: .cxx20
)
