//
//  Created by ktiays on 2026/9/6.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

import AppKit
import IPR

struct LabControl {
    enum Kind {
        case slider(ClosedRange<Double>)
        case toggle
        case choice([String])
        case action
        case heading
    }
    let key: String
    let title: String
    let kind: Kind
    let initial: Double
    static func slider(_ key: String, _ title: String, _ range: ClosedRange<Double>, _ value: Double) -> Self {
        Self(key: key, title: title, kind: .slider(range), initial: value)
    }
    static func toggle(_ key: String, _ title: String, _ value: Bool = false) -> Self {
        Self(key: key, title: title, kind: .toggle, initial: value ? 1 : 0)
    }
    static func choice(_ key: String, _ title: String, _ names: [String], _ index: Int = 0) -> Self {
        Self(key: key, title: title, kind: .choice(names), initial: Double(index))
    }
    static func action(_ key: String, _ title: String) -> Self {
        Self(key: key, title: title, kind: .action, initial: 0)
    }
    /// A section label in the inspector; it holds no value.
    static func heading(_ title: String) -> Self {
        Self(key: "heading." + title, title: title, kind: .heading, initial: 0)
    }
}

struct LabPreset {
    let title: String
    let values: [String: Double]
    init(_ title: String, _ values: [String: Double] = [:]) {
        self.title = title
        self.values = values
    }
}

enum PageID: String, CaseIterable {
    case composition, references, images, transforms, continuousCorners, primitives, sdfComposition, glass, backdrop, shadows, blur, paths
    case blurFilter, variableBlurFilter, colorMatrixFilter, vibrantColorMatrixFilter, colorAddFilter, colorBrightnessFilter, multiplyColorFilter
    case alphaThresholdFilter, displacementMapFilter, sdfGlassDisplacementFilter
    case alphaSmoothThresholdFilter, glassFilter, glassForegroundFilter, shadowFilter, sdfVisualizationFilter
    case filters, extensions, output, invalidation, stress

