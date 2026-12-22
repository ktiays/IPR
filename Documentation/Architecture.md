# Architecture

IPR (*In-Process Rendering*) separates rendering policy from GPU execution so the same scene semantics, pass scheduling, and resource policies run across Metal, Vulkan, WebGPU, and WebGL 2.

## Module Boundaries

- **`IPRCore` (`Source/Core`)**: Portable C++20 engine with no OS or graphics API dependencies. Owns the retained layer tree (`Layer`, `ShapeLayer`, `GradientLayer`, `BackdropLayer`, `PortalLayer`, `LayerOutput`, `SDFLayer`, `SDFElementLayer`), vector paths and boolean operations (`Path`), filter/content models, incremental scene snapshots (`SceneSnapshot`), damage tracking, content-atlas allocation (`ContentAtlases`), raster/SDF/shadow caching, and backend-neutral frame construction (`FrameBuilder`, `FrameRecorder`, `FrameSchedule`).
- **`IPRPlatform` (`Source/Platform/Metal`, `Bridge`, `include`)**: Metal backend and Objective-C API for iOS and macOS.
- **`IPR` (`Source/IPR`)**: Swift module re-exporting `IPRPlatform` with `HostView` (`UIView` / `NSView`) and triple-buffered `IOSurface` presentation (`SurfaceOutput`).
- **`IPRVulkan` / `IPRAndroid` (`Source/Platform/Vulkan`, `Source/Platform/Android`)**: Vulkan 1.0 backend (`IPRVulkanResources` + executor) and Android swapchain, pre-rotation, and bitmap integration.
- **`IPRWebGPU` (`Source/Platform/WebGPU`)**: WebGPU backend targeting `webgpu.h` (Emscripten `emdawnwebgpu` in browsers and Dawn natively).
- **`IPRWebGL` (`Source/Platform/WebGL`)**: WebGL 2.0 (`#version 300 es`) browser backend via Emscripten.

IPR does not implement an implicit animation engine or presentation tree. Each frame renders the exact committed values on every layer; higher-level frameworks (such as UiUi) drive animation and commit per-frame values.

## Scene Commit and Threading

All Objective-C/Swift and C++ layer mutations happen on the owning main thread. `LayerRenderer` supports two threading modes:

- **Main-thread rendering**: `FrameBuilder` inspects the live layer tree directly on the owning thread and encodes the GPU frame inline.
- **Dedicated render thread**: On commit, the owning thread publishes an immutable `SceneCommit` delta carrying changed layer state, immutable image pixels, and copyable filter/content snapshots. A background render thread applies commits to its render-side scene and encodes frames asynchronously without blocking input or layout.

Custom contents or filters that cannot produce an immutable snapshot stay confined to main-thread rendering.

## Frame Construction and Scheduling

Each frame moves through four stages owned by `IPRCore`:

1. **Incremental scene preparation (`SceneSnapshot`)**: Updates only modified subtrees, resolves weak-source property matching (`match(_:from:)`), portal replays, layer-output dependencies, backdrop group membership, occlusion culling, and subtree raster-cache eligibility.
2. **Resource preparation (`FrameBuilder`, `ContentAtlases`, caches)**: Admits small, stable contents (such as rasterized `ShapeLayer` paths) into shared MaxRects-packed atlases; routes large or standalone textures separately; maintains bounded transient texture pools and LRU raster/SDF/shadow caches under `ResourceBudget`.
3. **Pass recording (`FrameRecorder`)**: Walks the scene in painter's order, recording composite draws, rounded-corner masks, 3D planar projections, mesh transforms, backdrop captures, filter chains (separable Gaussian and variable blurs, color matrices, vibrancy, alpha thresholds, displacement, glass refraction/dispersion), SDF evaluation, and shadows into a backend-neutral `FrameDescription`.
4. **Scheduling (`FrameSchedule`)**: Resolves resource lifetimes, read/write dependencies, pass ordering, and per-pass resource transitions (such as Vulkan image layout/access barriers or WebGPU usage transitions) before presenting the final frame target.

## Damage and Retention

When a backend supplies a retained frame target, `FrameBuilder` tracks dirty regions across frames and restricts redraws to the damaged area expanded by filter/backdrop reach. Backdrop groups similarly retain their captured and filtered buffers across frames when nothing beneath them changed.

## Glass and Signed Distance Field Pipeline

`SDFLayer` evaluates signed distance fields from bounds-based `SDFElementLayer` children using smooth union or subtraction and optional Gaussian field blur. Consumers attach an effect directly to `SDFLayer.effect`:

- `SDFOutputEffect` publishes the distance/normal field for `GlassBackgroundFilter`, `GlassForegroundFilter`, or `SDFGlassDisplacementEffect`.
- `SDFKeyFillHighlightEffect` renders directional rim lighting derived from field gradients.
- `SDFVisualizationEffect` renders distance isolines or surface normals for inspection.

`GlassBackgroundFilter` combines inner/outer edge refraction, multi-knot layered blur, face luminance transfer and tinting, color bleed, and gradient ovalization over either a backdrop capture or a layer's own raster. `GlassForegroundFilter` adds chromatic dispersion and edge-attenuated refraction.
