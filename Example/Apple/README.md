# IPR Engine Test Lab

A native macOS AppKit client of the local IPR package. Interactive pages exercise rendering features, public extension protocols, failure recovery, and resource behavior. The **Built-in Filters** section exposes individual filter controls beside live previews. The **Glass** page provides adjustable optical experiments. Engine code is not modified by this example.

## Run

Open [IPRExample.xcodeproj](IPRExample/IPRExample.xcodeproj), select the shared **IPRExample** scheme, and run on **My Mac**. The package reference is `../../..`, relative to the Xcode project directory, so moving the complete repository preserves it. A Metal-capable Mac is required. The existing app deployment target remains macOS 14.9.

From the repository root:

```sh
xcodebuild -project Example/Apple/IPRExample/IPRExample.xcodeproj \
  -scheme IPRExample -destination 'platform=macOS,arch=arm64' \
  -derivedDataPath /tmp/IPRExample-build CODE_SIGNING_ALLOWED=NO build
open /tmp/IPRExample-build/Build/Products/Debug/IPRExample.app
```

This builds Debug and opens the application. On an Intel Mac, use `arch=x86_64`. Build products are kept outside the checkout.

### Local package troubleshooting

If Xcode reports `Missing package product 'IPR'`, inspect the Issue navigator for an earlier package error. `Couldn't load IPR because it is already opened from another project or workspace` means another open Xcode workspace owns the same local checkout. Close that workspace, then close and reopen Example before building. Resolving package versions alone may retain the stale workspace state. The `../../..` reference and package product do not need to change for this error.