    var title: String {
        switch self {
        case .references: return "Portal and outputs"
        case .composition: return "Layer composition"
        case .images: return "Images and gravity"
        case .transforms: return "Transforms and anchors"
        case .continuousCorners: return "Continuous corners"
        case .primitives: return "SDF primitives"
        case .sdfComposition: return "SDF composition"
        case .glass: return "Glass"
        case .backdrop: return "Backdrop capture"
        case .shadows: return "Shadows"
        case .blur: return "Blur"
        case .paths: return "Paths"
        case .blurFilter: return "Blur filter"
        case .variableBlurFilter: return "Variable blur filter"
        case .colorMatrixFilter: return "Color matrix filter"
        case .vibrantColorMatrixFilter: return "Vibrant color matrix filter"
        case .colorAddFilter: return "Color add filter"
        case .colorBrightnessFilter: return "Color brightness filter"
        case .multiplyColorFilter: return "Multiply color filter"
        case .alphaThresholdFilter: return "Alpha threshold filter"
        case .alphaSmoothThresholdFilter: return "Alpha smooth threshold filter"
        case .glassFilter: return "Glass background filter"
        case .glassForegroundFilter: return "Glass foreground filter"
        case .shadowFilter: return "Image shadow"
        case .displacementMapFilter: return "Displacement map filter"
        case .sdfGlassDisplacementFilter: return "SDF glass displacement filter"
        case .sdfVisualizationFilter: return "SDF visualization filter"
        case .filters: return "Filter chains and sources"
        case .extensions: return "Custom extensions"
        case .output: return "Rendering and output"
        case .invalidation: return "Invalidation and lifecycle"
        case .stress: return "Stress and resources"
        }
    }
    var symbol: String {
        switch self {
        case .references: return "rectangle.on.rectangle"
        case .composition: return "square.3.layers.3d"
        case .images: return "photo"
        case .transforms: return "rotate.3d"
        case .continuousCorners: return "rectangle.roundedtop"
        case .primitives: return "circle.square"
        case .sdfComposition: return "circle.hexagongrid"
        case .glass: return "drop"
        case .backdrop: return "rectangle.on.rectangle"
        case .shadows: return "square.on.square.dashed"
        case .blur: return "aqi.medium"
        case .paths: return "scribble.variable"
        case .blurFilter: return "circle.dotted"
        case .variableBlurFilter: return "circle.lefthalf.striped.horizontal"
        case .colorMatrixFilter: return "paintpalette"
        case .vibrantColorMatrixFilter: return "rectangle.on.rectangle.angled"
        case .colorAddFilter: return "plus.circle"
        case .colorBrightnessFilter: return "sun.max"
        case .multiplyColorFilter: return "multiply.circle"
        case .alphaThresholdFilter: return "circle.lefthalf.filled"
        case .alphaSmoothThresholdFilter: return "circle.righthalf.filled"
        case .glassFilter: return "drop.halffull"
        case .glassForegroundFilter: return "rainbow"
        case .shadowFilter: return "square.2.layers.3d.bottom.filled"
        case .displacementMapFilter, .sdfGlassDisplacementFilter: return "arrow.up.left.and.arrow.down.right"
        case .sdfVisualizationFilter: return "circle.circle"
        case .filters: return "line.3.horizontal.decrease.circle"
        case .extensions: return "puzzlepiece.extension"
        case .output: return "display"
        case .invalidation: return "arrow.triangle.2.circlepath"
        case .stress: return "speedometer"
        }
    }
    var category: String {
        switch self {
        case .composition, .references, .images, .transforms: return "Foundations"
        case .continuousCorners, .primitives, .sdfComposition, .glass, .backdrop, .shadows, .blur, .paths: return "Fields & Effects"
        case .blurFilter, .variableBlurFilter, .colorMatrixFilter, .vibrantColorMatrixFilter, .colorAddFilter, .colorBrightnessFilter, .multiplyColorFilter,
            .alphaThresholdFilter, .alphaSmoothThresholdFilter, .glassFilter, .glassForegroundFilter, .shadowFilter, .sdfVisualizationFilter, .displacementMapFilter, .sdfGlassDisplacementFilter:
            return "Built-in Filters"
        default: return "Developer Lab"
        }
    }
    var instrumented: Bool { [.transforms, .extensions, .output, .invalidation, .stress].contains(self) }
    var animated: Bool {
        [.composition, .transforms, .sdfComposition, .glass, .backdrop, .blur, .blurFilter, .variableBlurFilter, .vibrantColorMatrixFilter, .glassFilter, .glassForegroundFilter, .sdfVisualizationFilter, .stress].contains(self)
    }
    var explanation: String {
        switch self {
        case .references: return "Upper left: source. Upper right: Portal replays against its own background. Lower left: live output copies the source pixels. Lower right: frozen output changes only when refreshed."
        case .composition: return "Explore a retained layer tree: geometry, painter’s order, clipping and opacity. Add, detach and reparent the orange child."
        case .images: return "One native-pixel image is shared by two layers. Compare logical image scale, placement gravity and output resolution."
        case .transforms: return "Rotate a colored subtree in 3D. By default its transparent parent adds a shadow after projection; switch the shadow to the card to compare."
        case .continuousCorners: return "Compare circular corners on the left with continuous corners on the right. Use one radius or adjust each corner independently; switch to the analytic distance and normal field."
        case .primitives: return "Bounds-based circle, rectangle and rounded rectangle elements rendered through the SDF visualization effect."
        case .sdfComposition: return "Combine bounds-based elements using union or subtraction and adjust field smoothness."
        case .glass: return "Refract an image or the previously drawn backdrop through a merged distance field. The moving second element changes the silhouette."
        case .backdrop: return "A backdrop reads earlier content from its nearest presented target. Later siblings remain in front; drawn children are filtered with the capture."
        case .shadows: return "Explore shadows derived from the rendered input alpha, with blur, offset and clipping."
        case .blur: return "Blur the previously drawn backdrop, or a layer’s own raster, with a separable Gaussian blur. The capture grows by the blur’s reach so the panel’s edges stay filled."
        case .paths:
            return "Draw vector paths with ShapeLayer. Adjust fill rules, stroke width, joins, caps and translucent stroke color."
        case .blurFilter:
            return "Every parameter of BlurFilter: a Gaussian with the given standard deviation, applied to the backdrop capture beneath a panel or to a layer’s own raster."
        case .variableBlurFilter:
            return
                "Every parameter of VariableBlurFilter: a Gaussian whose deviation is twice the radius times the mask child’s alpha at each pixel, applied to the backdrop capture beneath a panel or to a layer’s own raster. The mask is a linear or radial gradient over an adjustable span, a heart shape, or none (with no mask, the filter draws nothing)."
        case .colorMatrixFilter:
            return
                "Every parameter of ColorMatrixFilter: a 4 × 5 matrix over straight RGBA. The inspector composes it from a base matrix and saturation, hue, contrast, brightness and alpha terms; the readout shows the resulting rows. The left copy is unfiltered."
        case .vibrantColorMatrixFilter:
            return
                "Every parameter of VibrantColorMatrixFilter: the matrix maps the backdrop beneath the panel, the limit caps the mapped color, and the panel’s coverage sublayer is filled with the result while its own color plays no part."
        case .multiplyColorFilter:
            return
                "Every parameter of MultiplyColorFilter: a straight RGBA color whose premultiplied value multiplies each texel’s premultiplied channels. The left copy is unfiltered."
        case .colorAddFilter:
            return
                "Every parameter of ColorAddFilter: a straight RGBA color whose premultiplied value is added to each texel per unit of the texel’s alpha. Transparent texels stay transparent. The left copy is unfiltered."
        case .colorBrightnessFilter:
            return
                "Every parameter of ColorBrightnessFilter: an amount added to red, green, and blue per unit of alpha. Negative amounts darken; zero passes the input through unchanged. The left copy is unfiltered."
        case .alphaThresholdFilter:
            return
                "Every parameter of AlphaThresholdFilter: the amount that alpha must exceed and the color painted there. A blur before the threshold turns the subject’s alpha into a gradient, so the amount erodes or dilates the painted shape. The left copy is unfiltered."
        case .alphaSmoothThresholdFilter:
            return
                "Every parameter of AlphaSmoothThresholdFilter: the alpha range from start to end, the gain reshaping the ramp between them, and the color. A blur before the filter gives the subject an alpha gradient for the ramp to map. The left copy is unfiltered."
        case .glassFilter:
            return "Every parameter of GlassBackgroundFilter, grouped as in the API: silhouette, inner and outer refraction, layered blur, face transfer and fill, bleed, direction and visualization."
        case .glassForegroundFilter:
            return "Refract and disperse previously composed color along an SDF edge. Adjust all foreground parameters, compare with zero dispersion, or apply the filter to a layer raster to see its transparent interior."
        case .shadowFilter:
            return "A layer shadow without a path: blurs the layer's rendered alpha. Adjust radius, offset, opacity and color."
        case .displacementMapFilter, .sdfGlassDisplacementFilter:
            return "Warp content with a signed map generated from a distance field. Adjust the band, curvature, direction and mask independently."
        case .sdfVisualizationFilter:
            return "SDFVisualizationEffect displays a field composed from bounds-based elements. Adjust the silhouette, size and smoothness."
        case .filters: return "Filters execute in array order. Bound descendant sources are supplied offscreen instead of being composited twice."
        case .extensions: return "Working public-protocol implementations of procedural texels and Metal tint/source filtering."
        case .output: return "Left: custom RenderOutput with readable texture. Right: HostView using SurfaceOutput. Both share the same image content."
        case .invalidation: return "Mutate the same live objects and observe actual output, generation and filter counts. Buttons do not reconstruct the scene."
        case .stress: return "A repeatable workload with bounded layer counts. Timings measure synchronous CPU wall time, including GPU wait and example output work."
        }
    }
    var expected: String {
        switch self {
        case .continuousCorners: return "Zero leaves a square corner. Drawing clamps each radius to half the shorter side. The readout shows NaN when the four requested values differ; uniform assignment restores a valid cornerRadius."
        case .composition: return "Group opacity fades overlapping children once. Fractional clipping follows pixel centers. Reattaching appends the child in painter’s order."
        case .images:
            return "Image scale changes logical size. Aspect fit leaves space; aspect fill crops only when clipping is enabled. The content filter controls minified and magnified sampling: linear (the default) keeps sharp detail that aliases under heavy minification, nearest picks single texels, and trilinear averages minified patterns through a mip chain."
        case .transforms:
            return
                "Parent-layer shadows use the projected card silhouette; card-layer shadows rotate with its plane. A root transform projects the entire scene, including either shadow. Setting frame with an active transform is unsupported."
        case .primitives:
            return
                "The visualization follows the element bounds and corner radii. Vector paths remain available as ShapeLayer content on the Paths page."
        case .sdfComposition:
            return "Union combines the elements; subtraction removes the second element. Smoothness controls their transition."
        case .references: return "Drag the source or either copy. Move the source to compare destination capture with original-position capture; refresh the frozen output explicitly."
        case .glass: return "Refraction is confined to the field silhouette. Zero amount preserves the underlying image within that silhouette."
        case .backdrop:
            return
                "Transformed backdrops and backdrops inside a source or SDF layer draw nothing. Restoring the supported preset restores capture. An unfiltered backdrop with no children is visually a no-op."
        case .shadows: return "The input-alpha shadow can extend beyond the frame and is cropped by clipToBounds."
        case .blur:
            return
                "Backdrop edges show blurred surroundings, never a dark or transparent rim, even against the target edge. An own-raster blur grows a halo past the frame unless clipped. Zero radius passes the input through."
        case .paths:
            return
                "The self-crossing star fills both lobes under either rule; the glyph shows holes only under even-odd. A translucent stroke shows the fill beneath it without a seam. The R = 10 circle stroked with half-width 20 is a solid disc. Miter joins become bevels beyond the limit."
        case .blurFilter:
            return "A backdrop panel blends with its surroundings at every edge. A layer raster grows a halo of three deviations unless clipped. A radius below half a point passes the input through."
        case .variableBlurFilter:
            return
                "The blur grows along the gradient while the transparent side stays sharp to its last pixel. A layer raster fades at its edges unless they are normalized, which makes the whole raster opaque including transparent regions; the fade draws nothing where the mask is transparent. Zero radius passes the input through."
        case .colorMatrixFilter:
            return
                "Identity leaves the subject unchanged. Alpha terms apply after unpremultiplication: a constant alpha tints the whole raster, including the group’s transparent margin. Straight color above the new alpha adds over the background."
        case .vibrantColorMatrixFilter:
            return
                "Identity leaves the backdrop unchanged; the mask shows only through the matrix’s effect. Drag the panel or the floating artwork to see the capture follow. A limit cuts each channel, or scales all three together when hue is preserved; without a mask the whole panel is mapped."
        case .multiplyColorFilter:
            return
                "Opaque white passes the input through, black keeps only the alpha as a silhouette, and a transparent color erases the subject. The color’s alpha scales the texel’s alpha and, through premultiplication, its color."
        case .colorAddFilter:
            return
                "The add scales with the texel’s alpha, so translucent artwork receives proportionally less and the group’s empty margin nothing. A channel saturates at 1 above the alpha and then brightens whatever is beneath. A transparent color passes the input through."
        case .colorBrightnessFilter:
            return
                "Every channel moves by the same amount per unit of alpha; a negative amount stops at black and a large one saturates at white. Zero passes the input through."
        case .alphaThresholdFilter:
            return
                "The painted shape has a one-pixel antialiased edge computed from the alpha at the pixel corners. Raising the amount erodes the shape, lowering it dilates it; an amount of 1 paints nothing. The color’s alpha scales the whole output."
        case .alphaSmoothThresholdFilter:
            return
                "Gain 0.5 is a straight ramp from start to end, gain 0 a hard step at the middle, and gain 1 a flat half inside the range with nothing at or beyond its ends. Each texel maps its own alpha, so a hard edge stays hard. A reversed range descends; an empty range paints nothing."
        case .glassFilter:
            return
                "Refraction stays inside the silhouette. The heart path and the smooth union keep their analytic direction; single primitives add ovalization. Zero amount leaves the input in place. Disabled modules add no passes."
        case .glassForegroundFilter:
            return "Dispersion separates colors at high-contrast edges. Zero dispersion keeps ordinary refraction and the edge mask. Zero height gives a step at the offset. A backdrop preserves earlier content beneath the transparent interior; a layer raster exposes the mask."
        case .shadowFilter:
            return
                "The input-alpha shadow extends past the frame unless clipped and shares the layer’s opacity and transform."
        case .displacementMapFilter, .sdfGlassDisplacementFilter:
            return "Negative amounts pull samples inward. Zero amount preserves the image inside the mask. Positive mask inset crops the silhouette without moving the displacement band."
        case .sdfVisualizationFilter:
            return "The visualization shows distance and direction around the bounds-based silhouette."
        case .filters:
            return
                "Order changes the shadow’s tint. Multiple filters can share an input. Missing sources fail the consumer; Restore defaults recovers it. Parent opacity applies to the composed group."
        case .extensions:
            return
                "Custom texels initialize their entire atlas slot. Notifications request redraw. Standalone texture selection happens under minification; counters show which path ran."
        case .output:
            return
                "Both outputs should agree. Dropping shader-read usage on the custom target exercises backdrop fallback without changing the image. Pixel samples are premultiplied RGBA."
        case .invalidation:
            return
                "Geometry changes need no texel regeneration. Several mutations before a run-loop turn coalesce. Failed content retries only after another explicit request. Clearing removes stale pixels."
        case .stress: return "Sharing reduces content generation. Inactive pages stop animation. Pool statistics describe the example-owned pool, not the renderer’s private cache."
        }
    }
    var controls: [LabControl] {
        switch self {
        case .continuousCorners:
            return [
                .heading("RENDERING"),
                .choice("mode", "View", ["Layer clipping", "Distance and normals"]),
                .slider("rotation", "Rotation (degrees)", -30...30, 0),
                .heading("CORNER RADII"),
                .toggle("independent", "Four independent corners"),
                .slider("radius", "Uniform radius", 0...140, 48),
                .slider("tl", "Top left", 0...140, 72),
                .slider("tr", "Top right", 0...140, 8),
                .slider("bl", "Bottom left", 0...140, 24),
                .slider("br", "Bottom right", 0...140, 48),
            ]
        case .composition:
            return [
                .slider("opacity", "Opacity", 0...1, 0.65), .toggle("individual", "Fade children individually"), .toggle("clip", "Clip parent"),
                .slider("scroll", "Bounds origin X", -60...120, 0), .slider("fraction", "Fractional clip offset", 0...1, 0.25), .action("detach", "Detach / reattach child"),
                .action("reparent", "Reparent child"), .action("order", "Bring blue layer to front"),
            ]
        case .images:
            return [
                .choice(
                    "gravity",
                    "Content gravity",
                    ["Bottom", "Bottom left", "Bottom right", "Center", "Left", "Resize", "Aspect fit", "Aspect fill", "Right", "Top", "Top left", "Top right"],
                    6
                ), .choice("pattern", "Image fixture", Fixtures.Pattern.allCases.map(\.rawValue), 3), .slider("imageScale", "Image pixels per point", 0.5...4, 1),
                .slider("size", "Layer size multiplier", 0.08...1.8, 1), .toggle("clip", "Clip image", true), .toggle("fractional", "Fractional bounds", true),
                .choice("filter", "Content filter", ["Linear", "Nearest", "Trilinear"], 0),
            ]
        case .transforms:
            return [
                .toggle("shadow", "Include shadow", true), .toggle("parentShadow", "Shadow on parent layer", true),
                .slider("rx", "Rotation X (degrees)", -180...180, 15), .slider("ry", "Rotation Y (degrees)", -180...180, 30),
                .slider("rz", "Rotation Z (degrees)", -180...180, -10), .slider("sx", "Scale X", -2...2, 1), .slider("sy", "Scale Y", -2...2, 1),
                .slider("shear", "Shear", -1...1, 0), .slider("perspective", "Perspective m34", -0.01...0.01, -0.002), .slider("ax", "Anchor X", -0.5...1.5, 0.5),
                .slider("ay", "Anchor Y", -0.5...1.5, 0.5), .slider("tx", "Translation X", -120...120, 0), .slider("ty", "Translation Y", -120...120, 0),
                .toggle("root", "Transform fixed-canvas root"), .toggle("clip", "Clip transformed subtree"),
                .toggle("nested", "Opposing child rotation"),
            ]
        case .primitives:
            return [
                .choice("shape", "Primitive", ["Circle", "Rectangle", "Rounded rectangle"]),
                .slider("radius", "Radius / half width", 4...100, 65), .slider("tl", "Top leading radius", 0...80, 24), .slider("bl", "Bottom leading radius", 0...80, 44),
                .slider("br", "Bottom trailing radius", 0...80, 8), .slider("tr", "Top trailing radius", 0...80, 32), .toggle("degenerate", "Degenerate geometry"),
            ]
        case .sdfComposition:
            return [
                .choice("blend", "Element operation", ["Union", "Subtraction"]), .slider("smooth", "Smoothness", 0...100, 35),
                .slider("distance", "Element separation", 0...240, 100),
                .slider("rotation", "Similarity rotation", -180...180, 0),  .toggle("empty", "Remove second source"),
                .toggle("replace", "Replace circle with rectangle"),
            ]
        case .references:
            return [.action("moveSource", "Move source"), .action("refresh", "Refresh frozen output")]
        case .glass:
            return [

                .slider("bleedBlack", "Bleed black endpoint", 0...1, 0.9),
                .toggle("bleedDarken", "Bleed darken blend", true),
                .slider("bleedOpacity", "Bleed opacity", 0...1, 0),
                .slider("bleedAmount", "Bleed amount (pt)", -100...100, 0),
                .slider("bleedHeight", "Bleed height (pt)", 0...100, 40),
                .slider("bleedRadius", "Bleed blur radius (pt)", 0...80, 0),
                .slider("faceOpacity", "Face opacity", 0...1, 1),
                .slider("outerAmount", "Outer ray amount (pt)", -80...80, 0),
                .slider("outerHeight", "Outer ray height (pt)", 0...80, 20),
                .slider("outerOpacity", "Outer ray opacity", 0...1, 0),
                .slider("faceBlack", "Face black endpoint", 0...1, 0),
                .slider("faceSaturation", "Face saturation", 0...2, 1),
                .slider("faceFill", "Face white fill", 0...1, 0),
                .slider("glassBlurRadius", "Backdrop blur radius (pt)", 0...24, 0),
                .choice("glassBlurProfile", "Layered blur", ["Disabled", "Uniform", "Interior", "Rim"]),
                .toggle("ordinary", "Use own raster instead of backdrop"), .slider("height", "Inner refraction height (pt)", 0...200, 20), .slider("amount", "Inner refraction amount (pt)", -200...200, -12),
                .choice("view", "Output", ["Refraction", "Offset magnitude", "Offset direction"]),
                .slider("smooth", "Shape smoothness", 0...90, 35), .slider("distance", "Shape separation", 0...160, 70),
            ]
        case .backdrop:
            return [
                .choice("placement", "Placement", ["Supported", "Transformed", "Inside source", "Inside SDF", "Used as source"]),
                .toggle("nested", "Inside nested filtered groups"), .toggle("foreground", "Draw foreground child", true), .toggle("late", "Draw later foreground sibling", true),
                .toggle("unfiltered", "Remove backdrop filters"), .slider("edge", "Move to target edge", -160...200, 0),
                .slider("margin", "Capture margin / refraction", 0...80, 25),
            ]
        case .shadows:
            return [
                .slider("radius", "Blur standard deviation", 0...45, 12),
                .slider("dx", "Offset X", -60...60, 18), .slider("dy", "Offset Y", -60...60, 20), .slider("opacity", "Shadow opacity", 0...1, 0.8),
                .choice("color", "Shadow color", ["Black", "Blue", "Magenta"]), .toggle("clip", "Clip shadow to bounds"), .toggle("parentClip", "Clip enclosing layer"),
                .slider("rotation", "Layer rotation", -90...90, 0), .toggle("backdrop", "Apply shadow to backdrop"),
            ]
        case .blur:
            return [
                .slider("radius", "Blur standard deviation", 0...40, 12), .toggle("ordinary", "Use own raster instead of backdrop"),
                .toggle("clip", "Clip to bounds"), .toggle("foreground", "Draw foreground child", true), .toggle("late", "Draw later foreground sibling", true),
                .slider("edge", "Move to target edge", -160...200, 0),
            ]
        case .paths:
            return [
                .choice("shape", "Path", ["Self-crossing star", "Glyph with holes", "Heart", "Circle R = 10", "Cusp"]),
                .choice("fillRule", "Fill rule", ["Non-zero", "Even-odd"]), .toggle("fill", "Fill", true),
                .slider("width", "Stroke width", 0...60, 12), .choice("join", "Line join", ["Miter", "Bevel", "Round"]),
                .choice("cap", "Line cap", ["Butt", "Square", "Round"]), .slider("miterLimit", "Miter limit", 1...10, 4),
                .slider("strokeAlpha", "Stroke opacity", 0...1, 0.6),
            ]
        case .blurFilter:
            return [
                .heading("BLUR FILTER"), .slider("radius", "Radius (standard deviation, pt)", 0...40, 8),
                .heading("SCENE"), .choice("input", "Filter input", ["Backdrop capture", "Layer raster"]),
                .toggle("clip", "Clip to bounds"), .toggle("foreground", "Child inside the blurred layer", true),
                .choice("backdrop", "Backdrop image", ["Grid", "Orientation quadrants", "Checkerboard", "Gradient", "Artwork"], 1),
            ]
        case .variableBlurFilter:
            return [
                .heading("VARIABLE BLUR FILTER"), .slider("radius", "Radius (half the deviation, pt)", 0...40, 8),
                .toggle("normalizeEdges", "Normalize edges"), .toggle("fade", "Fade (nothing where the mask is transparent)"),
                .heading("SCENE"), .choice("mask", "Mask", ["Vertical gradient", "Horizontal gradient", "Radial gradient", "Heart shape", "None (full strength)"]),
                .slider("gradientStart", "Gradient start (transparent, fraction)", 0...1, 0), .slider("gradientEnd", "Gradient end (opaque, fraction)", 0...1, 1),
                .choice("input", "Filter input", ["Backdrop capture", "Layer raster"]), .toggle("foreground", "Child inside the blurred layer", true),
                .choice("backdrop", "Backdrop image", ["Grid", "Orientation quadrants", "Checkerboard", "Gradient", "Artwork"], 1),
            ]
        case .colorMatrixFilter:
            return [
                .heading("COLOR MATRIX"),
                .choice("basis", "Base matrix", ["Identity", "Luminance grayscale", "Sepia", "Invert colors", "Swap red and blue", "Luminance to alpha"]),
                .slider("saturation", "Saturation", 0...3, 1), .slider("hue", "Hue rotation (degrees)", -180...180, 0),
                .slider("contrast", "Contrast", 0...3, 1), .slider("brightness", "Brightness offset", -1...1, 0),
                .slider("alphaScale", "Alpha multiplier (m44)", 0...2, 1), .slider("alphaConstant", "Alpha constant (m45)", -1...1, 0),
                .heading("SCENE"),
                .choice("subject", "Filtered subject", ["Orientation image", "Translucent artwork", "Group with transparent margin"]),
                .toggle("reference", "Show unfiltered reference", true),
            ]
        case .vibrantColorMatrixFilter:
            return [
                .heading("VIBRANT COLOR MATRIX FILTER"),
                .choice("basis", "Base matrix", ["Identity", "Luminance grayscale", "Sepia", "Invert colors", "Swap red and blue", "Luminance to alpha"], 1),
                .slider("saturation", "Saturation", 0...3, 1), .slider("hue", "Hue rotation (degrees)", -180...180, 0),
                .slider("contrast", "Contrast", 0...3, 1), .slider("brightness", "Brightness offset", -1...1, 0),
                .slider("alphaScale", "Alpha multiplier (m44)", 0...2, 1), .slider("alphaConstant", "Alpha constant (m45)", -1...1, 0),
                .slider("clampLimit", "Clamp limit (0 disables)", 0...2, 0), .toggle("preserveHue", "Preserve hue when limiting"),
                .heading("SCENE"),
                .choice("mask", "Coverage", ["Artwork image", "Heart shape", "Orientation image", "None (whole backdrop panel)"]),
                .choice("backdrop", "Backdrop image", ["Grid", "Orientation quadrants", "Checkerboard", "Gradient", "Artwork"], 3),
            ]
        case .multiplyColorFilter:
            return [
                .heading("MULTIPLY COLOR FILTER"),
                .slider("red", "Color red", 0...1, 1), .slider("green", "Color green", 0...1, 0.7), .slider("blue", "Color blue", 0...1, 0.4),
                .slider("alpha", "Color alpha", 0...1, 1),
                .heading("SCENE"),
                .choice("subject", "Filtered subject", ["Orientation image", "Translucent artwork", "Group with transparent margin"]),
                .toggle("reference", "Show unfiltered reference", true),
            ]
        case .colorAddFilter:
            return [
                .heading("COLOR ADD FILTER"),
                .slider("red", "Color red", 0...1, 0.25), .slider("green", "Color green", 0...1, 0.5), .slider("blue", "Color blue", 0...1, 0),
                .slider("alpha", "Color alpha", 0...1, 1),
                .heading("SCENE"),
                .choice("subject", "Filtered subject", ["Orientation image", "Translucent artwork", "Group with transparent margin"]),
                .toggle("reference", "Show unfiltered reference", true),
            ]
        case .colorBrightnessFilter:
            return [
                .heading("COLOR BRIGHTNESS FILTER"), .slider("amount", "Amount", -1...2, 0.25),
                .heading("SCENE"),
                .choice("subject", "Filtered subject", ["Orientation image", "Translucent artwork", "Group with transparent margin"]),
                .toggle("reference", "Show unfiltered reference", true),
            ]
        case .alphaThresholdFilter:
            return [
                .heading("ALPHA THRESHOLD FILTER"), .slider("amount", "Amount", 0...1, 0.5),
                .slider("red", "Color red", 0...1, 0.95), .slider("green", "Color green", 0...1, 0.35), .slider("blue", "Color blue", 0...1, 0.15),
                .slider("alpha", "Color alpha", 0...1, 1),
                .heading("SCENE"),
                .choice("subject", "Filtered subject", ["Blurred artwork", "Blurred disc", "Translucent artwork", "Heart shape layer"]),
                .slider("blur", "Blur radius before the threshold (pt)", 0...30, 10), .toggle("reference", "Show unfiltered reference", true),
            ]
        case .alphaSmoothThresholdFilter:
            return [
                .heading("ALPHA SMOOTH THRESHOLD FILTER"), .slider("start", "Start", -0.5...1.5, 0.25), .slider("end", "End", -0.5...1.5, 0.75),
                .slider("amount", "Amount (gain)", 0...1, 0.5),
                .slider("red", "Color red", 0...1, 0.15), .slider("green", "Color green", 0...1, 0.55), .slider("blue", "Color blue", 0...1, 0.95),
                .slider("alpha", "Color alpha", 0...1, 1),
                .heading("SCENE"),
                .choice("subject", "Filtered subject", ["Blurred artwork", "Blurred disc", "Translucent artwork", "Heart shape layer"]),
                .slider("blur", "Blur radius before the filter (pt)", 0...30, 12), .toggle("reference", "Show unfiltered reference", true),
            ]
        case .glassFilter:
            return [
                .heading("SHAPE"), .choice("shape", "Silhouette", ["Rounded rectangle", "Circle", "Smooth union"]),
                .slider("size", "Shape size (pt)", 40...170, 110), .slider("smooth", "Union smoothness (pt)", 0...90, 30),
                .heading("INNER REFRACTION"), .slider("amount", "Amount (pt)", -200...200, -12), .slider("height", "Height (pt)", 0...200, 20),
                .heading("OUTER REFRACTION"), .slider("outerAmount", "Amount (pt)", -80...80, 0), .slider("outerHeight", "Height (pt)", 0...80, 0),
                .slider("outerStart", "Distance range start (pt)", -120...20, -1), .slider("outerEnd", "Distance range end (pt)", -120...20, 0),
                .slider("outerOpacity", "Opacity", 0...1, 0),
                .heading("LAYERED BLUR"), .slider("blurRadius", "Radius (pt)", 0...40, 0),
                .slider("blurDistance1", "Knot 1 distance (pt)", -80...20, -40), .slider("blurWidth1", "Knot 1 width factor", 0...1, 0),
                .slider("blurDistance2", "Knot 2 distance (pt)", -80...20, -20), .slider("blurWidth2", "Knot 2 width factor", 0...1, 0),
                .slider("blurDistance3", "Knot 3 distance (pt)", -80...20, -8), .slider("blurWidth3", "Knot 3 width factor", 0...1, 0),
                .slider("blurDistance4", "Knot 4 distance (pt)", -80...20, -2), .slider("blurWidth4", "Knot 4 width factor", 0...1, 0),
                .heading("FACE"), .slider("faceWhite", "Transfer white endpoint", 0...2, 1), .slider("faceBlack", "Transfer black endpoint", 0...1, 0),
                .slider("faceSaturation", "Transfer saturation", 0...2, 1),
                .choice("fillColor", "Fill color", ["White", "Black", "Blue", "Amber"]), .slider("fillAlpha", "Fill alpha", 0...1, 0),
                .slider("faceOpacity", "Opacity", 0...1, 1),
                .heading("BLEED"), .slider("bleedAmount", "Amount (pt)", -100...100, 0), .slider("bleedHeight", "Height (pt)", 0...100, 0),
                .slider("bleedRadius", "Blur radius (pt)", 0...80, 0), .slider("bleedOpacity", "Opacity", 0...1, 0),
                .slider("bleedStart", "Distance range start (pt)", -100...100, 1), .slider("bleedEnd", "Distance range end (pt)", -100...100, 0),
                .slider("bleedWhite", "Transfer white endpoint", 0...2, 1), .slider("bleedBlack", "Transfer black endpoint", 0...1, 0.9),
                .slider("bleedSaturation", "Transfer saturation", 0...2, 1.2), .toggle("bleedDarken", "Darken blend", true),
                .heading("DIRECTION AND OUTPUT"), .slider("ovalization", "Gradient ovalization", 0...1, 0.5),
                .choice("view", "Visualization", ["Refraction", "Offset magnitude", "Offset direction"]),
                .heading("SCENE"), .choice("input", "Filter input", ["Backdrop capture", "Layer raster"]),
                .choice("backdrop", "Backdrop image", ["Grid", "Orientation quadrants", "Checkerboard", "Gradient", "Artwork"]),
            ]
        case .glassForegroundFilter:
            return [
                .heading("DISPERSION"),
                .slider("aberrationAmount", "Amount (pt)", -24...24, 6),
                .slider("aberrationHeight", "Falloff height (pt)", 0...120, 0),
                .slider("aberrationOffset", "Inward offset (pt)", -20...150, 40),
                .slider("aberrationAngle", "Direction (degrees)", -180...180, -15),
                .heading("REFRACTION"),
                .slider("refractionAmount", "Amount (pt)", -40...40, 0),
                .slider("refractionHeight", "Falloff height (pt)", 0...120, 0),
                .slider("refractionOffset", "Inward offset (pt)", -20...150, 40),
                .slider("refractionAngle", "Direction (degrees)", -180...180, 0),
                .heading("EDGE COVERAGE"),
                .slider("edgeStart", "Start distance (pt)", -100...20, -24),
                .slider("edgeEnd", "End distance (pt)", -100...20, 0),
                .slider("edgeOpacityStart", "Start attenuation", 0...1, 1),
                .slider("edgeOpacityEnd", "End attenuation", 0...1, 0),
                .heading("SCENE"),
                .choice("backdrop", "Background", ["Grid", "Orientation", "Checker", "Gradient", "Artwork"], 2),
                .choice("input", "Input", ["Backdrop capture", "Layer raster"]),
                .choice("shape", "Silhouette", ["Rounded rectangle", "Circle", "Smooth union"]),
                .slider("size", "Shape size (pt)", 40...170, 140),
                .slider("smooth", "Union smoothness (pt)", 0...90, 30),
            ]
        case .shadowFilter:
            return [
                .heading("SHADOW FILTER"), .slider("radius", "Radius (standard deviation, pt)", 0...45, 12),
                .slider("dx", "Offset X (pt)", -60...60, 14), .slider("dy", "Offset Y (pt)", -60...60, 18), .slider("opacity", "Opacity", 0...1, 0.7),
                .slider("red", "Color red", 0...1, 0), .slider("green", "Color green", 0...1, 0), .slider("blue", "Color blue", 0...1, 0),
                .slider("alpha", "Color alpha", 0...1, 1),
                .heading("SCENE"),
                .choice("subject", "Filtered layer", ["Orientation image", "Translucent artwork", "Heart shape layer"]),
                .toggle("clip", "Clip to bounds"),
            ]
        case .displacementMapFilter, .sdfGlassDisplacementFilter:
            return [
                .choice("backdrop", "Background", ["Grid", "Orientation", "Checker", "Gradient", "Artwork"]),
                .choice("input", "Input", ["Backdrop capture", "Layer raster"]),
                .slider("amount", "Displacement (pt)", -60...60, -17.5),
                .slider("height", "Interior band (pt)", 0...100, 36),
                .slider("curvature", "Curvature", 0...1, 1),
                .slider("angle", "Direction (degrees)", -180...180, 0),
                .slider("maskOffset", "Mask inset (pt)", -20...40, 0),
                .choice("shape", "Silhouette", ["Rounded rectangle", "Circle", "Smooth union"]),
                .slider("smooth", "Union smoothness (pt)", 0...60, 24),
            ]
        case .sdfVisualizationFilter:
            return [.choice("shape", "Silhouette", ["Rounded rectangle", "Circle", "Smooth union"]),
                .slider("radius", "Element size (pt)", 10...130, 70), .slider("smooth", "Smoothness (pt)", 0...100, 30)]
        case .filters:
            return [
                .toggle("perChild", "Filter each child"),
                .choice("binding", "Source binding", ["Valid descendant", "No source", "Outside subtree", "Duplicate binding", "Clipped source"]),
                .slider("opacity", "Intermediate opacity", 0...1, 0.65), .slider("tint", "Tint green channel", 0...1, 0.5),
            ]
        case .extensions:
            return [
                .choice("demo", "Extension", ["Procedural content", "Metal source filter"]),
                .toggle("high", "High-precision color atlas"), .toggle("standalone", "Standalone mipmapped content"), .slider("size", "Display width", 16...360, 280),
                .slider("raster", "Source raster width", 32...512, 256),
                .action("notify", "Mutate content + notify"),
            ]
        case .output:
            return [
                .toggle("sampleable", "Shader-readable output", true), .slider("width", "Logical output width", 160...340, 260),
                .slider("height", "Logical output height", 160...360, 260), .toggle("glass", "Include backdrop glass", true), .action("render", "Request + flush frame"),
            ]
        case .invalidation:
            return [
                .action("geometry", "Change geometry (no upload)"), .action("content", "Mutate content + notify"), .action("filter", "Mutate shared filter + notify"),
                .action("batch", "Batch 12 property mutations"), .action("detach", "Detach / mutate / reattach"), .action("clear", "Clear / restore all content"),
                .action("fail", "Toggle content generation failure"), .action("filterFail", "Toggle filter failure"), .action("render", "Request + flush frame"),
            ]
        case .stress:
            return [
                .choice("count", "Layer count", ["100", "500", "2,000"]), .toggle("unique", "Unique content per layer"), .toggle("overlap", "Dense overlap"),
                .toggle("clip", "Clip groups", true), .toggle("filters", "Filtered groups"), .action("acquire", "Acquire two pooled textures"),
                .action("release", "Release / reacquire texture"), .action("end", "End pool frame"), .action("purge", "Purge example pool"),
            ]
        }
    }
    var presets: [LabPreset] {
        switch self {
        case .continuousCorners:
            return [
                .init("Uniform radius"),
                .init("Four different corners", ["independent": 1]),
                .init("Top corners only", ["independent": 1, "tl": 64, "tr": 64, "bl": 0, "br": 0]),
                .init("Square corners", ["radius": 0]),
                .init("Clamped radii", ["independent": 1, "tl": 110, "tr": 120, "bl": 130, "br": 140]),
                .init("Distance and normals", ["mode": 1, "independent": 1]),
            ]
        case .composition: return [.init("Group opacity"), .init("Fractional clip", ["clip": 1, "scroll": 40, "fraction": 0.75]), .init("Per-child fade", ["individual": 1])]
        case .images:
            return [
                .init("Orientation / aspect fit"), .init("Heavy minification", ["pattern": 0, "size": 0.08, "gravity": 5]),
                .init("Heavy minification, trilinear", ["pattern": 0, "size": 0.08, "gravity": 5, "filter": 2]),
                .init("Transparent aspect fill", ["pattern": 2, "gravity": 7]),
            ]
        case .transforms:
            return [
                .init("Perspective / parent shadow"), .init("Reflected plane", ["sx": -1, "rx": 0, "ry": 0]), .init("Root canvas", ["root": 1]),
                .init("Near-plane crossing", ["ry": 80, "perspective": -0.01]), .init("Flattened nested rotations", ["nested": 1, "rz": 40]),
                .init("Shadow follows 3D", ["parentShadow": 0]),
            ]
        case .primitives:
            return [.init("Circle"), .init("Rectangle", ["shape": 1]), .init("Independent corners", ["shape": 2])]
        case .sdfComposition:
            return [.init("Smooth union"), .init("Hard union", ["smooth": 0]), .init("Subtraction", ["blend": 1]), .init("Single element", ["empty": 1])]
        case .references:
            return [.init("Replay, live and frozen")]
        case .glass:
            return [.init("Backdrop glass"),  .init("Secondary ray", ["amount": 0, "outerAmount": 24, "outerOpacity": 1]), .init("Color bleed", ["bleedOpacity": 1, "bleedAmount": 40, "bleedRadius": 10, "faceBlack": 0.4, "bleedBlack": 0]), .init("Interior blur", ["glassBlurRadius": 6, "glassBlurProfile": 2]), .init("Rim blur", ["glassBlurRadius": 6, "glassBlurProfile": 3]), .init("Own-raster glass", ["ordinary": 1]), .init("Zero refraction", ["amount": 0]), .init("Narrow refraction band", ["height": 12, "amount": 20])]
        case .backdrop:
            return [
                .init("Capture ordering"), .init("Nested filtered groups", ["nested": 1]), .init("Target edge", ["edge": -150, "margin": 70]),
                .init("Unsupported transform", ["placement": 1]), .init("Unfiltered no-op", ["unfiltered": 1, "foreground": 0]),
            ]
        case .shadows:
            return [
                .init("Alpha shadow"),  .init("Hard shadow", ["radius": 0]), .init("Large soft shadow", ["radius": 40]),
                .init("Clipped shadow", ["clip": 1]),
            ]
        case .blur:
            return [
                .init("Backdrop blur"), .init("Own-raster blur", ["ordinary": 1, "foreground": 0]), .init("Target edge", ["edge": -150]),
                .init("Clipped raster", ["ordinary": 1, "foreground": 0, "clip": 1]), .init("Zero radius", ["radius": 0]),
            ]
        case .paths:
            return [
                .init("Filled star with stroke"), .init("Even-odd glyph", ["shape": 1, "fillRule": 1, "width": 0]),
                .init("Translucent wide stroke", ["shape": 2, "width": 28, "strokeAlpha": 0.5, "join": 2, "cap": 2]),
                .init("Circle R = 10, half-width 20", ["shape": 3, "fill": 0, "width": 40]),
                .init("Miter limit bevels", ["shape": 0, "join": 0, "miterLimit": 1.5, "width": 16]),
                .init("Cusp join", ["shape": 4, "fill": 0, "width": 24, "strokeAlpha": 1]),
                .init("Distance field", ["display": 1]), .init("Glass", ["display": 2, "width": 0]), .init("Shadow", ["display": 3, "width": 0]),
            ]
        case .blurFilter:
            return [
                .init("Backdrop blur"), .init("Layer raster halo", ["input": 1, "foreground": 0]), .init("Wide blur", ["radius": 32]),
                .init("Clipped raster", ["input": 1, "foreground": 0, "clip": 1]), .init("Zero radius", ["radius": 0]),
            ]
        case .variableBlurFilter:
            return [
                .init("Backdrop gradient"), .init("Bottom edge band", ["gradientStart": 0.6, "gradientEnd": 0.95]),
                .init("Bottom edge band, wide", ["gradientStart": 0.4, "gradientEnd": 0.95, "radius": 26]),
                .init("Top edge band", ["gradientStart": 0.4, "gradientEnd": 0.05]), .init("Radial gradient", ["mask": 2]),
                .init("Heart shape", ["mask": 3, "radius": 12]), .init("Layer raster, edges normalized", ["input": 1, "normalizeEdges": 1, "foreground": 0]),
                .init("Layer raster faded to the heart", ["input": 1, "fade": 1, "mask": 3, "foreground": 0]),
                .init("Faded edge band on a raster", ["input": 1, "fade": 1, "gradientStart": 0.55, "gradientEnd": 0.9, "foreground": 0]),
                .init("Full strength, wide", ["mask": 4, "radius": 32]), .init("Zero radius", ["radius": 0]),
            ]
        case .colorMatrixFilter:
            return [
                .init("Identity"), .init("Grayscale", ["basis": 1]), .init("Sepia", ["basis": 2]), .init("Inverted", ["basis": 3]),
                .init("Hue rotated 120°", ["hue": 120]), .init("Vivid", ["saturation": 1.8, "contrast": 1.4]),
                .init("Half alpha", ["alphaScale": 0.5, "subject": 1]), .init("Constant alpha tint", ["alphaConstant": 0.5, "subject": 2]),
                .init("Luminance to alpha", ["basis": 5]),
            ]
        case .vibrantColorMatrixFilter:
            return [
                .init("Grayscale through the artwork"), .init("Inverted backdrop", ["basis": 3]), .init("Vivid", ["basis": 0, "saturation": 1.8, "contrast": 1.4, "clampLimit": 1]),
                .init("Hue rotated 120°", ["basis": 0, "hue": 120]), .init("Limited with hue preserved", ["basis": 0, "contrast": 2, "clampLimit": 1, "preserveHue": 1]),
                .init("Heart mask", ["mask": 1, "basis": 3]), .init("Whole panel", ["mask": 3]), .init("Half alpha", ["basis": 0, "alphaScale": 0.5, "mask": 2]),
            ]
        case .multiplyColorFilter:
            return [
                .init("Warm multiply"), .init("Half alpha", ["red": 1, "green": 1, "blue": 1, "alpha": 0.5]), .init("Silhouette", ["red": 0, "green": 0, "blue": 0]),
                .init("Opaque white (pass-through)", ["green": 1, "blue": 1]), .init("Translucent artwork", ["subject": 1]), .init("Group with margin", ["subject": 2]),
            ]
        case .colorAddFilter:
            return [
                .init("Warm tint"), .init("Half-transparent red", ["red": 0.5, "green": 0, "blue": 0, "alpha": 0.5]),
                .init("Add white", ["red": 1, "green": 1, "blue": 1]), .init("Transparent color (pass-through)", ["alpha": 0]),
                .init("Translucent artwork", ["subject": 1]), .init("Group with margin", ["subject": 2]),
            ]
        case .colorBrightnessFilter:
            return [
                .init("Brighten"), .init("Darken", ["amount": -0.25]), .init("Unit amount", ["amount": 1]), .init("Zero (pass-through)", ["amount": 0]),
                .init("Saturate", ["amount": 2]), .init("Translucent artwork", ["subject": 1]),
            ]
        case .alphaThresholdFilter:
            return [
                .init("Threshold a blurred image"), .init("Erode", ["amount": 0.8]), .init("Dilate", ["amount": 0.2]), .init("Hard edge, no blur", ["blur": 0]),
                .init("Blurred disc", ["subject": 1]), .init("Translucent artwork", ["subject": 2, "blur": 0, "amount": 0.8]),
                .init("Heart shape", ["subject": 3, "blur": 6]), .init("Translucent color", ["alpha": 0.5]),
            ]
        case .alphaSmoothThresholdFilter:
            return [
                .init("Linear ramp"), .init("Hard step at the middle", ["amount": 0]), .init("Steep", ["amount": 0.1]), .init("Plateau", ["amount": 1]),
                .init("Reversed range", ["start": 0.75, "end": 0.25]), .init("Narrow range", ["start": 0.45, "end": 0.55]),
                .init("Blurred disc", ["subject": 1]), .init("Translucent artwork", ["subject": 2, "blur": 0, "start": 0.7, "end": 0.95]),
                .init("Heart shape", ["subject": 3, "blur": 8]),
            ]
        case .glassFilter:
            return [
                .init("Backdrop panel"), .init("Layer raster", ["input": 1]), .init("Deep bevel", ["amount": -40, "height": 60]),
                .init("Secondary ray", ["amount": 0, "outerAmount": 24, "outerHeight": 20, "outerStart": -80, "outerOpacity": 1]),
                .init("Frosted interior", ["blurRadius": 6, "blurWidth1": 1, "blurWidth2": 0.75, "blurWidth3": 0.35]),
                .init("Rim blur", ["blurRadius": 6, "blurWidth3": 0.8, "blurWidth4": 1]),
                .init("Tinted face", ["fillAlpha": 0.35, "faceSaturation": 1.3]),
                .init("Color bleed", ["bleedOpacity": 1, "bleedAmount": 40, "bleedHeight": 40, "bleedRadius": 10, "bleedBlack": 0, "faceBlack": 0.4]),
                .init("Circle with analytic normal", ["shape": 1, "ovalization": 0]),
                .init("Offset direction", ["view": 2]),
            ]
        case .glassForegroundFilter:
            return [
                .init("Edge dispersion"),
                .init("No dispersion", ["aberrationAmount": 0]),
                .init("Refraction only", ["aberrationAmount": 0, "refractionAmount": -14]),
                .init("Refraction and dispersion", ["refractionAmount": -14]),
                .init("Reversed spectrum", ["aberrationAmount": -6]),
                .init("Gradual falloff", ["aberrationHeight": 40, "aberrationOffset": 0]),
                .init("Full silhouette", ["edgeOpacityStart": 0, "aberrationOffset": 150]),
                .init("Layer raster mask", ["input": 1]),
                .init("Smooth union", ["shape": 2]),

            ]
        case .shadowFilter:
            return [
                .init("Soft drop shadow"), .init("Filter defaults", ["radius": 3, "dx": 0, "dy": 0, "opacity": 1]), .init("Hard shadow", ["radius": 0]),
                .init("Colored glow", ["dx": 0, "dy": 0, "radius": 24, "blue": 1, "opacity": 1]),

                .init("Clipped to bounds", ["clip": 1]), .init("Heart shape layer", ["subject": 2]),
            ]
        case .displacementMapFilter, .sdfGlassDisplacementFilter:
            return [
                .init("Lifted content"), .init("Own content", ["input": 1]),
                .init("Flat bevel", ["curvature": 0]), .init("Rotated vectors", ["angle": 90]),
                .init("Inset mask", ["maskOffset": 12]), .init("Reversed displacement", ["amount": 17.5]),
                .init("Mask only", ["amount": 0]), .init("Smooth union", ["shape": 2]),
            ]
        case .sdfVisualizationFilter:
            return [.init("Rounded rectangle"), .init("Circle", ["shape": 1]), .init("Smooth union", ["shape": 2])]
        case .filters:
            return [.init("Valid source chain"), .init("Invalid source", ["binding": 2]), .init("Duplicate source", ["binding": 3])]
        case .extensions:
            return [.init("Procedural atlas"), .init("Standalone minification", ["standalone": 1, "size": 32]), .init("Source-consuming Metal", ["demo": 1])]
        case .output: return [.init("Compare output paths"), .init("Backdrop fallback", ["sampleable": 0]), .init("Odd dimensions", ["width": 257.5, "height": 239.25])]
        case .invalidation: return [.init("Live mutation counters")]
        case .stress:
            return [
                .init("100 shared layers"), .init("500 unique layers", ["count": 1, "unique": 1]), .init("2,000 overlapping layers", ["count": 2, "overlap": 1]),
                .init("Filtered groups", ["count": 1, "filters": 1]),
            ]
        }
    }
}

