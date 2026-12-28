# IPR

**IPR** (*In-Process Rendering*) is a **Core Animation-style** cross-platform C++20 layer-tree rendering engine, bringing Core Animation's retained layer model, compositing semantics, filters, backdrops, portals, and shadows to **iOS, macOS, Android, Windows, and the Web**.

Rather than delegating composition to an out-of-process display server, IPR composites directly inside the host application process with explicit scene commits, surface admission, pass scheduling, backdrop groups, and damage-bounded redraw — serving as the rendering engine for [UiUi](https://github.com/ktiays/UiUi) and standalone GPU-rendered apps.

The engine separates rendering policy from GPU execution. `IPRCore` is a portable C++20 library with no OS or graphics API dependencies; platform backends execute the scheduled frame on **Metal** (iOS and macOS), **Vulkan** (Android), **WebGPU** (browsers and native Dawn, including Windows applications), and **WebGL 2.0** (browsers).

## Architecture

| Target | Location | Responsibility |
| --- | --- | --- |
| `IPRCore` | `Source/Core` | Scene graph, vector paths, geometry, content-atlas layout, surface/cache policy, damage tracking, and frame pass scheduling |
| `IPRPlatform` | `Source/Platform/Metal`, `Bridge`, `include` | Metal backend and Objective-C API for iOS and macOS |
| `IPR` | `Source/IPR` | Swift re-export of `IPRPlatform`, `HostView` (`UIView` / `NSView`), and triple-buffered `IOSurface` presentation (`SurfaceOutput`) |
| `IPRVulkan` / `IPRAndroid` | `Source/Platform/Vulkan`, `Source/Platform/Android` | Vulkan 1.0 backend (`IPRVulkanResources` + executor) and Android swapchain, pre-rotation, and bitmap services |
| `IPRWebGPU` | `Source/Platform/WebGPU` | WebGPU backend coded against `webgpu.h` (Emscripten `emdawnwebgpu` in the browser, Dawn natively) |
| `IPRWebGL` | `Source/Platform/WebGL` | WebGL 2.0 (`#version 300 es`) browser backend via Emscripten for environments without WebGPU |

Core owns all rendering policy and produces a backend-neutral frame description and pass schedule. Each backend executes those passes using the capabilities available on its target GPU, falling back to general multi-pass forms when features such as programmable blending or image blocks are unavailable.

IPR intentionally omits an implicit animation engine and presentation-tree layer. Every layer renders the exact values committed to it, leaving animation timing and interpolation to the host framework.

## Capabilities

### Layer tree and geometry

`Layer` is the scene graph node and supports:

- Geometry and transforms: `frame`, `bounds`, `position`, `anchorPoint`, 3D `transform` (planar flattening with perspective projection), `MeshTransform`, and `flipsHorizontalAxis`.
- Appearance and clipping: `backgroundColor`, group `opacity`, circular and continuous `cornerRadii` (uniform or per-corner), fractional `clipToBounds`, `contentGravity`, `minificationFilter` / `magnificationFilter`, and per-edge antialiasing (`allowsEdgeAntialiasing`, `edgeAntialiasingMask`).
- Composition and masking: `compositingMode` (`sourceOver`, `destinationOut`, `destinationIn`, `multiply`), `allowsGroupBlending`, `isolatesCompositing`, and `mask` / `invertsMask`.
- Weak-source property synchronization via `match(_:from:)` without introducing animation state.

### Specialized layers and contents

- `ShapeLayer` and `Path`: Engine-owned vector paths (lines, quadratic and cubic Bézier curves) with exact pixel-area coverage fills and strokes, plus polygonal boolean operations (`union`, `intersection`, `difference`, `symmetricDifference`, `simplified`, `strokedOutline`).
- `GradientLayer`: Axial, radial, and conic gradients with stop locations, cubic Bézier segment curves, premultiplied interpolation, and dithering.
- `BackdropLayer`: Captures rendered content beneath the layer, with named capture groups (`groupName`), downscaled captures (`scale`), `marginWidth`, rate-limited recaptures, and optional average-luminance tracking (`tracksLuma`).
- `PortalLayer` and `LayerOutput`: `PortalLayer` replays a source subtree in destination coordinates (including destination backdrop capture); `LayerOutput` and `LayerOutputContent` share live or manually captured layer rasters across consumers.
- `SDFLayer` and `SDFElementLayer`: Bounds-based rounded-rectangle signed distance fields with smooth union, subtraction, Gaussian field blur, and field effects (`SDFOutputEffect`, `SDFVisualizationEffect`, `SDFGlassDisplacementEffect`, `SDFKeyFillHighlightEffect`).
- Content sources: `ImageContent` (`LayerImageContent` on Apple platforms, for scale-aware image rasters), `InterpolatedContent` (blending two images at a caller-supplied fraction), `EncodedContent` (`LayerEncodedContent`, for direct client GPU drawing integrated into IPR's pass schedule), and custom `LayerContent` implementations.

### Shadows and filters

- Ordinary layer shadows (`shadowColor`, `shadowOpacity`, `shadowOffset`, `shadowRadius`, `shadowPath`, `shadowPathIsBounds`, `invertsShadow`, `punchoutShadow`) covering analytic rounded-rectangle shadows, path-mask shadows, and layer-alpha image shadows.
- Built-in filters:
  - Blur: `BlurFilter`, `VariableBlurFilter`
  - Color and alpha: `ColorMatrixFilter`, `VibrantColorMatrixFilter`, `ColorAddFilter`, `ColorBrightnessFilter`, `MultiplyColorFilter`, `LuminanceCurveMapFilter`, `OpacityPairFilter`, `AlphaThresholdFilter`, `AlphaSmoothThresholdFilter`
  - Distortion and optical effects: `DisplacementMapFilter`, `ChromaticAberrationFilter`, `LuminanceColorMapFilter`, `GlassBackgroundFilter`, `GlassForegroundFilter`
- Custom filters via the `Filter` protocol on Apple platforms or runtime-registered backend pass factories.

### Frame execution

- Scene commits and an optional dedicated render thread alongside synchronous main-thread rendering.
- Damage-bounded incremental redraw against a retained frame target and retained backdrop group buffers.
- Shared content atlases with incremental MaxRects placement, pooled transient surfaces with mid-frame recycling, and static-subtree raster caching.

## Getting started

### Apple platforms (Swift Package Manager)

Requirements: Swift 6.0, C++20, iOS 15+ or macOS 12+, and a Metal-capable device.

Add the package to `Package.swift`:

```swift
dependencies: [
    .package(url: "https://github.com/ktiays/IPR.git", branch: "main"),
]
```

Depend on `IPR` for the Swift host types (`HostView`, `SurfaceOutput`) and re-exported Apple API, `IPRPlatform` for the Objective-C API alone, or `IPRCore` for the portable C++ library without Apple framework dependencies:

```swift
.product(name: "IPR", package: "IPR")
```

Basic usage with `HostView`:

```swift
import IPR

let root = IPR.Layer()

let image = IPR.Layer()
image.frame = CGRect(x: 24, y: 24, width: 240, height: 160)
image.content = LayerImageContent(cgImage: cgImage)
image.contentGravity = .resizeAspect
image.cornerRadius = 16
image.cornerCurve = .continuous
image.clipToBounds = true
root.addSublayer(image)

let blur = BlurFilter()
blur.radius = 12

let overlay = BackdropLayer()
overlay.frame = CGRect(x: 48, y: 96, width: 192, height: 72)
overlay.cornerRadius = 14
overlay.clipToBounds = true
overlay.filters = [blur]
root.addSublayer(overlay)

let host = HostView(layer: root)
host.frame = canvasBounds
```

`HostView` sizes the root layer to its bounds, tracks the display backing scale (or `overrideRenderScale`), and presents frames via `SurfaceOutput`. For headless or custom targets, attach a `LayerRenderer` to a custom `RenderOutput` and call `renderIfNeeded()`.

All Objective-C/Swift layer mutations run on the main thread; `LayerRenderer` coalesces property updates into one frame per run-loop turn.

### Portable C++ core (CMake)

Requirements: CMake 3.20+ and a C++20 compiler.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

This builds `IPRCore` and runs the portable native test suite (`Tests/Native`) with no graphics SDK dependency. The portable core and `IPRWebGPU` also build with MSVC.

### Windows (WebGPU via Dawn)

On Windows, `IPRCore` and `IPRWebGPU` build with MSVC (Visual Studio 2022 Build Tools) and CMake against a native Windows Dawn package. Point `Dawn_DIR` at the package's CMake config:

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DIPR_WEBGPU=ON -DDawn_DIR=<dawn>/lib/cmake/Dawn
cmake --build build
ctest --test-dir build --output-on-failure
```

This runs the native and WebGPU test suites. Applications present frames through `SurfaceOutput` with a `WGPUSurface` the host creates (for example Dawn's `WGPUSurfaceSourceWindowsHWND`); [UiUi](https://github.com/ktiays/UiUi) provides a Win32 host built on it. Dawn loads `dxil.dll`, `dxcompiler.dll` and `d3dcompiler_47.dll` from the executable's directory at run time.

### Android (Vulkan)

The Android build compiles `IPRCore`, `IPRVulkan`, `IPRAndroid`, the native/GPU CTest suites, and the Android example app using CMake and the Android NDK (29+). See [Example/Android/README.md](Example/Android/README.md) and [Documentation/Backends.md](Documentation/Backends.md) for toolchain versions, Gradle commands, and Android test execution.

### Web (WebGPU and WebGL 2.0)

Browser builds use pinned Emscripten (and Dawn / `emdawnwebgpu` for WebGPU) fetched locally into `External/`:

```sh
python3 Scripts/fetch-emsdk.py
python3 Scripts/fetch-dawn.py        # required for WebGPU only
python3 Scripts/build-browser.py     # builds WebGPU and WebGL 2 (--backend webgl for WebGL 2 only)
```

For native WebGPU builds and GPU tests via Dawn, configure CMake with `-DIPR_WEBGPU=ON`. See [Example/Web/README.md](Example/Web/README.md) and [Documentation/Backends.md](Documentation/Backends.md) for details.

## Examples and verification

- [Example/Apple](Example/Apple/README.md): Interactive macOS AppKit rendering lab exercising layers, filters, SDFs, glass materials, portals, outputs, and custom extensions.
- [Example/Android](Example/Android/README.md): Android Vulkan gallery application and native/GPU CTest runner.
- [Example/Web](Example/Web/README.md): Browser demo supporting both WebGPU and WebGL 2.0 backends.

Repository checks:

```sh
python3 Scripts/check-layout.py
swift test                           # requires a Metal-capable Mac; set MTL_DEBUG_LAYER=1 for GPU validation
```

## Documentation

- [Architecture](Documentation/Architecture.md): module boundaries, scene commit and threading, frame construction, pass scheduling, caching, and glass/SDF pipeline
- [Backends and building](Documentation/Backends.md): Metal, CMake core, Android Vulkan, WebGPU (browser and native Dawn), and WebGL 2 setup

## Third-party components

- [Clipper2](https://github.com/AngusJohnson/Clipper2) (`Source/Clipper2`), Boost Software License 1.0
- [RTree](https://github.com/nushoin/RTree) (`Source/Core/RTree`), Public Domain / MIT License
- MaxRects bin packing by Jukka Jylänki (`Source/Core/MaxRects`), Public Domain

See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) for full license texts.

## License

IPR is released under the [MIT License](LICENSE).