To start on a particular page, optionally with one of its presets selected (zero-based, in the preset menu's order):

```sh
open -n /tmp/IPRExample-build/Build/Products/Debug/IPRExample.app --args --page glassFilter --preset 3
```

## Signed distance fields and continuous corners

SDF scenes contain `SDFElementLayer` children whose bounds, corner radii, and union/subtraction operations define the field. `SDFLayer.effect` selects `SDFOutputEffect`, `SDFVisualizationEffect`, `SDFGlassDisplacementEffect`, or `SDFKeyFillHighlightEffect`. Glass filter inputs use `SDFOutputEffect`.

The **Fields & Effects → Continuous corners** page (`--page continuousCorners`) compares
circular and continuous `Layer` clipping side by side. Switch to **Distance and normals**
to inspect bounds-based SDF elements. Controls include a uniform radius, four independent
corner radii, and rotation; presets cover mixed, square, top-only, and clamped corners.
The readout shows the actual `cornerRadius` getter, including `NaN` for mixed corners.

## Using the lab

The window content controller is an `NSSplitViewController`. Its translucent native sidebar uses source-list rows, system symbols, and a standard toolbar toggle with a tracking separator. Drag the pane dividers to resize; collapse and reopen the sidebar with the toolbar button.

Select a page in the categorized sidebar. Use its preset menu to load a reproducible scenario, then adjust the inspector. **Reset** restores that page's default preset. Switching pages discards the prior scene, stops its display link, and releases its resources. **Play**, **Pause**, and **Step** operate on retained layers without rebuilding them.

Every page supports direct manipulation of its scene elements. Drag an element on the canvas to move it; hold **Option** to move its nearest draggable enclosing group when available. Starting a drag pauses playback. The live readout identifies the selected element. Drag translations survive inspector changes and resumed animation; **Reset**, changing presets, and leaving the page restore the default positions. Reference backgrounds remain fixed.

Picking uses example-owned element regions and the public layer geometry, including bounds-origin scrolling, nested planar projection, perspective, and ancestor clipping. Fully clipped or detached targets and singular/invisible projections cannot be picked. Dragging writes `position`, so it also works when setting `frame` would be invalid. On **Rendering and output**, both independently rendered scene trees move in sync when either preview is dragged.

Render scale is selectable independently of image scale. **Auto scale** follows the host display, including backing-scale changes, in both standard and diagnostic hosts. Explicit options are 1×, 1.25×, 1.5×, and 2×. Inspector parameters rebuild scenes for reproducibility; action buttons on the invalidation page mutate the same objects so its counters remain meaningful. Scenario labels identify the last selected preset; changing parameters customizes it.

All scene imagery is generated in code: checkerboards, gradients, premultiplied translucent artwork, a grid for refraction, and labeled orientation quadrants. Native controls and explanatory text surround an IPR-rendered canvas. There are no downloaded assets or third-party dependencies.

## Pages and reproducible scenarios

| Stable ID | Page | Try | Expected observation |
|---|---|---|---|
| `composition` | Layer composition | Group opacity → Per-child fade; Fractional clip; detach/reparent/order actions | Overlaps fade once under group opacity. Clipping follows fractional bounds. Reattached children move to the end of painter's order. |
| `images` | Images and gravity | All 12 gravity choices; content filter (linear, nearest, trilinear); Heavy minification; Heavy minification, trilinear; Transparent aspect fill; image/output scale changes | Shared native pixels retain their logical size contract. Fit and fill differ under clipping; a minified checkerboard aliases with the default linear filter and averages with trilinear. |
| `transforms` | Transforms and anchors | Perspective / parent shadow; Shadow follows 3D; Reflected plane; Root canvas; Near-plane crossing; Flattened nested rotations | The default transparent parent shadows the projected card silhouette. Disable Shadow on parent layer to project the shadow together with the card. Anchor-centered 3D projection changes the reported frame. Children flatten before the parent projection. Root transforms keep a fixed canvas. |
| `references` | Portal and outputs | Move source; drag copies; refresh snapshot | Portal captures at its destination; live and frozen outputs retain the original capture. |
| `glass` | Glass | Backdrop glass versus Own-raster glass; Zero refraction; Narrow refraction band; Play | Field-shaped refraction changes the raster or the captured background. A moving element changes the merged silhouette. |
| `backdrop` | Backdrop capture | Capture ordering; Nested filtered groups; Target edge; unsupported placements; Unfiltered no-op | Capture includes earlier target content, excludes later siblings, and filters foreground children. Unsupported placements draw nothing and recover. |
| `blur` | Blur | Backdrop blur; Own-raster blur; Target edge; Clipped raster; Zero radius | Backdrop edges stay filled because the capture grows by the blur reach, and the target edge is extended. Own-raster blur grows a halo unless clipped. Zero radius passes the input through. |
| `blurFilter` | Blur filter | Radius; Backdrop capture versus Layer raster input; Clipped raster; Wide blur; Zero radius; backdrop image choice | The readout states the reach (three deviations). A backdrop panel blends at every edge; a layer raster grows a halo unless clipped; a radius below half a point passes through. |
| `variableBlurFilter` | Variable blur filter | Radius, edge normalization and fade; masks: vertical, horizontal or radial gradient over an adjustable start/end span, heart shape or none; Bottom edge band (and wide); Top edge band; Backdrop capture versus Layer raster input; Layer raster, edges normalized; Faded edge band on a raster; Full strength, wide; Zero radius | The blur grows along the gradient while the transparent side stays sharp; a layer raster fades at its edges unless normalized, which makes the whole raster opaque; the fade draws nothing where the mask is transparent. |
| `colorMatrixFilter` | Color matrix filter | Base matrices (grayscale, sepia, invert, channel swap, luminance to alpha); saturation, hue, contrast, brightness, `m44`, `m45`; three subjects beside an unfiltered reference | The readout prints the composed 4 × 5 rows. Alpha terms act on straight color: a constant alpha tints the whole raster, including a group's transparent margin. |
| `vibrantColorMatrixFilter` | Vibrant color matrix filter | Matrix composer, clamp limit and hue preservation; coverage: artwork, heart, orientation image or the whole backdrop panel; Grayscale through the artwork; Inverted backdrop; Vivid; Limited with hue preserved | The coverage sublayer's shape fills with a tinted copy of the backdrop beneath the panel and its own color plays no part; the limit cuts channels or scales them together. |
| `colorAddFilter` | Color add filter | RGBA color sliders; Half-transparent red; Add white; Transparent color (pass-through); three subjects beside an unfiltered reference | The add scales with the texel's alpha, leaves transparent texels and the group's margin untouched, and saturates a channel at 1 above the alpha. |
| `colorBrightnessFilter` | Color brightness filter | Amount from -1 to 2; Darken; Unit amount; Zero (pass-through); Saturate | Every channel moves by the amount per unit of alpha, stopping at black or white; zero passes through. |
| `multiplyColorFilter` | Multiply color filter | RGBA factor sliders; Half alpha; Silhouette; Opaque white (pass-through); three subjects beside an unfiltered reference | The premultiplied texel is multiplied by the color premultiplied by its alpha, so black keeps only the alpha and a transparent color erases the layer. |
| `alphaThresholdFilter` | Alpha threshold filter | Amount and RGBA color; a blur radius before the threshold; Erode; Dilate; Hard edge, no blur; blurred disc, translucent artwork and heart subjects; Translucent color | The painted shape keeps a one-pixel antialiased edge computed from the alpha at the pixel corners; raising the amount erodes it, lowering it dilates it; an amount of 1 paints nothing. |
| `alphaSmoothThresholdFilter` | Alpha smooth threshold filter | Start, end, gain and RGBA color; Linear ramp; Hard step; Steep; Plateau; Reversed range; a blur before the filter; blurred disc and heart subjects | The color ramps up between start and end following the gain curve, per texel; gain 0 is a hard step at the middle, gain 1 a flat half inside the range and nothing at its ends. |
| `glassFilter` | Glass background filter | Four silhouettes including a heart path; every inner/outer refraction, layered blur knot, face transfer and fill, bleed, ovalization and visualization control; Backdrop capture versus Layer raster | Refraction stays inside the silhouette; disabled modules show as such in the readout. Presets reproduce the secondary ray, frosted interior, rim blur, tinted face, color bleed and offset-direction outputs. |
| `glassForegroundFilter` | Glass foreground filter | All dispersion, refraction and edge attenuation parameters; four silhouettes; backdrop or own raster; zero dispersion, refraction-only, reversed spectrum and full-silhouette presets | Seven-sample color separation follows the edge; zero dispersion preserves refraction and masking. Drag the panel across the checker background. |
| `filters` | Filter chains and sources | Reverse chain; valid, absent, clipped, external, and duplicate sources; per-child filters | Filter order affects shadow tint. Input-only color layers explicitly disable parent composition. Invalid consumers disappear and recover after Reset. |
| `output` | Rendering and output | Compare output paths; Backdrop fallback; Odd dimensions; explicit flush | Custom readable output and HostView share image content and use the same IOSurface presentation convention. Non-sampleable output still supports backdrop rendering through engine fallback. |
| `invalidation` | Invalidation and lifecycle | Each action button, especially Batch 12 mutations, clear/restore, and failure/retry | Geometry avoids reupload; requests coalesce; failed content retries only on another requested frame. Counters reflect actual callbacks. |
| `stress` | Stress and resources | 100 shared, 500 unique, 2,000 overlapping layers; filtered groups; pool actions | Sharing reduces generation count. Pool release/reacquire demonstrates reuse; purge clears the example-owned cache. |

## Public API coverage matrix

Links below point at the engine contracts rather than private implementation. Multiple constructors that express the same capability share a scenario.

| Public surface | Example coverage |
|---|---|
| [`Layer`](../../Source/Platform/include/IPRLayer.h): content, frame, bounds, position, hierarchy, clipping, opacity, gravity, filters, invalidation | Composition, images, transforms, filters, invalidation. The registry owns scene identities; layer references make mutations deterministic. |
| [`LayerContentGravity`](../../Source/Platform/include/IPRLayer.h): bottom, bottom-left/right, center, left/right, resize, aspect-fit/fill, top, top-left/right | Images: all 12 inspector choices, also exercised at fractional scale in tests. |
| [`LayerImageContent`](../../Source/Platform/include/IPRLayerImageContent.h): image scale, native raster size, shared content, minification with the layer's content filters | Images and output; shared fixtures, the content filter choice and minification presets. |
| [`Layer`](../../Source/Platform/include/IPRLayer.h): CATransform3D, out-of-range normalized anchors, projected frame, subtree flattening | Transforms: three rotation axes, translation, scale, reflection, shear, perspective, anchor sliders, nested rotations and root canvas. |
| [`BackdropLayer`](../../Source/Platform/include/IPRBackdropLayer.h) | Backdrop capture, glass, output fallback, shadow no-op and unsupported-placement choices. |
| [`GlassBackgroundFilter`](../../Source/Platform/include/IPRGlassBackgroundFilter.h): shape, innerRefraction, outerRefraction, blur, face, bleed, gradientOvalization, visualization | The Glass filter page exposes every field of the five configuration structs, ovalization and the three visualizations. The Glass lab page adds an independent exterior shadow and blur profiles; captures near target edges exercise input margins. |
| Image shadow: a layer shadow's color, offset, radius and opacity without a path | Blurs the layer's rendered alpha as a drop shadow. |
| [`BlurFilter`](../../Source/Platform/include/IPRBlurFilter.h): radius, input margin, output growth | The Blur filter page exposes the radius on both input kinds. Blur covers the backdrop capture margin, target-edge extension, own-raster halo and clipping, pass-through at zero radius. |
| [`VariableBlurFilter`](../../Source/Platform/include/IPRVariableBlurFilter.h): radius, mask, normalizesEdges, fade, input margin | The Variable blur filter page binds gradient and shape masks as children of a backdrop panel or a layer raster, with an adjustable gradient span, and exposes edge normalization and the fade. |
| [`ColorMatrixFilter`](../../Source/Platform/include/IPRColorMatrixFilter.h), [`ColorMatrix`](../../Source/Platform/include/IPRColorMatrix.h) | The Color matrix filter page composes any 4 × 5 matrix from base matrices and saturation, hue, contrast, brightness and alpha terms, prints the rows, and shows the whole-raster effect of the constant alpha term on a group with a transparent margin. |
| [`VibrantColorMatrixFilter`](../../Source/Platform/include/IPRVibrantColorMatrixFilter.h): colorMatrix, clampLimit, preservesHue, backdropAware | The Vibrant color matrix filter page draws a backdrop-aware matrix over a coverage sublayer of an ordinary panel (or over a whole backdrop panel), composes the matrix like the color matrix page and exposes the limit and hue preservation. |
| [`MultiplyColorFilter`](../../Source/Platform/include/IPRMultiplyColorFilter.h): color | The Multiply color filter page exposes the RGBA factor on the color add page's subjects. |
| [`ColorAddFilter`](../../Source/Platform/include/IPRColorAddFilter.h): color | The Color add filter page exposes the RGBA color beside an unfiltered reference on three subjects, including a group with a transparent margin. |
| [`ColorBrightnessFilter`](../../Source/Platform/include/IPRColorBrightnessFilter.h): amount | The Color brightness filter page exposes negative, zero, unit and saturating amounts on the same subjects. |
| [`AlphaSmoothThresholdFilter`](../../Source/Platform/include/IPRAlphaSmoothThresholdFilter.h): start, end, amount, color | The Alpha smooth threshold filter page ramps a blurred or translucent subject's alpha through every gain, including reversed and empty ranges. |
| [`AlphaThresholdFilter`](../../Source/Platform/include/IPRAlphaThresholdFilter.h): amount, color | The Alpha threshold filter page thresholds a raster's own alpha or a blurred one, so the amount erodes or dilates the painted shape, on an image, a disc, translucent artwork and a heart path. |
| [`Filter`, `FilterInputs`, `FilterOutput`](../../Source/Platform/include/IPRFilter.h): ordered passes, result/source regions, sourceLayers, failure and notifications | `TintFilter` is a source-consuming Metal compute filter. Filter chains and invalidation exercise real callbacks. It honors frame, UV and sample bounds, initializes the valid output extent, and produces premultiplied color. |
| [`LayerContent`](../../Source/Platform/include/IPRLayerContent.h): logical/raster size, atlas writes, high-precision hint, standalone texture, failure and notifications | `ProceduralContent` provides a complete working color-content implementation in Extensions. |
| [`LayerRenderContent`](../../Source/Platform/include/IPRLayerRenderContent.h): frame, atlasRect, sampleRect | Tint shader region mapping. This metadata is observed in the render callback; pooled textures are not kept for later CPU reads. |
| [`RenderContext`](../../Source/Platform/include/IPRRenderContext.h), [`TextureDescriptor`](../../Source/Platform/include/IPRTextureDescriptor.h): device, commands, logical/drawable sizes and texture acquisition | Custom content uses the current command buffer and fully initialized staging buffers. Tint uses drawable-size temporary output. Built-in filters exercise temporary textures and the full-screen quad. |
| [`LayerRenderer`](../../Source/Platform/include/IPRLayerRenderer.h): root/output attachment, scale, storage override, redraw, synchronous flush | DiagnosticHost, output, invalidation, precision and stress. |
| [`RenderOutput`](../../Source/Platform/include/IPRRenderOutput.h), [`SurfaceOutput`](../../Source/IPR/SurfaceOutput.swift), [`HostView`](../../Source/IPR/HostView.swift) | Standard pages use HostView. Output compares HostView/SurfaceOutput with a CPU-readable custom target; diagnostic pages expose actual frames and pixels. |
| [`TexturePool`](../../Source/Platform/include/IPRTexturePool.h): acquire, release, endFrame, purge, debug counts/memory | Stress page's explicitly separate example-owned pool. Debug statistics are compiled out of Release. |

Layer names and enum/type metadata are support interfaces, not separate rendering pages. The app makes no calls to engine-private headers.

## Implementation map

- `PageID` is the sole page registry, including stable identity, inspector descriptors, preset values and behavior explanations. `LabPage` implements the example-local `ExamplePage` scene/inspector/resize/reset/activation/teardown contract.
- `FoundationScenes`, `EffectScenes`, `FilterShowcaseScenes` (the Built-in Filters section), and `DiagnosticScenes` contain scene construction. `Fixtures` creates repeatable input content. `Extensions` and `LabShaders.metal` are working public API client examples.
- `ViewController` owns navigation and hosts. `AnimationDriver` uses an NSView display link. `RenderingHost` owns custom output/readback. `Inspector` builds native controls with weak page captures.
- The app target uses nonisolated-by-default Swift declarations for Objective-C rendering-protocol conformances. AppKit controllers, pages, controls and animation ownership are explicitly on the main actor. All engine mutations and renders run on the main thread.

## Validation

From the repository root:

```sh
xcodebuild -project Example/Apple/IPRExample/IPRExample.xcodeproj \
  -scheme IPRExample -destination 'platform=macOS' \
  -derivedDataPath /tmp/IPRExample-build CODE_SIGNING_ALLOWED=NO build

xcodebuild -project Example/Apple/IPRExample/IPRExample.xcodeproj \
  -scheme IPRExample -configuration Release -destination 'platform=macOS' \
  -derivedDataPath /tmp/IPRExample-release CODE_SIGNING_ALLOWED=NO build

MTL_DEBUG_LAYER=1 swift test
```

Engine regression tests live in `Tests/PlatformTests`; use `swift test` from the repository root. The Example scheme has no empty hosted test target.

Visual QA should also cover all pages, slider changes, presets and Reset, narrow/wide window sizes, fractional scale, Play/Pause/Step, repeat navigation, and the long scrolling inspectors. Pixel and counter tests complement the rendered UI inspection; they do not certify visual appearance on every GPU/display.

## Limits and interpreting diagnostics

- Root frame cannot be assigned while a transform is active. DiagnosticHost resizes root bounds directly; the misuse is covered in an isolated exception test.
- `IPR.HostView` requires a Metal device. The application checks availability before constructing a host; tests require a Metal-capable machine.
- CPU wall time includes synchronous engine rendering, GPU completion wait, CPU readback and example presentation preparation. It is not pure GPU time or FPS. No private renderer metrics are presented.
- Pool memory/counts describe the example-owned pool only. They do not expose internal renderer memory usage.
- See [Architecture](../../Documentation/Architecture.md) and [Backends](../../Documentation/Backends.md) for engine details.