@MainActor protocol ExamplePage: AnyObject {
    var id: PageID { get }
    var root: IPR.Layer { get }
    func createScene()
    func makeInspector() -> NSView
    func resize(_ size: CGSize)
    func reset()
    func activate()
    func teardown()
}

@MainActor final class LabPage: ExamplePage {
    let id: PageID
    let root = IPR.Layer()
    let interaction = SceneInteraction()
    var values: [String: Double] = [:]
    var topLayers: [IPR.Layer] = []
    var refs: [String: IPR.Layer] = [:]
    var contents: [ProceduralContent] = []
    var filters: [TintFilter] = []
    var actions: [String: () -> Void] = [:]
    var animation: ((Double) -> Void)?
    var changed: (() -> Void)?
    var flush: (() -> Void)?
    var readout: (() -> String)?
    var configureOutput: (() -> Void)?
    var size = CGSize(width: 640, height: 500)
    var time: Double = 0
    private(set) var active = false
    var renderScale: CGFloat = 1
    var pool: TexturePool?
    var pooled: [any MTLTexture] = []
    var poolMessage = "Pool has not been exercised."

    init(_ id: PageID) {
        self.id = id
        root.name = id.rawValue
        reset()
    }
    func value(_ key: String) -> Double { values[key] ?? 0 }
    func flag(_ key: String) -> Bool { value(key) != 0 }
    func index(_ key: String) -> Int { Int(value(key)) }
    func add(_ layer: IPR.Layer) {
        if layer.name == nil { layer.name = "\(id.rawValue).\(topLayers.count)" }
        root.addSublayer(layer)
        topLayers.append(layer)
    }
    func activate() {
        active = true
    }
    func teardown() {
        active = false
        animation = nil
        actions = [:]
        readout = nil
        flush = nil
        configureOutput = nil
        changed = nil
        clearScene()
        pool?.purge()
        pool = nil
        pooled = []
    }
    func clearScene(preservingDragOffsets: Bool = false) {
        interaction.clear(preservingOffsets: preservingDragOffsets)
        root.transform = CATransform3DIdentity
        root.anchorPoint = CGPoint(x: 0.5, y: 0.5)
        root.filters = nil
        root.content = nil
        topLayers.forEach { $0.removeFromSuperlayer() }
        topLayers = []
        refs = [:]
        contents = []
        filters = []
        animation = nil
        actions = [:]
        readout = nil
    }
    func reset() { applyPreset(0) }
    func applyPreset(_ index: Int) {
        values = Dictionary(uniqueKeysWithValues: id.controls.map { ($0.key, $0.initial) })
        values.merge(id.presets[index].values) { _, new in new }
        time = 0
        createScene()
        changed?()
    }
    func set(_ key: String, _ value: Double) {
        values[key] = value
        createScene(preservingDragOffsets: true)
        changed?()
    }
    func perform(_ key: String) {
        actions[key]?()
        changed?()
    }
    func step(_ delta: Double = 1.0 / 60.0) {
        guard active else { return }
        time += delta
        interaction.animate { animation?(time) }
        changed?()
    }
    func resize(_ size: CGSize) {
        guard size.width > 0, size.height > 0, self.size != size else { return }
        self.size = size
        root.bounds.size = size
        if id == .continuousCorners { createScene(preservingDragOffsets: true) }
    }
    func createScene() { createScene(preservingDragOffsets: false) }
    func createScene(preservingDragOffsets: Bool) {
        clearScene(preservingDragOffsets: preservingDragOffsets)
        root.bounds = CGRect(origin: .zero, size: size)
        switch id {
        case .references: buildReferences()
        case .composition: buildComposition()
        case .images: buildImages()
        case .transforms: buildTransforms()
        case .continuousCorners: buildContinuousCorners()
        case .primitives: buildPrimitives()
        case .sdfComposition: buildSDFComposition()
        case .glass: buildGlass()
        case .backdrop: buildBackdrop()
        case .shadows: buildShadows()
        case .blur: buildBlur()
        case .paths: buildPaths()
        case .blurFilter: buildBlurFilterShowcase()
        case .variableBlurFilter: buildVariableBlurFilterShowcase()
        case .colorMatrixFilter: buildColorMatrixFilterShowcase()
        case .vibrantColorMatrixFilter: buildVibrantColorMatrixFilterShowcase()
        case .colorAddFilter: buildColorAddFilterShowcase()
        case .multiplyColorFilter: buildMultiplyColorFilterShowcase()
        case .colorBrightnessFilter: buildColorBrightnessFilterShowcase()
        case .alphaThresholdFilter: buildAlphaThresholdFilterShowcase()
        case .alphaSmoothThresholdFilter: buildAlphaThresholdFilterShowcase()
        case .glassFilter: buildGlassFilterShowcase()
        case .glassForegroundFilter: buildGlassForegroundShowcase()
        case .shadowFilter: buildShadowFilterShowcase()
        case .displacementMapFilter, .sdfGlassDisplacementFilter: buildDisplacementShowcase()
        case .sdfVisualizationFilter: buildSDFVisualizationFilterShowcase()
        case .filters: buildFilters()
        case .extensions: buildExtensions()
        case .output: buildOutput()
        case .invalidation: buildInvalidation()
        case .stress: buildStress()
        }
        for filter in filters {
            filter.didApply = { [weak self] in DispatchQueue.main.async { self?.changed?() } }
        }
        interaction.restoreOffsets()
        configureOutput?()
    }
    var diagnosticText: String {
        var lines: [String] = []
        if !interaction.selection.isEmpty { lines.append("Selected: " + interaction.selection) }
        if !contents.isEmpty {
            lines.append("Content generations: \(contents.reduce(0) { $0 + $1.generationCount })\nStandalone generations: \(contents.reduce(0) { $0 + $1.standaloneCount })")
        }
        if !filters.isEmpty {
            lines.append("Filter applications: \(filters.reduce(0) { $0 + $1.applicationCount })\nBound source received: \(filters.contains { $0.lastSourcePresent })")
        }
        if let readout { lines.append(readout()) }
        return lines.joined(separator: "\n\n")
    }
}
