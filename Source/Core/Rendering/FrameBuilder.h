//
//  Created by ktiays on 2026/11/8.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Diagnostics/Diagnostics.h"
#include "Rendering/BackdropCapture.h"
#include "Rendering/BlurPassSequence.h"
#include "Rendering/ContentAtlases.h"
#include "Rendering/CornerMask/CornerMaskDraw.h"
#include "Rendering/EncodedContentDraw.h"
#include "Rendering/FilterBindings.h"
#include "Rendering/FilterChain.h"
#include "Rendering/FilterInputs.h"
#include "Rendering/FrameDescription.h"
#include "Rendering/GaussianBlurRender.h"
#include "Rendering/RasterCache.h"
#include "Rendering/RasterGeometry.h"
#include "Rendering/RenderContent.h"
#include "Rendering/RenderContext.h"
#include "Rendering/SDFState.h"
#include "Rendering/SceneSnapshot.h"
#include "Rendering/GlassDraw.h"
#include "Rendering/GradientDraw.h"
#include "Rendering/MeshDraw.h"
#include "Rendering/PointwiseFilterRender.h"
#include "Rendering/SDFDraw.h"
#include "Rendering/VariableBlurRender.h"
#include "Scene/GlassBackgroundFilter.h"
#include "Scene/GlassForegroundFilter.h"
#include "Scene/ImageContent.h"
#include "Scene/LuminanceCurveMapFilter.h"
#include "Scene/VibrantColorMatrixFilter.h"
#include "Rendering/Shadow/ShadowCache.h"
#include "Rendering/Shadow/ShadowDraw.h"
#include "Scene/LayerOutput.h"
#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace ipr::rendering {

// Frame-construction policy. `FrameBuilder` holds the decisions that
// read the frame's scene and the policy state they keep across frames; the free functions below
// need neither. A backend owns one builder per renderer, calls it where it decides what to draw, and
// executes what the builder returns. Where a decision needs work only the backend can do, the
// builder takes that work as a narrow function argument (`OutputCopier`).

// MARK: - Bounds conversions

/// The bounds a rect stands for: `Empty` for the null rect, `Unbounded` for the infinite rect,
/// otherwise the finite rect.
inline ProjectionBounds projectionBoundsForRect(const Rect &rect) {
    if (isNullRect(rect)) {
        return {};
    }
    if (isInfiniteRect(rect)) {
        return {ProjectionBoundsKind::Unbounded, {}};
    }
    return {ProjectionBoundsKind::Finite, rect};
}

/// The rect that stands for `bounds`: the null rect, the infinite rect, or the rect.
inline Rect rectForProjectionBounds(const ProjectionBounds &bounds) {
    switch (bounds.kind) {
        case ProjectionBoundsKind::Empty:
            return nullRect();
        case ProjectionBoundsKind::Unbounded:
            return infiniteRect();
        case ProjectionBoundsKind::Finite:
            return bounds.rect;
    }
    return nullRect();
}

/// A crop rect as `cropRenderContent` takes it: none for the infinite rect, which crops nothing.
inline std::optional<Rect> cropBounds(const Rect &rect) {
    return isInfiniteRect(rect) ? std::nullopt : std::optional<Rect>(rect);
}

// MARK: - Layer diagnostics

/// Conditions reported once per layer while it stays in the tree (`FrameBuilder::reportOnceForLayer`).
enum LayerDiagnostic : unsigned {
    LayerDiagnosticMissingSource = 1u << 1,
    LayerDiagnosticBackdropTransformed = 1u << 4,
    LayerDiagnosticBackdropNoTarget = 1u << 6,
    LayerDiagnosticBackdropOutputGrowth = 1u << 7,
    LayerDiagnosticUnsupportedField = 1u << 8,
    LayerDiagnosticUnsupportedProjection = 1u << 9,
    LayerDiagnosticProjectionInput = 1u << 10,
    LayerDiagnosticFilterInput = 1u << 11,
    LayerDiagnosticUnbuiltVibrantFilter = 1u << 12,
    LayerDiagnosticMaskTooLarge = 1u << 13,
    LayerDiagnosticUnbuiltMask = 1u << 14,
    LayerDiagnosticUnbuiltInverseMesh = 1u << 15,
};

// MARK: - Filter chains

/// A source's frame, in the target its entry is drawn into (`source`'s), placed in `consumer`'s
/// target: by the difference of the targets' origins in the drawable while both are translations;
/// through both targets' mappings when a raster laid out in a layer's space under a scale is
/// involved, so the source reaches the consumer as a scaled sub-rectangle its passes resample.
Rect sourceFrameInTarget(Rect frame, const RenderContext &source, const RenderContext &consumer);

/// A chain value: the whole valid region of `surface` placed at the origin of `context`'s target.
/// `pooled` says whether the surface returns to the pool once replaced (every surface but the
/// backend's shared transparent placeholder).
std::shared_ptr<RenderContent> chainContentForLayer(
    const std::shared_ptr<Layer> &layer,
    const SurfaceRef &surface,
    ContentEncoding encoding,
    const RenderContext &context,
    bool pooled
);

struct BlurDraw {
    BlurPassSequence sequence;
    /// The surface the sequence reads, whose texel (0, 0) lies at `sourceBounds`' origin (the bounds the
    /// sequence was built with).
    SurfaceRef source;
    PixelBounds sourceBounds;
    /// The destination: a new surface of this rectangle's size whose texel (0, 0) lies at its origin; when the
    /// last pass writes it at a reduced scale (`BlurOutcome::destinationWritten` with a final scale), at the
    /// origin of that pass's scaled `destinationBounds`.
    PixelBounds destinationBounds;
    PixelFormat destinationFormat = PixelFormat::Invalid;
    /// The format of the sequence's levels.
    PixelFormat levelFormat = PixelFormat::Invalid;
    /// The chain relinquishes a private source with transparent allocation padding after this draw.
    /// The backend may use it for a matching blur level after its last source read.
    bool mayReuseSource = false;
    /// The draw state's colour, premultiplied, which the upsample's texture functions 3, 11, 12 and 14 read.
    std::array<float, 4> color{1, 1, 1, 1};
};

/// The execution a filter chain needs from the backend, in one execution context: a filter's passes
/// (`FilterPass::apply`, the execution boundary of every effect not yet ported into Core), a color
/// matrix node's draw, pool releases, and the capabilities the chain's choices read.
class FilterChainBackend {
public:
    virtual ~FilterChainBackend() = default;
    /// The Core state of the context the chain runs in.
    virtual const RenderContext &context() const = 0;
    /// Runs `filter` over `inputs`; none when it cannot (a missing implementation or resource).
    virtual std::optional<FilterOutput> applyFilter(const std::shared_ptr<Filter> &filter, const FilterInputs &inputs) = 0;
    /// Draws a color matrix node over `input` into a surface of its own, or in place on `input`'s
    /// surface (`inPlace`); none when it cannot be drawn.
    virtual std::optional<FilterOutput> drawColorMatrix(const FilterChainNode &node, const RenderContent &input, bool inPlace) = 0;
    /// Returns a pooled surface the chain replaced.
    virtual void releaseSurface(const SurfaceRef &surface) = 0;
    /// The precision of the frame's destination, from which Core picks its offscreen surfaces' formats
    /// (`intermediatePixelFormat`, `blurLevelPixelFormat`).
    virtual DestinationPrecision destinationPrecision() const = 0;

    // MARK: Blur (execution of Core's pass sequences)

    /// The blur forms and limits the backend executes (`createBlurPassSequence`'s capabilities). A
    /// backend without image blocks reports the render form, the general pipeline.
    virtual BlurCapabilities blurCapabilities() const = 0;
    /// Copies the input region to a pooled surface, with transparent padding around it.
    /// Its first texel maps to the origin of bounds in target pixels.
    virtual SurfaceRef prepareBlurSource(const RenderContent &input, const PixelBounds &bounds) = 0;
    /// Executes `blur` into a new pooled surface of its destination's size and format, transparent where
    /// nothing is drawn; null when a resource is missing or a pass is not executable.
    virtual SurfaceRef drawBlur(const BlurDraw &blur) = 0;
    /// Executes a variable blur (`VariableBlurDraw`): its chain of the input, then its draw, into a new pooled
    /// surface of the context's drawable size; a transparent one for `draw.transparent`. Null when a resource
    /// is missing or a pass is not executable.
    virtual SurfaceRef drawVariableBlur(const VariableBlurDraw &draw) = 0;

    /// Executes a pointwise filter's draw (`PointwiseFilterDraw`) into a new pooled surface of the context's
    /// drawable size. Null when a resource is missing.
    virtual SurfaceRef drawPointwiseFilter(const PointwiseFilterDraw &draw) = 0;

    /// Whether a backdrop curve and its following matrix can share a pass at the current intermediate
    /// precision.
    virtual bool supportsLuminanceCurveColorMatrix() const {
        return false;
    }
    /// A sampled 2D BGRA8 surface holding `source`'s pixels for a pointwise filter's colour map; null when
    /// `source` cannot be sampled or allocated.
    virtual SurfaceRef colorMapSurface(const std::shared_ptr<const ImageSource> &) { return nullptr; }

    // MARK: Glass (execution of Core's draws)

    /// The chain of the backdrop buffer whose output is `surface`, when the list this chain runs in reads one;
    /// null otherwise.
    virtual const BackdropChain *backdropChainFor(const SurfaceRef &surface) const = 0;
    /// Executes a glass background (`GlassBackgroundFilterDraw`): the chain it builds of its input, if any, then
    /// its draw, into a new pooled surface of the context's drawable size. Null when a resource is missing or
    /// the pass cannot begin.
    virtual SurfaceRef drawGlassBackground(const GlassBackgroundFilterDraw &draw) = 0;
    /// Executes a glass foreground (`GlassForegroundFilterDraw`) into a new pooled surface of the context's
    /// drawable size. Null when a resource is missing or the pass cannot begin.
    virtual SurfaceRef drawGlassForeground(const GlassForegroundFilterDraw &draw) = 0;

    /// Whether `surface` is the backend's shared transparent placeholder, which is never pooled.
    virtual bool isPlaceholderSurface(const SurfaceRef &surface) const = 0;
    /// Whether a stage can read its destination pixel in its own pass (programmable blending), which
    /// an in-place color matrix needs; otherwise it takes a surface of its own.
    virtual bool supportsProgrammableBlending() const = 0;
};

// MARK: - Offscreen surfaces

/// Whether a group composites sublayers over its capture (a raster is then allocated).
bool groupDrawsChildren(const DeferredGroup &group);

/// A copy of a draw list's entry moved by (dx, dy) points: its frame and, for a deferred group,
/// what it holds in the list's space: its raster and clip rects and, for a corner mask or a
/// backdrop group's container, whose entries are drawn in the list's space, those entries and the
/// mask's clip and regions.
std::shared_ptr<RenderContent> offsetEntry(const std::shared_ptr<RenderContent> &entry, double dx, double dy);

/// A rect of points in pixels at `scale`.
inline Rect rasterRectInPixels(const Rect &rect, double scale) {
    return {rect.origin.x * scale, rect.origin.y * scale, rect.size.width * scale, rect.size.height * scale};
}

RasterRect alignedToEvenPixels(RasterRect raster);

std::shared_ptr<RenderContent> entryCompositing(
    const std::shared_ptr<RenderContent> &result,
    const std::shared_ptr<Layer> &layer,
    const std::optional<Rect> &rasterRect,
    const std::optional<Rect> &clip,
    double opacity,
    std::array<float, 3> tint,
    const ContextMapping &rasterMapping,
    const std::optional<Rect> &drawnExtent
);

/// Where an inverted image shadow is drawn, in `context`'s points: its domain is infinite, so what the target
/// shows (`RenderContext::visibleBounds`) within `clip`, the layer's output clip; none for a layer without an
/// inverted image shadow or when nothing bounds it.
std::optional<Rect> invertedImageShadowDomain(const Layer &layer, const RenderContext &context, const std::optional<Rect> &clip);

void appendImageShadowEntries(
    const Layer &layer,
    const std::shared_ptr<RenderContent> &entry,
    const std::shared_ptr<RenderContent> &shadow,
    std::vector<std::shared_ptr<RenderContent>> &entries
);

/// The clip an offscreen layer's output is cropped to: the enclosing clip, and its bounds when it
/// clips; none when nothing clips it.
std::optional<Rect> outputClipForLayer(const Layer &layer, const RenderContext &context);

// MARK: - Layer outputs

/// The source layer's bounds as whole texels of `result`, when they land on its texel edges: an
/// output then publishes exactly the layer's pixels at the layer's size, instead of the raster
/// rounded outward around them, which a consumer would stretch into the layer's size (a source at
/// 2.333… points, whose left edge at 3x computes to 6.999… pixels, rounded to a raster one pixel
/// wider than the layer). The edges are the layer's bounds through the context's mapping, times the
/// render scale, less the result frame's edge, plus its atlas edge: a few additions and
/// multiplications of doubles, each rounding by at most half an ulp of its largest operand. Values
/// within 64 ulps of the largest operand's magnitude of an integer are that integer: the error of up
/// to 32 such roundings (the mapping's offset accumulates two per enclosing raster), which a
/// placement off the pixel grid by any representable fraction of a pixel exceeds. Under a raster
/// stretched by a mapping (texels not one per target pixel) there is nothing to align: none.
std::optional<Rect> outputLayerPixels(const Layer &layer, const RenderContent &result, const RenderContext &context);

/// Where `result`, a source layer's raster, lies relative to the layer's bounds, as fractions of
/// them: a consumer gives the bounds its frame and the
/// published pixels take their part of it, so they land where the source drew them. A raster
/// smaller than the bounds (its drawn extent) leaves the rest transparent; one larger (rounded out
/// to the pixel grid, a shadow, sublayers beyond the bounds) extends past the frame by what it holds
/// there. A layer output is never stretched into the bounds. None when the result is exactly the
/// bounds or either has no area.
std::optional<Rect> outputPlacement(const Layer &layer, const RenderContent &result, const RenderContext &context);

/// One output's pixels to publish: the backend copies them into a surface of the result's format
/// and returns it, or null when it cannot (the output then keeps what it had).
struct OutputCopy {
    /// The source layer, for attribution.
    const Layer *layer = nullptr;
    /// The result whose pixels are published.
    std::shared_ptr<RenderContent> result;
    /// The texels to copy when they are exactly the source layer's (`outputLayerPixels`); otherwise
    /// the result's whole region.
    std::optional<Rect> layerPixels;
    /// What the output published before; the backend copies into it again when its size and format
    /// fit.
    SurfaceRef previous;
};

using OutputCopier = std::function<SurfaceRef(const OutputCopy &)>;

/// A layer output's published result.
struct PublishedOutput {
    std::shared_ptr<RenderContent> result;
    uint64_t revision = UINT64_MAX;
    uint64_t frame = 0;
    /// Where the published pixels lie within the source layer's bounds, as fractions of them, when
    /// the source drew less than its bounds; none when they span the bounds.
    std::optional<Rect> placement;
};

// MARK: - Traversal

/// A layer's Gaussian blur of `input` in `backend` (`gaussianBlurRender`): its
/// source prepared by the backend (`prepareBlurSource`), the pass sequence built in Core and executed by
/// `drawBlur`. The input itself when the blur is the identity; none on failure, which `diagnostics`
/// reports once per condition. Implemented in Rendering/GaussianBlurRender.cpp.
std::optional<FilterOutput> drawGaussianBlur(
    const BlurFilter &filter,
    const Layer *layer,
    const RenderContent &input,
    FilterChainBackend &backend,
    DiagnosticGate &diagnostics
);

/// Which pointwise filter `filter` is, when it is one of the built-in models Core draws as a
/// `PointwiseFilterDraw`. Implemented in Rendering/PointwiseFilterRender.cpp.
std::optional<PointwiseFilterKind> pointwiseFilterKind(const Filter &filter);

/// A built-in pointwise filter over `inputs` in `backend` (the alpha thresholds, the opacity pair, the vibrant
/// colour matrix, the displacement map): its values, input and mask or map regions, executed by
/// `drawPointwiseFilter`. The input itself where the filter passes it through; none when it is not a
/// pointwise filter, draws nothing or fails, which `diagnostics` reports once per condition.
std::optional<FilterOutput> drawPointwiseFilter(
    const Filter &filter,
    const FilterInputs &inputs,
    FilterChainBackend &backend,
    DiagnosticGate &diagnostics,
    const FilterChainNode *followingMatrix = nullptr
);

/// The vibrant colour matrix's draw composited in place over the destination (`compositeVibrantColorMatrix`):
/// none when the filter leaves SDR input unchanged, when its mask is missing or is the destination itself, or
/// on failure.
std::optional<PointwiseFilterDraw> vibrantColorMatrixCompositeDraw(
    const VibrantColorMatrixFilter &filter,
    const FilterInputs &inputs,
    const RenderContext &context,
    DiagnosticGate &diagnostics
);

/// Builds a luminance-curve-map pointwise filter draw (with an optional following colour matrix
/// folded into the same pass) over `input` in `context`; none when the curve amount is zero or
/// `input` covers no pixel.
std::optional<PointwiseFilterDraw> luminanceCurveMapDraw(
    const LuminanceCurveMapFilter &filter,
    const std::shared_ptr<RenderContent> &input,
    const RenderContext &context,
    const FilterChainNode *followingMatrix = nullptr
);

/// A layer's glass background over `inputs` in `backend`: the source it reads
/// (the backdrop group's chain, a chain of the input laid out in Core, or the input), the uniforms and the quad,
/// executed by `drawGlassBackground`. None when nothing is drawn or on failure, which `diagnostics` reports once
/// per condition. Implemented in Rendering/GlassDraw.cpp.
std::optional<FilterOutput> drawGlassBackground(
    const GlassBackgroundFilter &filter,
    const FilterInputs &inputs,
    FilterChainBackend &backend,
    DiagnosticGate &diagnostics
);

/// A layer's glass foreground over `inputs` in `backend`, executed by
/// `drawGlassForeground`. Implemented in Rendering/GlassDraw.cpp.
std::optional<FilterOutput> drawGlassForeground(
    const GlassForegroundFilter &filter,
    const FilterInputs &inputs,
    FilterChainBackend &backend,
    DiagnosticGate &diagnostics
);

/// Executes a layer's variable blur over `inputs` in `backend`: lays out the mip chain in Core
/// (`variableBlurChain`) and invokes `drawVariableBlur`. Returns the input unchanged when no radius
/// or fill is drawn, or none on failure (`diagnostics` reports once per condition). Implemented in
/// Rendering/VariableBlurRender.cpp.
std::optional<FilterOutput> drawVariableBlur(
    const VariableBlurFilter &filter,
    const FilterInputs &inputs,
    FilterChainBackend &backend,
    DiagnosticGate &diagnostics
);

/// A backdrop buffer whose group's merged filters a chain runs: what the chain's Gaussian blur reads from it and
/// what the first node's reduction made of its output.
struct BackdropFiltering {
    /// The capture's bounds in buffer texels: the capture surface's texel (0, 0) lies at its origin. It is the
    /// blur's source and destination bounds.
    PixelBounds bufferRect;
    /// The valid region in buffer texels (`BackdropCaptureGeometry::validRect`), used as both
    /// the blur's destination shape and its source clip.
    PixelBounds validRect;
    /// Whether the capture's edges are bounded.
    bool edgesBounded = false;
    /// The capturing member's layer to buffer texels (the buffer transform times the buffer's scale), which
    /// maps a blur's bounds.
    ProjectionMatrix layerToBuffer{};
    /// The first node may reduce its output (`reduces`: no displacement among the merged filters).
    bool reducesFirst = false;
    /// Out: the output produced by a reduced first node and its reduction scale factor, with texel
    /// (0, 0) at `outputRect`'s origin; a factor of one when nothing was reduced.
    SurfaceRef reducedOutput;
    PixelBounds outputRect;
    float finalScale = 1;
};

/// The group's merged Gaussian blur over a backdrop buffer: `gaussianBlurRender`'s σ, quality and level flags,
/// the capture surface read in place over `backdrop.bufferRect`, the valid region as destination shape and
/// source clip, the blur's bounds through `backdrop.layerToBuffer` with its edge mode, `noBoundsInset` when the
/// capture's edges are bounded, and the final scale requested when `first` and `backdrop.reducesFirst`. The
/// input itself when the blur is the identity; none on failure.
std::optional<FilterOutput> drawBackdropGaussianBlur(
    const BlurFilter &filter,
    const Layer *layer,
    const RenderContent &input,
    FilterChainBackend &backend,
    BackdropFiltering &backdrop,
    bool first,
    bool mayReuseSource,
    DiagnosticGate &diagnostics
);

/// Builds the blur pass sequence for a backdrop-grid Gaussian blur over `backdrop`'s outset
/// capture grid using render-form capabilities; none when the blur is identity or unsupported.
std::optional<BlurPassSequence> backdropGaussianBlurSequence(
    const BlurFilter &filter,
    const Layer *layer,
    const RenderContext &context,
    const BackdropFiltering &backdrop,
    const BlurCapabilities &capabilities
);

/// One material card's luminance-curve(+colour-matrix) and render-form Gaussian blur sequence
/// scheduled together across shared transient atlases (`drawMaterialBlurBatch`).
struct BatchedMaterialBlurItem {
    PointwiseFilterDraw curveDraw;
    uint32_t curveWidth = 0;
    uint32_t curveHeight = 0;
    BlurPassSequence blurSequence;
    size_t firstBlurPass = 1;
    PixelBounds outputBounds{};
};

struct BatchedMaterialBlurResult {
    SurfaceRef atlas;
    /// Placed output rectangles in `atlas` texels: (x, y, width, height) for each item.
    std::vector<std::array<uint32_t, 4>> slots;
};

/// A layer's bounds in its local space: the union of its bounds, its content rect, and its
/// children's boxes (capped to its bounds when it clips), along with its own content rect.
/// `nullRect()` stands for none and `infiniteRect()` for an unbounded projection. A node not
/// reached by the geometry pass holds zero rects.
struct LayerFrameBounds {
    Rect boundingBox;
    Rect contentRect;
    /// The box the layer's own surface needs when it is less than the bounding box (an image shadow is drawn
    /// outside it, `LayerGeometry::rasterBox`); none otherwise.
    std::optional<Rect> rasterBox;
    /// The domain the layer's filter chain reads, in the layer's space (`LayerGeometry::filterInputBox`).
    std::optional<Rect> filterInputBox;
};

/// What a layer's own content is drawn from this frame (`FrameBuilder::contentSource`): whether a
/// rasterizer draws it, whether its preparation failed or no slot holds it, its standalone surface or
/// solid color, and the atlas slot it is drawn from.
struct LayerContentSource {
    /// A content rasterizer draws the layer.
    bool exists = false;
    /// Its preparation failed, or no atlas slot holds it.
    bool failed = false;
    /// The standalone texture's surface, or the slot's atlas.
    SurfaceRef surface;
    std::optional<std::array<double, 4>> solidColor;
    /// Drawn from an atlas slot: the slot's rect and content size in texels, its encoding, the
    /// window of a dedicated slot, and whether the content draws opaque.
    bool atlasSlot = false;
    Rect slotRect;
    Size slotContentSize;
    ContentEncoding encoding = colorEncoding();
    std::optional<Rect> window;
    bool rendersOpaque = false;
};

using ContentList = std::vector<std::shared_ptr<RenderContent>>;

/// The execution of one offscreen raster in its context: its surface, its draw list, its chain and
/// the copy that publishes it to layer outputs. One object serves a raster from its draw to its
/// output, as one execution context did.
class RasterExecution : public FilterChainBackend {
public:
    /// A pooled surface of the context's drawable pixel size in its intermediate format, drawable
    /// and sampleable; null when it cannot be allocated.
    virtual SurfaceRef acquireRasterSurface() = 0;
    /// Draws `contents` into `target` (`FrameBuilder::drawList` in this context).
    virtual void drawList(const ContentList &contents, const SurfaceRef &target, const CaptureTarget *capture) = 0;
    /// Copies an output's pixels (`OutputCopier`).
    virtual SurfaceRef copyOutput(const OutputCopy &copy) = 0;

    // MARK: SDF execution

    /// A pooled RGBA16Float surface of `width` × `height` texels a field is drawn into, drawable and sampleable; null when it cannot be allocated.
    virtual SurfaceRef acquireFieldSurface(size_t width, size_t height) = 0;
    /// An RGBA16Float surface of `allocation`'s size outside the pool for an element group's retained field;
    /// null when it cannot be allocated.
    virtual SurfaceRef allocateRetainedFieldSurface(const PixelBounds &allocation) = 0;
    /// Draws Core's field draw (`sdfFieldDraw`) into `target`, cleared first; false when a resource is missing.
    virtual bool drawSDFField(const SDFFieldDraw &draw, const SurfaceRef &target) = 0;
    /// Draws Core's effect draws (`sdfEffectDraws`) reading `field` into a new pooled surface the size of
    /// `effectContext`'s drawable in `draws.format`, only within `scissor` (x, y, width, height); null when a
    /// resource is missing.
    virtual SurfaceRef drawSDFEffect(
        const SDFEffectDraws &draws,
        const RenderContent &field,
        const std::array<uint32_t, 4> &scissor,
        const RenderContext &effectContext
    ) = 0;
};

// MARK: - Projection

/// Draw description for a projected source into its raster (`projectContent`): the
/// target-pixel-to-source-point inverse as three rows, source frame and texture rects, clip edges
/// (min x, min y, max x, max y), raster size, and source surface.
struct ProjectionDraw {
    std::array<std::array<float, 4>, 3> inverse{};
    std::array<float, 4> sourceFrame{};
    std::array<float, 4> atlasRect{};
    std::array<float, 4> sampleRect{};
    std::array<float, 4> clipRect{};
    std::array<float, 2> drawableSize{};
    std::shared_ptr<RenderContent> source;
    ContentFilter minificationFilter = ContentFilter::Linear;
    ContentFilter magnificationFilter = ContentFilter::Linear;
    /// The raster's pixels, for the projection metrics.
    uint64_t pixels = 0;
};

struct MeshDraw {
    MeshDrawGeometry geometry;
    std::array<float, 4> textureClamp{0, 0, 1, 1};
    std::array<float, 4> scissor{};
    std::array<std::array<float, 3>, 4> clipPlanes{};
    uint32_t clipPlaneCount = 0;
    std::array<float, 2> drawableSize{};
    std::shared_ptr<RenderContent> source;
    ContentFilter minificationFilter = ContentFilter::Linear;
    ContentFilter magnificationFilter = ContentFilter::Linear;
    /// The target's pixels, for the metrics.
    uint64_t pixels = 0;
};

class DrawListBackend;

/// What projection needs from the backend in one context: surfaces, the mip chain of a minified
/// source, the projection draw and nested draw lists. `context` is the Core context the work runs
/// in; the backend supplies its execution state.
class ProjectionBackend {
public:
    virtual ~ProjectionBackend() = default;
    /// A pooled surface of `width` × `height` texels in the frame's intermediate format, drawn into
    /// and sampled; null when it cannot be allocated.
    virtual SurfaceRef acquireSurface(size_t width, size_t height, const RenderContext &context) = 0;
    /// A mipmapped surface of `width` × `height` texels in `source`'s format; null when it cannot be
    /// allocated.
    virtual SurfaceRef acquireMipmappedSurface(size_t width, size_t height, const SurfaceRef &source, const RenderContext &context) = 0;
    /// Encodes `steps` (a region copy into `mip` and its mipmap generation) and counts them.
    virtual void encodeMipmapChain(std::vector<BlitStep> steps, size_t copyWidth, size_t copyHeight, const SurfaceRef &mip, const RenderContext &context) = 0;
    virtual void releaseSurface(const SurfaceRef &surface, const RenderContext &context) = 0;
    /// Whether the projection draw's pipeline exists for the frame's intermediate format.
    virtual bool canDrawProjection(const RenderContext &context) = 0;
    /// Draws `draw` into `target` in a pass of its own that clears it.
    virtual void drawProjection(const SurfaceRef &target, const ProjectionDraw &draw, const RenderContext &context) = 0;
    /// Whether the mesh draw's pipeline exists for the frame's intermediate format.
    virtual bool canDrawMesh(const RenderContext &context) = 0;
    /// Draws `draw` into `target` in a pass of its own that clears it.
    virtual void drawMesh(const SurfaceRef &target, const MeshDraw &draw, const RenderContext &context) = 0;
    /// Draws a list into `target`, keeping what it held beneath (a flattened projected subtree).
    virtual void drawList(const ContentList &contents, const SurfaceRef &target, const CaptureTarget *capture, const RenderContext &context) = 0;
    /// The execution a group the projected source is draws with in `context` (`FrameBuilder::drawDeferredGroup`
    /// with no target of its own).
    virtual std::unique_ptr<DrawListBackend> groupLists(const RenderContext &context) = 0;
    /// A solid fill drawn into a small raster, which the projection samples; other contents as they are.
    virtual std::shared_ptr<RenderContent> materializeSolidFill(const std::shared_ptr<RenderContent> &content, const RenderContext &context) = 0;
    /// The surface a failed entry draws (the backend's error texture).
    virtual SurfaceRef errorSurface() = 0;
    /// The metrics of the frame the backend draws, which a projected group's capture trace reads.
    virtual FrameMetrics *frameMetrics() = 0;
    /// Trace output of a projected group's capture mapping (`FrameMetrics::recordsPasses`).
    virtual void traceCaptureMap(
        const DeferredGroup &group,
        const CaptureTarget &capture,
        size_t firstPass,
        const Rect &bounds,
        const std::shared_ptr<RenderContent> &output,
        double renderScale
    ) = 0;
};

/// The rect, in a list's points, a projection's captures read: every entry's frame, each group's
/// children (through its projection, offset into the list when drawn in a raster) and each backdrop's
/// raster dilated by its margin; the null rect for none (`projectionCaptureBounds`).
Rect projectionCaptureBounds(const ContentList &contents);
/// The rect, in its list's points, a projected group reads from its capture: its children's capture
/// bounds through its matrix, one pixel wider for the resampling; the null rect when it reads nothing.
Rect projectionReadRect(const DeferredGroup &group, double renderScale);
/// Target pixels (min x, min y, max x, max y) a backdrop group's capture covers before scaling:
/// bounded capture limit for glass, otherwise raster dilated by margin, pixel-aligned and clipped
/// to the capture extent; empty when smaller than one pixel.
std::optional<std::array<float, 4>> fullCaptureRegion(const DeferredGroup &group, const CaptureTarget &capture, double renderScale);
std::optional<std::array<float, 4>> accumulatorRegion(const DeferredGroup &group, const CaptureTarget &capture, double renderScale);
/// Whether sampling `source` through `inverse` (target pixels to source points) can reach a level of
/// detail above 0: a perspective mapping, or an affine one whose largest singular value in source
/// texels per target pixel exceeds one.
bool projectionMinifies(const ProjectionMatrix &inverse, const RenderContent &source);

/// The execution and facts the builder's traversal needs from the backend. These are narrow execution calls, not a GPU command interface.
class FrameTraversalBackend {
public:
    virtual ~FrameTraversalBackend() = default;
    /// The execution of an offscreen raster drawn in `context` (its draw list, chain and output copy).
    virtual std::unique_ptr<RasterExecution> rasterExecution(const RenderContext &context) = 0;
    /// The backend's shared 1 x 1 transparent surface, which an offscreen layer with nothing to draw
    /// filters instead of a full-size raster; null when it has none.
    virtual SurfaceRef transparentSurface() = 0;
    /// The bytes the backend allocated for `surface`.
    virtual uint64_t allocatedBytes(const SurfaceRef &surface) const = 0;
    /// Takes `surface` out of the pool for the raster cache, which holds it across frames; false when
    /// the pool does not give it up.
    virtual bool retainSurfaceForCache(const SurfaceRef &surface) = 0;
    /// Projection execution in `context`'s frame.
    virtual std::unique_ptr<ProjectionBackend> projection() = 0;
    /// Shadow surface execution.
    virtual ShadowBackend &shadows() = 0;
    /// The backend's contents (`ContentBackend`).
    virtual ContentBackend &contents() = 0;
    /// The surface a failed entry draws (the backend's error texture).
    virtual SurfaceRef errorSurface() = 0;
    /// A sampled 256 x 1 RGBA16Float surface holding `map`'s texels: a gradient layer's colour map
    /// (`FrameBuilder::appendGradientContents`). Null when it cannot be allocated; a backend that draws no
    /// gradient layers (a test's) keeps this default.
    virtual SurfaceRef createGradientColorMapSurface(const GradientColorMap &map, FrameMetrics *metrics) {
        return nullptr;
    }
    /// Writes `map`'s texels into an existing gradient colour map surface in place so animated stops
    /// reuse the texture and its bind group. Returns false to allocate a fresh surface instead.
    virtual bool updateGradientColorMapSurface(const SurfaceRef & /*surface*/, const GradientColorMap & /*map*/) {
        return false;
    }
    /// Whether the backend supports programmable blending (tile-memory framebuffer fetch) for in-pass
    /// corner masks and vibrant filters.
    virtual bool supportsProgrammableBlending() const { return true; }
};

/// An entry that draws nothing but carries its layer's state (a failure, or a typed empty).
std::shared_ptr<RenderContent> renderStateEntry(const std::shared_ptr<Layer> &layer, RenderState state, ContentEncoding encoding);

/// The color a chain's first diagonal color matrices and multiplies fold into the layer node's draw
/// color: an opacity and a tint.
struct FoldedColor {
    double opacity = 1;
    std::array<float, 3> tint{1, 1, 1};
};

/// The folded color of `chain`, starting from one.
FoldedColor foldedColor(const FilterChain &chain);

/// Multiplies `context`'s draw color by `fold`.
void applyFoldedColor(RenderContext &context, const FoldedColor &fold);

/// Whether the fold's color reaches the subtree of an offscreen layer: not when the chain does not commute with
/// an opacity below one, or is not per channel and the color is not grey. `opacity` is the layer instance's
/// (`SceneSnapshot::opacity`).
bool foldsIntoSubtree(
    double opacity, const FilterChain &chain, const FoldedColor &fold, const std::array<float, 3> &tint
);

/// The parts of an offscreen layer its raster is drawn from (`FrameBuilder::prepareOffscreenLayer`).
struct OffscreenLayer {
    RasterRect raster;
    std::shared_ptr<RenderContext> childContext;
    ContentList children;
};

// MARK: - Draw lists

class CompositeBatcher;
struct CompositeRun;

/// A draw list to draw (`FrameBuilder::drawList`): `contents` in painter's order into `target`.
/// `capture` (nullable) is where a barrier's group captures from; `translation` shifts every drawn
/// frame, in points (a raster that keeps a margin around the list's space). With
/// `capturesPreviousContents` the list is a local raster whose captures read an accumulated copy of
/// the target beneath it; with `loadsTarget` the first pass loads the target instead of clearing it.
/// With `keptPassReleases` the list's last pass stays open for the caller, which returns the
/// consumed entries' surfaces once it has ended that pass.
struct DrawListRequest {
    const ContentList *contents = nullptr;
    SurfaceRef target;
    const CaptureTarget *capture = nullptr;
    Point translation{};
    bool capturesPreviousContents = false;
    bool loadsTarget = false;
    ContentList *keptPassReleases = nullptr;
};

/// The group surface a nested list's context draws onto (`RenderContext::groupSurface` and its
/// origin and destination size).
struct GroupSurfaceLayout {
    SurfaceRef surface;
    std::array<int32_t, 2> origin{0, 0};
    std::array<int32_t, 2> destinationSize{0, 0};
};

// MARK: - Backdrop captures

/// One vertex of a backdrop capture's render copy: its position in buffer texels from the buffer
/// rect's origin and its texture coordinate in source pixels; six per quad.
struct BackdropCopyVertex {
    std::array<float, 2> position{};
    std::array<float, 2> texcoord{};
};

struct BackdropCopy {
    BackdropCopyForm form = BackdropCopyForm::Render;
    SurfaceRef source;
    SurfaceRef surface;
    ContentFilter filter = ContentFilter::Nearest;
    /// Downsample mode shared by both render and compute capture paths.
    BackdropDownsampleMode mode = BackdropDownsampleMode::None;
    /// The texels updated in a retained capture. A fresh capture clears the whole attachment.
    std::optional<PixelBounds> updateBounds;

    /// Render form: replaces the surface's texels using `vertices`, offsets, and weights.
    std::vector<BackdropCopyVertex> vertices;
    std::array<float, 2> targetSize{};
    std::array<float, 2> sourceSize{};
    std::array<std::array<float, 2>, 4> offsets{};
    std::array<float, 4> weights{};
    uint64_t pixels = 0;

    /// Compute form: one record per rect of the region, dispatched over `dispatch` in 32 × 32 tiles,
    /// with the downsample mode and its taps.
    std::vector<BackdropComputeQuad> records;
    BackdropComputeDispatch dispatch;
    bool clears = true;
    BackdropDownsampleTaps taps;
};

/// What a draw list needs from the backend: execution (passes, composite runs, surfaces, captures,
/// corner masks and projection) and the effect boundary. One backend object draws in one execution context; `drawNestedList` draws a
/// list in a context derived from it.
class DrawListBackend {
public:
    virtual ~DrawListBackend() = default;

    /// The Core state of the context the list draws in.
    virtual const RenderContext &context() const = 0;

    // MARK: Execution

    /// Whether composites can be drawn into the target (the backend has a pipeline for its format).
    virtual bool canDrawComposites() = 0;
    /// Whether the context has a pass open on the target.
    virtual bool hasOpenPass() const = 0;
    /// Records the batcher's batches as `run` in the open pass, opening a pass on the target that
    /// loads it as `load` says when none is open, and empties the batcher.
    virtual void drawCompositeRun(CompositeBatcher &batcher, CompositeRun &run, LoadAction load) = 0;
    /// Ends the open pass, if any.
    virtual void endPass() = 0;
    /// Returns a pooled surface; its readers' passes have all been recorded.
    virtual void releaseSurface(const SurfaceRef &surface) = 0;
    /// The bytes the backend allocated for `surface`.
    virtual uint64_t allocatedBytes(const SurfaceRef &surface) const = 0;
    /// A pooled surface in the frame's intermediate format that can be drawn into and sampled; null
    /// when it cannot be allocated.
    virtual SurfaceRef acquireDrawableSurface(size_t width, size_t height) = 0;
    /// A pooled surface matching the current target's format that can be drawn into, sampled and
    /// copied to or from the target; defaults to `acquireDrawableSurface`.
    virtual SurfaceRef acquireTargetSurface(size_t width, size_t height) {
        return acquireDrawableSurface(width, height);
    }
    /// Draws `request` in a context derived from this one: no pass open, and with `layout` that
    /// context's group surface.
    virtual void drawNestedList(const DrawListRequest &request, const std::optional<GroupSurfaceLayout> &layout) = 0;
    /// Copies a texel rectangle between two surfaces of the same format, ending any open pass on
    /// the target first. Returns false when the backend cannot copy between those surfaces.
    virtual bool copySurfaceRegion(const BlitStep &step) {
        (void)step;
        return false;
    }
    /// The surface a failed entry draws (the backend's error texture).
    virtual SurfaceRef errorSurface() = 0;

    // MARK: Corner mask execution

    /// Whether the target can be sampled (a packed corner copy reads it).
    virtual bool isTargetSampleable() = 0;
    /// Whether the backend blends programmably (finish's direct branch).
    virtual bool supportsProgrammableBlending() const = 0;
    /// Whether a pass on the target can carry the auxiliary attachment a saved corner copy aliases.
    virtual bool supportsCornerMaskAttachment() = 0;
    /// Whether the pipelines of an aliased mask (copy and attachment restore) exist for the target.
    virtual bool hasAliasedCornerMaskPipelines() = 0;
    /// Whether the pipelines of a packed mask restored with `restore` (and the save) exist.
    virtual bool hasPackedCornerMaskPipelines(CornerMaskRestore restore) = 0;
    /// The open pass's identity; equal identities mean the same pass is still open.
    virtual OpenPassIdentity openPass() const = 0;
    /// Opens a pass on the target that loads it, when none is open; false when the command stream can
    /// no longer encode.
    virtual bool openLoadingPass() = 0;
    /// Ends the open pass and copies `saves` of the target into a new cleared surface of `width` x
    /// `height` texels; null when it cannot be allocated or its pass cannot begin.
    virtual SurfaceRef saveCornerRegions(size_t width, size_t height, const std::vector<CornerMaskSave> &saves, uint64_t savedPixels) = 0;
    /// Encodes `indices` for the backend (once); false when it cannot be allocated.
    virtual bool encodeCornerMaskIndices(const CornerMaskIndices &indices) = 0;
    /// Draws an aliased mask's captures into the open pass's auxiliary attachment.
    virtual void drawCornerMaskCopy(const CornerMaskDraw &draw) = 0;
    /// Draws finish's restore quads into the open pass, from `saved` (the packed copy) or, with none,
    /// from the auxiliary attachment.
    virtual void drawCornerMaskRestore(const CornerMaskDraw &draw, const SurfaceRef &saved) = 0;

    // MARK: Group and backdrop execution

    /// The execution of a raster's filter chain and output copy in the context `layout` lays out on
    /// this list's execution state, with no pass open; with `chain`, a glass whose input is
    /// `chainSource` reads that backdrop chain.
    virtual std::unique_ptr<RasterExecution> groupExecution(
        const RenderContext &layout,
        const BackdropChain *chain,
        const SurfaceRef &chainSource
    ) = 0;
    /// Draws `request` in the context `layout` lays out on this list's execution state, with no pass
    /// open and, with `chain`, that backdrop chain (`groupExecution`).
    virtual void drawGroupList(
        const DrawListRequest &request,
        const RenderContext &layout,
        const BackdropChain *chain,
        const SurfaceRef &chainSource
    ) = 0;
    /// Composites a vibrant colour matrix's draw (`vibrantColorMatrixCompositeDraw`) in place into this list's
    /// open pass, reading the destination under it by programmable blending, in the context `layout` lays out
    /// with that pass; false when it cannot be drawn, and nothing is drawn then.
    virtual bool compositeVibrantColorMatrix(
        const PointwiseFilterDraw &draw,
        const DeferredGroup &group,
        const RenderContext &layout
    ) = 0;
    /// Whether `drawVibrantBatch` can pack independent vibrant colour-matrix draws into a shared
    /// pooled atlas pass.
    virtual bool supportsVibrantBatching() const { return false; }
    /// Executes a batch of vibrant colour-matrix draws into a cleared pooled surface of `width` ×
    /// `height` texels in one render pass, each draw placed in its viewport; null when unavailable.
    virtual SurfaceRef drawVibrantBatch(
        size_t width,
        size_t height,
        const std::vector<BatchedPointwiseDraw> &draws
    ) {
        (void)width;
        (void)height;
        (void)draws;
        return nullptr;
    }
    /// Whether `drawMaterialBlurBatch` can batch shared-group material cards' luminance-curve and
    /// blur stages into shared transient atlases.
    virtual bool supportsMaterialBlurBatching() const { return false; }
    /// Executes a wavefront batch of material cards' luminance-curve(+colour-matrix) and render-form
    /// Gaussian blur sequences across shared transient atlases. Returns nullopt when unavailable.
    virtual std::optional<BatchedMaterialBlurResult> drawMaterialBlurBatch(
        const std::vector<BatchedMaterialBlurItem> &items
    ) {
        (void)items;
        return std::nullopt;
    }
    /// Projection's execution on this list's execution state (a deferred projection group).
    virtual std::unique_ptr<ProjectionBackend> projection() = 0;
    /// Whether the device supports image blocks for compute-form backdrop copies.
    virtual bool supportsImageBlocks() = 0;
    /// A pooled surface of `width` × `height` texels in the frame's intermediate format for a backdrop
    /// capture copied in `form` (written by a kernel in the compute form, drawn into otherwise); null
    /// when it cannot be allocated.
    virtual SurfaceRef acquireCaptureSurface(size_t width, size_t height, BackdropCopyForm form) = 0;
    /// Encodes a backdrop capture's copy; false when nothing could be encoded (a missing pipeline, a
    /// pass that cannot begin).
    virtual bool encodeBackdropCopy(const BackdropCopy &copy) = 0;
    /// Encodes an average-luma measurement over `region` (in `surface`'s texels, texel (0, 0) at the
    /// buffer rect's origin) of `surface` and invokes `completion` with the
    /// unquantized weighted luminance once the GPU finishes, or a negative value when alpha is not
    /// positive. Backends that do not measure luma keep the default no-op.
    virtual void encodeBackdropLumaMeasurement(
        const SurfaceRef &surface,
        const PixelBounds &region,
        std::function<void(float)> completion
    ) {
        (void)surface;
        (void)region;
        (void)completion;
    }
    /// The glass's blur chain of a buffer's `output` over `rect`, laid out by Core in the rect's pixels with
    /// texel (0, 0) at its origin; none when it cannot be made.
    virtual std::optional<BackdropChain> prepareGlassChain(
        const SurfaceRef &output,
        const PixelBounds &rect,
        const VariableBlurChain &chain
    ) = 0;
    /// Takes `surface` out of the pool for a backdrop buffer that outlives the frame.
    virtual void retainForPersistentUse(const SurfaceRef &surface) = 0;
    /// Returns a surface a backdrop buffer held across frames to the pool, as a surface of this frame.
    virtual void returnFromPersistentUse(const SurfaceRef &surface) = 0;

    // MARK: Diagnostics

    virtual void traceAccumulatedCapture(
        const DeferredGroup &group,
        const CaptureTarget &capture,
        size_t firstPass,
        size_t index,
        const SurfaceRef &accumulated,
        const PixelEdges &held
    ) = 0;
    /// `IPR_GROUP`: whether groups are traced, and one group's trace.
    virtual bool tracesGroups() const = 0;
    virtual void traceGroup(
        const DeferredGroup &group,
        bool accumulates,
        uint64_t encodersBefore,
        uint64_t filtersBefore,
        bool directComposition
    ) = 0;
};

/// The entries of `contents` whose every pixel a later opaque fill replaces, drawn at `translation`
/// (points) and `renderScale`; empty when no entry covers. A cover writes an opaque color to every
/// pixel whose center its frame contains; a barrier (a deferred group, an output reference, a
/// failure) is observed or executed in place, so neither it nor anything before it is hidden across it.
std::vector<bool> occludedDrawListEntries(const ContentList &contents, Point translation, double renderScale);

// MARK: - Content preparation

/// The content bounds of a layer whose content is not drawn by a rasterizer, in its layer space: an SDF layer's
/// field domain, or a layer output reference's content bounds. None for any other layer, whose rasterizer the
/// backend prepares.
std::optional<ProjectionBounds> intrinsicContentBounds(const Layer &layer, double renderScale);

// MARK: - Frames

/// The work of a frame's phases that is the backend's, and the backend facts the phases read
/// (`FrameBuilder::buildFrame`).
class FrameBuildBackend {
public:
    virtual ~FrameBuildBackend() = default;

    // MARK: Facts

    /// The clock the frame's phase timestamps are read from, in seconds; zero when the frame records
    /// no metrics.
    virtual double clock() = 0;
    /// The monotonic time backdrop update rates are measured against, in seconds.
    virtual double currentTime() = 0;
    /// Whether a request since the last frame asked to redraw the whole frame; clears it.
    virtual bool takeWholeFrameRedraw() = 0;
    /// The identity backdrop buffers record as their target (`SceneSnapshot::updateBackdrops`).
    virtual const void *targetIdentity() = 0;
    /// Whether `surface` can be sampled (a backdrop or corner mask reads the frame's target).
    virtual bool isSampleable(const SurfaceRef &surface) = 0;
    /// The backend's full-frame target for the drawable, owned outside the pool; null when it cannot
    /// be made.
    virtual SurfaceRef frameTarget() = 0;
    /// The traversal's backend (`FrameTraversalBackend`).
    virtual FrameTraversalBackend &traversal() = 0;
    /// Binds the traversal's execution state to the root context as it stands now, right before the
    /// composition contexts are derived from it.
    virtual void beginComposition() = 0;
    /// Draws the frame's root list into `target` in the root's execution context, attributed to the
    /// final pass (`FrameBuilder::drawList`).
    virtual void drawRootList(const ContentList &contents, const SurfaceRef &target, const CaptureTarget *capture) = 0;
    /// The root layer frames draw (`LayerRenderer::renderLayer`) and the render tree it belongs to under
    /// scene commits (null when frames draw the model).
    virtual std::shared_ptr<Layer> rootLayer() = 0;
    virtual const RenderTree *renderTree() = 0;

    /// The backend's contents (`ContentBackend`).
    virtual ContentBackend &contents() = 0;

    // MARK: Retained frame

    /// Whether `frameTarget()` retains the previous frame's pixels so damage redraw can update only
    /// changed regions. Backends returning false redraw every frame in full.
    virtual bool retainsFrameTarget() { return false; }
    /// Changes whenever the backend makes the frame target anew or drops it (a new size or format,
    /// released transient resources, a frame that failed on the GPU): the next frame draws whole.
    virtual uint64_t frameTargetGeneration() { return 0; }
    /// A sampleable render-target surface in the frame target's format covering at least `width` x `height`
    /// pixels, from the frame's pool; null when it cannot be made.
    virtual SurfaceRef acquireFrameSurface(size_t /*width*/, size_t /*height*/) { return nullptr; }
    /// Returns a surface `acquireFrameSurface` gave once the passes recorded so far are encoded.
    virtual void releaseFrameSurface(const SurfaceRef &) {}
    /// Copies `region.width` x `region.height` pixels from `from` starting at `sourceOrigin` into `to`
    /// at `(region.x, region.y)`, after everything recorded so far.
    virtual void copyFrameRegion(const SurfaceRef &, std::array<int32_t, 2>, const SurfaceRef &, PixelBounds) {}

    // MARK: Transitional

    /// The update time of the frame starting now (`ipr::LayerRenderer::takeUpdateTime` on the platform's
    /// monotonic clock), for the SDF cache's rest times.
    virtual double takeUpdateTime() = 0;
    /// Diagnostics: the scene checked against a full walk, when that is switched on.
    virtual void verifyScene() = 0;
    /// The backend's bookkeeping once the scene is up to date.
    virtual void sceneDidUpdate() = 0;
};

/// A built frame: what it was drawn into (the drawable or the backend's frame target) and the clock
/// at its phase boundaries (scene analyzed, resources prepared, atlases updated, composition built).
struct FrameBuildResult {
    SurfaceRef target;
    /// The frame redrew only its damage into the retained frame target (an empty damage redraws nothing).
    bool redrewDamage = false;
    double start = 0;
    double analyzed = 0;
    double prepared = 0;
    double atlased = 0;
    double composited = 0;
};

// MARK: - Raster cache

/// What rendering a cached subtree raster again costs, for the resource budget: its pixels once for
/// each layer of the subtree, each of which draws into it.
double rasterRegenerationCost(const RasterRect &raster, size_t layers);

// MARK: - The frame builder

class FrameBuilder {
public:
    explicit FrameBuilder(SceneSnapshot &scene) : scene_(scene) {}
    FrameBuilder(const FrameBuilder &) = delete;
    FrameBuilder &operator=(const FrameBuilder &) = delete;

    /// The largest texture side the backend creates.
    void setMaximumTextureDimension(double dimension) { maximumTextureDimension_ = dimension; }

    /// Forgets what the retained frame target holds: the next frame draws whole. A backend calls it when
    /// a frame it built is not submitted.
    void invalidateRetainedFrame() { retainedFrameValid_ = false; }

    /// The recorder the backend records the frame's operations into. The builder attributes
    /// what is recorded (`AttributionScope`: each operation carries its reason and owner) and tells it
    /// the frame's target and presented surface for the schedule. Null records no attribution.
    void setFrameRecorder(FrameRecorder *recorder) { recorder_ = recorder; }
    FrameRecorder *frameRecorder() const { return recorder_; }
    double maximumTextureDimension() const { return maximumTextureDimension_; }

    /// Which filters read which source layers this frame (`FilterBindings::build`).
    FilterBindings &filterBindings() { return filterBindings_; }
    const FilterBindings &filterBindings() const { return filterBindings_; }

    // MARK: Offscreen surfaces

    /// Whether an offscreen layer in `context` rasters in its own layer space at the render scale,
    /// composited stretched through the context's mapping, rather than on the target's grid: under a
    /// mapping that is not a translation, unless the layer is or contains a backdrop or an SDF effect
    /// drawn into the destination, which read the destination grid's texels.
    bool rastersInLayerSpace(const RenderContext &context) const;

    /// The context an offscreen layer's raster is laid out in: the context itself, or for a raster
    /// in the layer's space (`rastersInLayerSpace`) that space at the render scale, with the clip and
    /// the target bounds brought back into it. The raster and its cache key then do not follow the
    /// scale, and `rasterMapping` composites the result stretched.
    RenderContext rasterSpace(const RenderContext &context) const;

    /// How the points of a raster laid out in `rasterSpace(context)` map to `context`'s target: by
    /// the context's mapping for a raster in the layer's space, not at all otherwise.
    ContextMapping rasterMapping(const RenderContext &context) const;

    /// Whether no target but `instance`'s own reads its result: not a source, and no layer output's.
    bool resultIsReadOnlyInPlace(size_t instance) const;

    /// Whether `context`'s layer is a backdrop that captures and filters only around what `context`
    /// shows: a color backdrop (not a field) whose result only this target reads and below which no
    /// backdrop reads its raster. Its raster lies on the target's grid (`rastersInLayerSpace`), and
    /// its capture is its raster rect grown by its margin.
    bool windowsBackdrop(const Layer &layer, const RenderContext &context) const;

    /// The pixel rect of an offscreen layer whose bounding box (in its layer space) is
    /// `boundingBox`, in `target`: the box rounded outward on the raster space's grid, or a window of
    /// it for a group only `target` reads (a field: what its readers request; a color group: what the
    /// target shows grown by the chain's region of interest; a windowed backdrop: grown by its
    /// reach), with a glass backdrop's origin on even pixels (`alignedToEvenPixels`).
    RasterRect offscreenRaster(const std::shared_ptr<Layer> &layer, const Rect &boundingBox, const RenderContext &target) const;

    /// The mapping of `child`'s layer space under its superlayer's `mapping`: a replay root at the
    /// superlayer's origin, a mapped child through its rectilinear placement, and any other child at
    /// its layout origin, from which a projected one is projected.
    ContextMapping sublayerMapping(const ContextMapping &mapping, size_t child) const;

    std::shared_ptr<RenderContent> barrierForLayer(
        const std::shared_ptr<Layer> &layer,
        bool capturesBackdrop,
        const std::vector<std::shared_ptr<RenderContent>> &children,
        const RenderContext &childContext,
        const RasterRect &raster,
        const FilterChain &chain,
        double opacity,
        std::array<float, 3> tint,
        const RenderContext &context
    ) const;

    // MARK: Layer outputs

    /// Starts a frame's output publishing: a new output frame, and outputs whose objects are gone
    /// forgotten.
    void beginOutputFrame();

    /// The current output frame, which backdrop buffers also stamp their captures with.
    uint64_t outputFrame() const { return outputFrame_; }

    /// Whether `output` needs its source drawn this frame: a live output, or a manual one whose
    /// revision has not been published.
    bool needsOutputUpdate(const std::shared_ptr<LayerOutput> &output);

    /// Forgets every published result (their surfaces may hold pixels that were never rendered).
    void discardOutputResults();

    /// The published outputs.
    const std::map<std::weak_ptr<LayerOutput>, PublishedOutput, std::owner_less<std::weak_ptr<LayerOutput>>> &
    publishedOutputs() const {
        return outputs_;
    }

    /// Publishes `result`, node `node`'s raster in `context`, to every output that uses it and binds
    /// to `rendererIdentity`: once per output and frame, a manual output only for a new revision. A
    /// solid fill is stored as is; pixels are copied by `copy`, exactly the layer's when they land on
    /// whole texels, otherwise the result's region with its placement in the layer's bounds. The
    /// published result carries the layer's color as its output does (`opacity`, `tint`).
    void publishOutput(
        size_t node,
        const std::shared_ptr<RenderContent> &result,
        const RenderContext &context,
        double opacity,
        std::array<float, 3> tint,
        const std::shared_ptr<void> &rendererIdentity,
        const OutputCopier &copy
    );

    /// What draws for `reference`: itself unless it refers to a layer output; the error entry over
    /// `errorSurface()` when the output refuses this renderer; the output's published result placed
    /// in the reference's frame and color; null while the output has nothing current to show.
    std::shared_ptr<RenderContent> resolvedOutput(
        const std::shared_ptr<RenderContent> &reference,
        const std::shared_ptr<void> &rendererIdentity,
        const std::function<SurfaceRef()> &errorSurface
    ) const;

    // MARK: Traversal

    /// The identity of the renderer that owns the builder (`LayerRenderer::outputIdentity`), which
    /// output references are bound to.
    void setRendererIdentity(std::shared_ptr<void> identity) { rendererIdentity_ = std::move(identity); }

    /// The layers' frame bounds, by node; the backend's geometry pass sets them.
    void resizeLayerBounds(size_t count) { layerBounds_.resize(count); }
    void setLayerBounds(size_t node, const LayerFrameBounds &bounds);
    const LayerFrameBounds &layerBounds(size_t node) const { return layerBounds_.at(node); }

    /// Starts a frame's traversal state: no contexts, results, unsupported layers or source results.
    void beginTraversal();
    /// Drops the traversal state (a frame's end, a new root, a failed frame).
    void clearTraversal();

    /// Layers this frame cannot draw (an SDF element placed through a projective transform).
    void markUnsupported(const std::shared_ptr<Layer> &layer) { unsupportedLayers_.insert(layer); }
    bool isUnsupported(const std::shared_ptr<Layer> &layer) const { return unsupportedLayers_.count(layer) != 0; }

    /// Each node's context: the root's for node 0, derived down the composition (projection reset, raster-cache
    /// cutoff, an offscreen layer's raster context with its fold pushed down, a direct layer's opacity, fold
    /// and clip); null for a node not drawn.
    void prepareCompositionContexts(const RenderContext &root, FrameTraversalBackend &backend);
    const std::shared_ptr<RenderContext> &context(size_t node) const { return contexts_[node]; }
    /// Each node's entries, in draw order, as its traversal produced them; a parent takes its
    /// children's.
    ContentList &results(size_t node) { return results_[node]; }
    /// The node's raster or projection base comes from the raster cache this frame.
    bool reusesRaster(size_t node) const { return cachedRasters_[node] != nullptr; }
    bool reusesProjectionBase(size_t node) const { return cachedProjectionBases_[node] != nullptr; }
    /// The entries filter sources read, by source node.

    /// The node's entries and its subtree's, in draw order, in its context's target points: an error
    /// entry for a failed node, else its projected or untransformed traversal.
    ContentList renderContentsForLayer(size_t node, FrameTraversalBackend &backend);
    /// An untransformed layer's entries by its route: backdrop, offscreen or direct.
    ContentList renderUntransformedLayer(size_t node, const RenderContext &context, FrameTraversalBackend &backend);
    /// A direct layer's entries in compositing order: shadows under, background, own content,
    /// sublayers, shadows over, then its rounded bounds clip.
    ContentList renderDirectLayer(size_t node, double effectiveOpacity, const RenderContext &context, FrameTraversalBackend &backend);
    /// The background layer's entries (the layer's first child) and the sublayers', taken from their
    /// results; a child that does not composite in its parent is marked so.
    void appendBackgroundContents(size_t node, ContentList &contents);
    void appendSublayerContents(size_t node, ContentList &contents);
    /// Appends a gradient fill between the background and the content. The color map is
    /// reused until its revision changes. The draw uses the layer's rounded bounds.
    void appendGradientContents(size_t node, const RenderContext &context, ContentList &contents, FrameTraversalBackend &backend);
    /// The context an offscreen layer's subtree is drawn in: its raster's space, configured for the
    /// raster; null when the raster cannot be allocated.
    std::shared_ptr<RenderContext> offscreenContextForLayer(size_t node, const RenderContext &context) const;
    /// An offscreen layer's raster, child context and child entries; none when there is nothing to
    /// draw, with `failed` set when the raster cannot be allocated.
    std::optional<OffscreenLayer> prepareOffscreenLayer(size_t node, const RenderContext &context, FrameTraversalBackend &backend, bool &failed);
    /// The layer's own content entry: a resolved layer output reference, or content drawn from its
    /// standalone texture, solid color, or atlas slot with edge antialiasing, cropped to the clip;
    /// null for none.
    std::shared_ptr<RenderContent> ownContentForLayer(size_t node, const RenderContext &context, FrameTraversalBackend &backend);
    /// No ancestor of the node, nor the node, rasters offscreen or is projected.
    bool drawsIntoFrameTarget(size_t node) const;
    /// A layer output or filter source inside the node's subtree is read from outside it.
    bool subtreeHasConsumers(size_t node) const;
    /// The node's prepared chain: its filters after those its backdrop group merged and ran on the buffer.
    struct PreparedLayerFilters {
        std::weak_ptr<Layer> layer;
        uint64_t revision = 0;
        size_t firstFilter = 0;
        FilterChain chain;
    };

    mutable std::unordered_map<NodeID, PreparedLayerFilters> preparedLayerFilters_;
    bool buildingFrame_ = false;
    bool pendingPreparedFilterClear_ = false;
    std::vector<const Layer *> pendingPreparedFilterInvalidations_;

    void invalidatePreparedFilters(const Layer &changed, LayerChange change);
    void flushPendingPreparedFilterInvalidations();
    const FilterChain &layerFilterChain(size_t node) const;

    // MARK: Mesh

    /// A meshed layer's entries: its subtree drawn untransformed as one group (`renderUntransformedLayer`
    /// on the offscreen route the mesh gives it, or its retained base), drawn through its mesh and its
    /// transform into a pixel-aligned surface.
    /// `layerToTarget` maps the layer's points to the target's (`meshLayerToTarget`); the context's clip
    /// applies. A group drawn from several entries reads `capture` where its backdrop captures (a meshed
    /// backdrop's group, `meshReadsDestination`).
    ContentList renderMeshedLayer(
        size_t node,
        ContentList contents,
        const RenderContext &context,
        const MeshMatrix &layerToTarget,
        const CaptureTarget *capture,
        ProjectionBackend &backend
    );

    MeshMatrix meshLayerToTarget(size_t node, const ContextMapping &mapping) const;

    /// What a lone backdrop drawn through its mesh (`SceneNode::drawsBackdropMesh`) covers in its context's
    /// target points: the mesh's frame through its transform (`meshedLayerFrame`) united with its bounding
    /// box through its transform, the region its capture reads.
    Rect backdropMeshFrame(size_t node, const Rect &boundingBox, const ContextMapping &mapping) const;

    /// A lone backdrop's buffer drawn through its mesh: the `to` points drawn through the layer's
    /// transform into a surface over the group's raster, each sampling the buffer's output at its `from`
    /// point through the same transform, clamped to the output's edge texels. The result's frame is relative
    /// to the raster; null when nothing is drawn, a failed entry when the draw cannot be made.
    std::shared_ptr<RenderContent> drawBackdropMesh(
        const DeferredGroup &group,
        const CaptureTarget &capture,
        const BackdropBuffer &buffer,
        DrawListBackend &backend
    );

    // MARK: Projection

    /// A projected layer's entries: its subtree drawn untransformed (or its retained projection base)
    /// projected through its transform, flattened first when it has more than one entry, or a deferred
    /// projection group when its projection reads what is drawn beneath it.
    ContentList renderProjectedLayer(size_t node, const RenderContext &context, FrameTraversalBackend &backend);
    /// Projects `contents` through `matrix` (list points to destination points) as one source: a
    /// failed entry fails them, a typed empty one stays, several are flattened into a raster first, a
    /// group is drawn, an output resolved and a solid fill rastered.
    ContentList projectContents(
        const std::shared_ptr<Layer> &layer,
        ContentList contents,
        const ProjectionMatrix &matrix,
        const RenderContext &context,
        const CaptureTarget *capture,
        ProjectionBackend &backend
    );
    /// Projects one source into a raster of its projected bounds, through the source's mip chain when
    /// a trilinear layer minifies it; a field is never projected.
    ContentList projectContent(
        const std::shared_ptr<Layer> &layer,
        std::shared_ptr<RenderContent> source,
        const ProjectionMatrix &matrix,
        const RenderContext &context,
        ProjectionBackend &backend
    );
    /// Draws a deferred projection group: what lies beneath it mapped back into its plane when it
    /// reads its capture, then its children projected with that mapped capture.
    std::shared_ptr<RenderContent> drawDeferredProjection(const DeferredGroup &group, const CaptureTarget *capture, ProjectionBackend &backend);

    // MARK: Shadows

    /// Appends the layer's explicit shadow under (`inverted` false) or over its entries: its geometry
    /// (`shadowGeometry`: a path mask, a rectangle lookup or an analytic rounded rectangle), its parts,
    /// the inverted surround, the half-rounded colour and, for an analytic punchout, one indexed mesh;
    /// each part cropped to the clip. A part that cannot be prepared appends a failed entry.
    void appendShadowContents(size_t node, const RenderContext &context, ContentList &contents, bool inverted, FrameTraversalBackend &backend);
    /// Blurs the layer's filtered alpha along the destination axes and applies the shadow
    /// offset and color. An inverted image shadow draws after the layer.
    std::shared_ptr<RenderContent> imageShadowContent(
        const std::shared_ptr<Layer> &layer,
        const RenderContent &input,
        RasterExecution &execution,
        const Rect &layerRasterRect,
        const std::optional<Rect> &invertedDomain,
        Rect &rasterRect
    );
    /// Draws the layer and its image shadow together before applying group opacity or tint.
    std::shared_ptr<RenderContent> imageShadowGroup(
        const std::shared_ptr<Layer> &layer,
        const std::shared_ptr<RenderContent> &result,
        const std::shared_ptr<RenderContent> &shadow,
        const Rect &shadowRect,
        const Rect &layerRasterRect,
        const RenderContext &raster,
        const std::function<std::unique_ptr<RasterExecution>(const RenderContext &)> &execution,
        Rect &groupRect
    );
    /// Ends a frame of the shadow cache (`ShadowCache::collect`) and forgets the surfaces of masks
    /// that are gone.
    void collectShadowResources(double time);
    /// Drops the shadow cache and the masks' surfaces, and with `lookup` the rectangle lookup.
    void discardShadowResources(bool lookup);
    /// The shadow surfaces the frame builder holds: the lookup, then each mask's blurred and
    /// unblurred surface.
    std::vector<SurfaceRef> shadowSurfaces() const;
    /// The shadows' diagnostics, shared with the backend's surface preparation.
    DiagnosticGate &shadowDiagnostics() { return shadowDiagnostics_; }
    /// Forgets the colour maps of gradient layers that are gone.
    void collectGradientResources();
    /// Drops every gradient layer's colour map and its surface; the next frame makes them again.
    void discardGradientResources();
    /// The colour map surfaces the frame builder holds, one per gradient layer drawn.
    std::vector<SurfaceRef> gradientSurfaces() const;
    /// A sampled 2D BGRA8 surface holding `source`'s pixels, cached by `source` identity and size.
    SurfaceRef colorMapSurface(
        const std::shared_ptr<const ImageSource> &source,
        const std::function<SurfaceRef(uint32_t, uint32_t, std::span<const uint8_t>)> &createSurface
    );
    /// Forgets cached colour-map surfaces whose `ImageSource` is no longer held alive.
    void collectColorMapResources();
    /// Drops every cached colour-map surface; the next frame uploads them again.
    void discardColorMapResources();
    /// The colour-map surfaces currently retained by the frame builder.
    std::vector<SurfaceRef> colorMapSurfaces() const;

    // MARK: Layer diagnostics

    /// Whether `diagnostic` has not been reported for `layer` yet; marks it reported.
    bool shouldReportLayerDiagnostic(const std::shared_ptr<Layer> &layer, unsigned diagnostic);
    /// Reports `message` for `layer` once while it stays in the tree.
    void reportOnceForLayer(const std::shared_ptr<Layer> &layer, unsigned diagnostic, const std::string &message);
    /// Lets `diagnostic` be reported for `layer` again (its condition ended).
    void clearLayerDiagnostic(const std::shared_ptr<Layer> &layer, unsigned diagnostic);
    /// Forgets the diagnostics of layers that are gone.
    void pruneLayerDiagnostics();

    // MARK: Scene preparation

    /// Layers drawn at an opacity at or below this are culled (`SceneSnapshot::updateComposition`).
    void setOpacityCullThreshold(double threshold) { opacityCullThreshold_ = threshold; }
    double opacityCullThreshold() const { return opacityCullThreshold_; }
    /// Whether the raster cache admits subtrees.
    void setRasterCaching(bool enabled) {
        rasterCacheEnabled_ = enabled;
    }

    /// The frame's geometry for `root` at `renderScale`: the scene's incremental layer pass, each
    /// layer's content prepared by the backend, the layers' frame bounds, and the backdrop growth
    /// diagnostic.
    void prepareFrameGeometry(const std::shared_ptr<Layer> &root, const RenderTree *tree, double renderScale, FrameBuildBackend &backend);
    /// The scene's composition and its filter bindings, reporting a source without an instance.
    void buildSceneComposition();
    /// The raster cache's state for the frame: entries of layers gone from the scene dropped, and
    /// unsupported layers and layers drawn from a standalone surface excluded.
    void prepareRasterCache(FrameBuildBackend &backend);

    // MARK: Raster cache

    /// The cached subtree rasters.
    RasterCache<RenderContent> &rasterCache() { return rasterCache_; }
    /// Reuses node `node`'s cached raster in `context`: when the node rasters offscreen, the cache
    /// admits it and holds a raster of its revision, raster rect, scale, routing and (when it reads
    /// the target's grid) placement, the cached raster composited with the layer's color becomes the
    /// node's result. Counts the hit or the miss's reason; returns the unclipped cached raster, or
    /// null when there is nothing to reuse.
    std::shared_ptr<RenderContent> reuseRaster(size_t node, const RenderContext &context);
    /// Stores `result`, node `node`'s raster rendered at `scale` and placed by `placement`, when the
    /// cache admits it: an eligible node whose layer's revision is the one admitted, a Ready result
    /// that is no SDF effect and has a surface, which the backend takes out of its pool.
    void rememberRaster(
        const std::shared_ptr<RenderContent> &result,
        size_t node,
        const RasterRect &raster,
        double scale,
        const ContextMapping &placement,
        FrameTraversalBackend &backend
    );

    // MARK: Contents and atlases

    /// The contents' storage: atlases, invalidations and what each content is drawn from.
    ContentAtlases &contentAtlases() { return contentAtlases_; }
    /// `false` draws every content from a raster, none from a solid fill (`IPR_SOLID_FILLS=0`).
    void setSolidFillsEnabled(bool enabled) { solidFillsEnabled_ = enabled; }
    /// Prepares `layer`'s content at `renderScale` into `prepared` and returns its content bounds in
    /// its layer space: an SDF layer's or output reference's own bounds (`intrinsicContentBounds`),
    /// else its rasterizer's: drawn from a solid fill when it is one color, otherwise from a raster;
    /// the null rect when no rasterizer draws a drawable size.
    ProjectionBounds prepareContent(const std::shared_ptr<Layer> &layer, double renderScale, ContentBackend &backend, PreparedContent &prepared) const;
    /// The frame's prepared contents, by node.
    const std::vector<PreparedContent> &preparedContents() const { return preparedContents_; }
    /// Resolves standalone surfaces in the target spaces rendering uses (an image only where it is
    /// sampled trilinearly, a 1 × 1 target for a transformed unmapped image), shares an image's
    /// mipmapped surface with its other trilinear uses, and admits every other drawn content to the
    /// atlases.
    void prepareContentResources(const RenderContext &root, ContentBackend &backend);
    /// The raster region each admitted content is drawn by, from the contexts and clips that draw it.
    void collectContentRegions(ContentBackend &backend);
    /// The atlases brought up to date for the frame (`ContentAtlases::update`).
    void updateAtlases(const RenderContext &root, ContentBackend &backend);
    /// What node `node`'s own content is drawn from this frame.
    LayerContentSource contentSource(size_t node, ContentBackend &backend);
    /// Whether `layer` draws from a standalone surface this frame, which the raster cache does not cache.
    bool hasStandaloneSurface(const std::shared_ptr<Layer> &layer) {
        return contentAtlases_.standaloneSurfaces().contains(layer);
    }

    // MARK: Filter chains

    /// The inputs of one filter application of `layer`'s `filter` over `result` in `context`: each
    /// source the filter names, bound to it this frame, placed in `context`'s target. Sets `failed`
    /// when a source is not validly bound or failed to render; a source that drew nothing is left out.
    FilterInputs inputsForFilter(
        const std::shared_ptr<Filter> &filter,
        const std::shared_ptr<Layer> &layer,
        const std::shared_ptr<RenderContent> &result,
        bool &failed,
        const RenderContext &context
    ) const;
    /// Whether the result of `node`'s layer is composited by its entry and nothing else reads it as
    /// pixels: not projected, not consumed by another layer's filter or output.
    bool compositesFilterResultOnly(size_t node) const;
    std::shared_ptr<RenderContent> emitColorMatrix(
        const FilterChainNode &node,
        const std::shared_ptr<Layer> &layer,
        const std::shared_ptr<RenderContent> &input,
        FilterChainBackend &backend,
        bool inPlace
    );
    std::shared_ptr<RenderContent> renderFilterNodes(
        const FilterChain &chain,
        const std::shared_ptr<Layer> &layer,
        std::shared_ptr<RenderContent> result,
        FilterChainBackend &backend,
        Point chainOrigin = {},
        bool destination = false,
        BackdropFiltering *backdrop = nullptr
    );
    void prepareSourceSurfaces(const ContentList &contents, const CaptureTarget &capture, double renderScale);

    /// The color node `node`'s layer output carries: the layer's opacity, and the fold's color where
    /// the subtree did not take it (`foldsIntoSubtree`), as its composite applies them.
    FoldedColor layerOutputColor(size_t node) const;
    /// Publishes node `node`'s `result` in `context` to the layer outputs that use it
    /// (`publishOutput` with the layer's output color), copying pixels through `copy`.
    void publishLayerOutput(size_t node, const std::shared_ptr<RenderContent> &result, const RenderContext &context, const OutputCopier &copy);
    /// A barrier entry for node `node`'s layer (`barrierForLayer`) with the group's color: its
    /// `effectiveOpacity` and the inherited tint, and the fold's color where the subtree does not take
    /// it.
    std::shared_ptr<RenderContent> barrierEntry(
        size_t node,
        bool capturesBackdrop,
        const ContentList &children,
        const RenderContext &childContext,
        const RasterRect &raster,
        double effectiveOpacity,
        const RenderContext &context
    ) const;
    /// An offscreen layer's entries: its raster (an SDF layer's field and effect, a portal's or output
    /// reference's field passed through, a barrier for a group drawn at composite time, the shared
    /// transparent surface for nothing to draw, or its subtree drawn into a surface of its own, read
    /// by its own captures when it isolates), its filter chain run over it, its result published to
    /// layer outputs and offered to the raster cache, composited with the layer's color, cropped and
    /// clipped to its rounded bounds.
    ContentList renderOffscreenLayer(size_t node, double effectiveOpacity, const RenderContext &context, FrameTraversalBackend &backend);

    // MARK: Masks

    /// The context `node`'s mask is laid out in (`CompositionNode::mask`): the layer's raster context
    /// The mask draws in layer coordinates, with its own state and neutral inherited color.
    std::shared_ptr<RenderContext> maskContextForLayer(size_t node, const RenderContext &layerContext) const;
    /// Takes the entries `node`'s mask drew in its mask context; empty without a mask.
    ContentList takeMaskContents(size_t node);
    /// The mask surface of a masked layer drawn over `coverage` (the part of the raster, in the raster's
    /// points of `rasterContext`, its entry can cover): `maskContents` drawn into a pooled surface over
    /// their extent within `coverage` (`layerMaskPixelBounds`). Returns the surface's entry in the
    /// raster's points (null for a mask that draws nothing there), and sets `failed` when allocation fails.
    std::shared_ptr<RenderContent> drawLayerMask(
        size_t node,
        const ContentList &maskContents,
        const RenderContext &rasterContext,
        const Rect &coverage,
        const std::function<std::unique_ptr<RasterExecution>(const RenderContext &)> &execution,
        bool &failed
    );
    /// Whether a consumed entry's pooled mask surface returns to the pool once the pass that read it has
    /// been recorded: not when a filter source the frame still reads samples it.
    bool releasesConsumedMask(const RenderContent &content) const;
    /// Whether the pooled mask surface `surface` returns to the pool once read: no filter source the frame
    /// still reads samples it.
    bool releasesMaskSurface(const SurfaceRef &surface) const;

    /// A masked layer's mask taken off what the layer drew in its own space, so that it combines after the
    /// layer's transform and outside its mesh (`splitLayerMask`, `combineSplitLayerMask`).
    struct SplitLayerMask {
        /// The mask surface's entry, in the points of the entries it was taken from; null for a mask that draws
        /// nothing there.
        std::shared_ptr<RenderContent> mask;
        bool inverts = false;
        /// A masked group drawn later in a list (`DeferredGroup::deferredMask`), whose mask is taken once it is
        /// drawn (`takeDeferredGroupMask`).
        std::shared_ptr<DeferredGroup> group;
    };
    /// Combines a masked layer's image with its mask after the layer's transform (the mask draws
    /// through the layer's transform, not its mesh, and combines in destination space). When every
    /// drawing entry carries `layer`'s mask (or is its deferred masked group), detaches the mask so
    /// entries draw unmasked and recombine after transform/mesh. Returns none when an unmasked entry
    /// (such as a separate image shadow) keeps the mask in local space.
    std::optional<SplitLayerMask> splitLayerMask(ContentList &contents, const Layer *layer) const;
    /// Takes the mask a deferred group left once its list was drawn, moved by `origin` into the entries' points.
    void takeDeferredGroupMask(SplitLayerMask &split, const Point &origin) const;
    /// Combines `split`'s mask with `drawn`, what the projection or the mesh drew in the target: the mask is
    /// drawn into the target's space by `projectMask` (through the layer's transform) and applied to each entry
    /// (`applyLayerMask`). The mask surface in the layer's space returns to the pool once read.
    ContentList combineSplitLayerMask(
        ContentList drawn,
        const SplitLayerMask &split,
        const std::function<ContentList(const std::shared_ptr<RenderContent> &)> &projectMask,
        ProjectionBackend &backend,
        const RenderContext &context
    );

    // MARK: Draw lists

    /// `false` draws every composite as one general instance (`CompositeBatcher`).
    void setCompositeVariantsEnabled(bool enabled) { compositeVariantsEnabled_ = enabled; }

    /// Draws a list into its target in runs separated by barriers: the first run clears the target
    /// unless it loads it, later runs load it; source surfaces are settled before any read;
    /// occluded entries are skipped; backdrop members whose group keeps its buffer are drawn before
    /// the target's pass opens (early retention, within 32 MiB); a referenced output, a corner-masked
    /// group and every group that neither composites in place nor draws up in the pass end the run
    /// (a frame-target segment); a local raster's captures read an accumulated copy of the target
    /// beneath it; a backdrop group is captured right before its first member. The last pass ends
    /// and the consumed surfaces return, or stays open for the caller (`keptPassReleases`).
    void drawList(const DrawListRequest &request, DrawListBackend &backend);

    /// Whether a consumed entry's pooled surface returns to the pool once the pass that read it has
    /// been recorded: not an SDF effect (drawn again), and not a filter source the frame still reads.
    bool releasesConsumedSurface(const RenderContent &content) const;

    // MARK: SDF

    /// The SDF element groups' shared states and the context's surface cache of retained fields.
    SDFStates &sdfStates() { return sdfStates_; }
    SurfaceCache &sdfSurfaceCache() { return sdfSurfaceCache_; }
    /// `IPR_SDF_CACHE=0` turns retained fields off; `IPR_SDF_INTERFRAME_CACHE=0` drops the states'
    /// memory between frames.
    void setSDFCacheEnabled(bool enabled) { sdfCacheEnabled_ = enabled; }
    void setSDFInterframeCacheEnabled(bool enabled) { sdfInterframeCacheEnabled_ = enabled; }
    /// Starts the frame's SDF states,
    /// for a destination of `drawablePixelSize` at `renderScale`.
    void prepareSDFStates(const Size &drawablePixelSize, double renderScale, FrameBuildBackend &backend);
    /// An SDF layer's result in `context` (`renderSDFLayer`): its field (an inlined element, the field
    /// surface, its Gaussian blur, or the element group's retained surface) and its effect, drawn in the
    /// destination or into a surface of its own; null when nothing is drawn, a failed entry when a
    /// resource is missing.
    std::shared_ptr<RenderContent> renderSDFLayer(size_t node, const RenderContext &context, RasterExecution &execution);

    // MARK: Corner masks

    /// A rounded bounds clip over a layer's entries (`contents`, its background between
    /// `backgroundBegin` and `backgroundEnd`). A direct layer's corner-mask bracket masks every corner
    /// `MaskCorners::begin` does not skip, its entries clipped to the rectangular raster bounds; a
    /// container IPR routes in place beside a destination reader masks only the corners two or more
    /// entries reach and clips each entry elsewhere; a container whose parts carry the rounded shape
    /// takes no bracket. A masked group becomes one corner-mask entry; no surface holds it.
    ContentList clipEntriesToRoundedBounds(
        size_t node,
        ContentList contents,
        size_t backgroundBegin,
        size_t backgroundEnd,
        const RenderContext &context,
        bool programmableBlending
    );
    /// Draws a corner-masked group: the captures saved,
    /// aliased to the pass's auxiliary attachment when the children draw within the pass, or copied into
    /// a packed surface; the children drawn in place; finish's restore quads. A destination that
    /// cannot be sampled, or a transform begin does not take, draws the children clipped per entry.
    void drawCornerMaskedGroup(
        const std::shared_ptr<RenderContent> &content,
        const DrawListRequest &list,
        DrawListBackend &backend,
        ContentList &consumed
    );

    // MARK: Backdrops, groups and retained buffers

    ContentList renderBackdropLayer(size_t node, double effectiveOpacity, const RenderContext &context, FrameTraversalBackend &backend);
    /// Whether `group` draws a vibrant colour matrix without `backdropAware` over its coverage: it
    /// maps the destination of the list it is drawn in, captured there, not the backdrop beneath it.
    bool readsLocalDestination(const DeferredGroup &group) const;
    /// Whether `group` draws a backdrop-aware vibrant colour matrix over its coverage: its capture
    /// accumulates the list's own draws over the target beneath it, wherever the list draws.
    bool readsBackdropThroughSurfaces(const DeferredGroup &group) const;
    /// Tight bounds in the enclosing draw list's points for a backdrop group whose only own filter is a
    /// coverage-masked vibrant colour matrix (`drawsVibrantCoverage`), outside which its output is zero;
    /// none when the group draws anything outside its coverage.
    std::optional<Rect> vibrantCoverageBoundsInList(const DeferredGroup &group) const;
    /// The buffer of the backdrop group `member` draws from (its state's group in this update,
    /// `BackdropLayer::update`), captured for this renderer; null without one.
    BackdropBuffer *backdropBuffer(const DeferredGroup &member) const;
    /// Whether a backdrop member filters the destination in place instead of into a separate buffer:
    /// its item is in place and the backend draws its filter reading the destination directly.
    bool filtersBackdropInPlace(const DeferredGroup &member) const;
    /// Whether a single-member in-place backdrop group can sample its capture surface directly
    /// without copying it into a separate backdrop buffer first.
    bool canSampleCaptureDirectly(const DeferredGroup &member) const;
    /// Whether `member` draws up from a buffer already captured this frame into the destination's open pass:
    /// its group was captured, it runs no filter of its own, draws no sublayer and composites source-over.
    bool drawsUpInPass(const DeferredGroup &member) const;
    /// Whether `member`'s group draws this frame from the buffer it kept, capturing nothing: a state
    /// that is not due, or a finalized group that no damage reached.
    bool backdropGroupKeepsBuffer(const DeferredGroup &member) const;
    /// Whether `captureBackdrop` will copy from the capture target when `member` is reached.
    bool backdropGroupNeedsCapture(const DeferredGroup &member) const;
    /// The texel bounds of `capture.surface` that `captureBackdrop` reads for `member`, outset by the
    /// copy filter's tap footprint; none when `backdropCaptureGeometry` produces nothing to copy.
    std::optional<PixelBounds> backdropCaptureReadBounds(
        const DeferredGroup &member,
        const CaptureTarget &capture,
        double renderScale
    ) const;
    void captureBackdrop(const DeferredGroup &member, const CaptureTarget &capture, DrawListBackend &backend);
    /// Draws a group whose barrier the composite reached: a projected group through its projection; a
    /// backdrop composited in place into the open pass, or drawn up from its group's buffer (in the open
    /// pass, or with its sublayers into a raster of its own); any other group's children into a surface
    /// of its own. Then its filter chain, its output published, and the entry compositing it at its
    /// raster rect; null when nothing is drawn, or when the result is `target` itself. With
    /// `allowsTargetComposition` the group may draw into the open pass.
    std::shared_ptr<RenderContent> drawDeferredGroup(
        const std::shared_ptr<DeferredGroup> &group,
        const CaptureTarget *capture,
        const SurfaceRef &target,
        bool allowsTargetComposition,
        DrawListBackend &backend
    );
    /// The end of a frame for the backdrop buffers it captured: a buffer that is not persistent lets go
    /// of its surfaces, which the pool's frame end takes back (`captureBackdrop` refuses a buffer of an
    /// earlier frame unless it is persistent).
    void releaseBackdropBuffers();
    /// Drops every group buffer this renderer captured, so each group captures again on purge or
    /// after a failed frame.
    void discardBackdropBuffers();

    // MARK: Frames

    FrameBuildResult buildFrame(const RenderContext &root, const SurfaceRef &drawable, FrameBuildBackend &backend);

private:
    SceneSnapshot &scene_;
    FrameRecorder *recorder_ = nullptr;
    std::shared_ptr<void> rendererIdentity_;
    std::vector<LayerFrameBounds> layerBounds_;
    std::vector<std::shared_ptr<RenderContext>> contexts_;
    std::vector<ContentList> results_;
    std::vector<std::shared_ptr<RenderContent>> cachedRasters_;
    std::vector<std::shared_ptr<RenderContent>> cachedProjectionBases_;
    std::unordered_set<std::shared_ptr<Layer>> unsupportedLayers_;
    bool compositeVariantsEnabled_ = true;
    uint64_t dependencyBuildsReported_ = 0;
    std::unordered_map<size_t, std::shared_ptr<RenderContent>> sourceResults_;
    /// The rendered subtree of each node that draws a vibrant colour matrix over its coverage, in
    /// the node's raster space (`renderBackdropLayer`); its filter reads it as `FilterInputs::coverage`.
    std::unordered_map<size_t, std::shared_ptr<RenderContent>> vibrantCoverage_;
    DiagnosticGate contentWindowGate_;
    FilterBindings filterBindings_;
    double maximumTextureDimension_ = 8192;
    std::map<std::weak_ptr<LayerOutput>, PublishedOutput, std::owner_less<std::weak_ptr<LayerOutput>>> outputs_;
    uint64_t outputFrame_ = 0;
    std::map<std::weak_ptr<Layer>, unsigned, std::owner_less<std::weak_ptr<Layer>>> reportedLayerDiagnostics_;
    double opacityCullThreshold_ = 0;
    bool rasterCacheEnabled_ = true;
    /// The source surface settled for each backdrop instance this frame (`prepareSourceSurfaces`): an
    /// instance reached by an enclosing list's walk keeps it when its own list, or a projected replay's
    /// rebuilt list, is drawn.
    std::unordered_map<size_t, Size> frameSourceSurfaces_;
    RasterCache<RenderContent> rasterCache_;
    uint64_t backdropRasterVersion_ = 0;
    ShadowCache shadowCache_;
    std::map<std::weak_ptr<const PathShadowRaster>, PathShadowSurfaces, std::owner_less<std::weak_ptr<const PathShadowRaster>>> shadowSurfaces_;
    SurfaceRef shadowLookup_;
    DiagnosticGate shadowDiagnostics_;
    /// Each gradient layer's colour map and the surface holding it, at the map revision they were made for.
    struct GradientColorMapSurface {
        uint64_t revision = 0;
        std::shared_ptr<const GradientColorMap> map;
        SurfaceRef surface;
        uint64_t drawRevision = 0;
        std::shared_ptr<const GradientDraw> draw;
    };
    std::map<std::weak_ptr<const Layer>, GradientColorMapSurface, std::owner_less<std::weak_ptr<const Layer>>> gradientMaps_;
    DiagnosticGate gradientDiagnostics_;
    /// Each sampled colour-map image source and the 2D BGRA8 surface holding it.
    struct ColorMapSurface {
        uint32_t width = 0;
        uint32_t height = 0;
        SurfaceRef surface;
    };
    std::map<std::weak_ptr<const ImageSource>, ColorMapSurface, std::owner_less<std::weak_ptr<const ImageSource>>> colorMaps_;
    DiagnosticGate colorMapDiagnostics_;
    /// Each layer's encoded content surface this frame (`prepareEncodedContent`): the surface, the texels
    /// its task drew and the colour-matrix draw its entry composites through (`encodedContentColorMatrix`).
    struct EncodedContentSurface {
        SurfaceRef surface;
        uint32_t width = 0;
        uint32_t height = 0;
        std::shared_ptr<const ColorMatrixDraw> colorMatrixDraw;
    };
    std::unordered_map<const Layer *, EncodedContentSurface> encodedContents_;
    DiagnosticGate encodedContentGate_;
    ContentAtlases contentAtlases_;
    std::vector<PreparedContent> preparedContents_;
    bool hasEncodedContent_ = false;
    bool solidFillsEnabled_ = true;
    /// A corner mask this frame draws into the frame's own target, which then copies the drawable.
    bool cornerMasksReadFrameTarget_ = false;

    // The retained frame target and the damage a frame redraws there (FrameBuild.cpp).
    /// The frame target holds the last built frame whole (`retainedFrameGeneration_`, `retainedFrameExtent_`).
    bool retainedFrameValid_ = false;
    uint64_t retainedFrameGeneration_ = 0;
    PixelBounds retainedFrameExtent_{};
    std::optional<PixelBounds> drawClip_;
    /// Nodes the frame does not draw: outside the drawn region and read by nothing else.
    std::vector<bool> culledNodes_;
    /// The drawn region of a frame that redraws its damage: the damage's bounding box, grown by the
    /// visible regions of the backdrop groups that capture again this frame (which read the target
    /// beneath them as this frame draws it), within the frame. Nothing when the frame draws whole.
    std::optional<PixelBounds> damageDrawClip(const PixelBounds &extent) const;
    PixelBounds damageSurfaceClip(const PixelBounds &copyClip, const PixelBounds &extent, double renderScale) const;
    /// Marks the nodes outside `clip` that no other node reads (`culledNodes_`).
    void cullNodesOutside(PixelBounds clip);
    /// Clears composition contexts (and marks `culledNodes_` when active) for nodes that neither
    /// contribute to the root nor feed any live consumer this frame.
    void pruneUnconsumedContexts();
    SDFStates sdfStates_;
    SurfaceCache sdfSurfaceCache_;

    struct RetainedFieldDraw {
        SDFElementDraw element;
        uint32_t scissorWidth;
        uint32_t scissorHeight;
        std::weak_ptr<const Surface> surface;
    };

    std::vector<RetainedFieldDraw> retainedFieldDraws_;

    struct FrameSDFKey {
        const Layer *layer = nullptr;
        ContextMapping mapping{};
        double renderScale = 0;
        Size drawablePixelSize{};
        std::array<int32_t, 2> anchor{};
        bool drawsInDestination = false;
        bool retainsForOpacity = false;
        bool publishesOutput = false;
        bool readByFilter = false;
        DestinationPrecision precision{};

        bool operator==(const FrameSDFKey &) const = default;
    };

    struct FrameSDFEntry {
        FrameSDFKey key;
        std::shared_ptr<RenderContent> content;
        bool unclipped = false;
        PixelBounds outputPixels{};
    };

    struct FrameSDFFieldElement {
        bool subtraction = false;
        bool perCorner = false;
        std::array<double, 4> radii{};
        std::array<double, 4> gradientMatrix{};
        std::array<double, 2> halfSize{};
        std::array<double, 2> cornerBlend{};
        double ovalization = 0;
        double distanceScale = 1;
        std::array<Point, 3> globalCorners{};
    };

    struct FrameSDFFieldEntry {
        std::vector<FrameSDFFieldElement> elements;
        double smoothness = 0;
        double gaussianRadius = 0;
        double sigmaX = 0;
        double sigmaY = 0;
        double renderScale = 1;
        double absScaleX = 1;
        double absScaleY = 1;
        double outerDraw = 0;
        double innerDraw = 0;
        PixelBounds sourceGlobalBounds{};
        PixelBounds outputGlobalBounds{};
        SurfaceRef surface;
        Size renderedExtent{};
    };

    struct FrameSDFEffectEntry {
        const Layer *layer = nullptr;
        const void *fieldSurface = nullptr;
        Rect inputFrame{};
        Rect atlasRect{};
        Rect sampleRect{};
        uint32_t outputWidth = 0;
        uint32_t outputHeight = 0;
        double renderScale = 1;
        bool normalizesDistance = false;
        bool retainsForOpacity = false;
        DestinationPrecision precision{};
        SurfaceRef output;
    };

    struct SharedOffscreenResult {
        bool recorded = false;
        bool failed = false;
        RasterRect raster{};
        std::shared_ptr<RenderContent> result;
    };

    std::vector<FrameSDFEntry> frameSDFCache_;
    std::vector<FrameSDFFieldEntry> frameSDFFieldCache_;
    std::vector<FrameSDFEffectEntry> frameSDFEffectCache_;
    std::vector<SurfaceRef> frameOwnedSDFSurfaces_;
    bool hasMultipleSDFLayers_ = false;
    std::vector<size_t> sharedOffscreenSource_;
    std::vector<bool> hasSharedOffscreenConsumers_;
    std::vector<SharedOffscreenResult> sharedOffscreenResults_;

    void releaseFrameSDFSurfaces(FrameBuildBackend &backend);

    SurfaceRef
    drawRetainedField(SDFFieldDraw draw, const PixelBounds &allocation, RasterExecution &execution);
    bool sdfCacheEnabled_ = true;
    bool sdfInterframeCacheEnabled_ = true;
    const void *backdropTarget_ = nullptr;
    uint32_t localClusterDepth_ = 0;

    std::optional<SDFElementGroupNode> sdfElementGroupNode(size_t node, std::optional<SDFPadding> &padding);
    /// `field`'s elements drawn into a new pooled field surface the size of `context`'s drawable
    /// (`sdfFieldDraw`); null when it cannot be allocated or drawn.
    SurfaceRef drawFieldSurface(const SDFField &field, const SDFLayer &layer, const RenderContext &context, RasterExecution &execution);
    SurfaceRef blurredField(
        const SurfaceRef &field,
        const SDFField &sdf,
        double gaussianRadius,
        const RenderContext &context,
        std::array<uint32_t, 4> &pixels,
        RasterExecution &execution
    );
    DiagnosticGate cornerMaskAliasGate_;
    /// A Gaussian blur that cannot run (`drawGaussianBlur`).
    DiagnosticGate gaussianBlurGate_;
    /// A variable blur that cannot run (`drawVariableBlur`).
    DiagnosticGate variableBlurGate_;
    /// A glass background or foreground that cannot run (`drawGlassBackground`, `drawGlassForeground`).
    DiagnosticGate glassBackgroundGate_;
    DiagnosticGate glassForegroundGate_;
    /// A pointwise filter that cannot run (`drawPointwiseFilter`), one gate per kind.
    std::array<DiagnosticGate, kPointwiseFilterKindCount> pointwiseFilterGates_;

    struct PreparedCornerMaskGroup {
        std::shared_ptr<Layer> layer;
        const DeferredGroup *group = nullptr;
        MaskCorners masks{};
        std::vector<CornerMaskSave> saves;
        uint64_t savedPixels = 0;
        CornerMaskDraw restoreDraw;
        PixelBounds cornerBounds{};
        SurfaceRef saved;
    };

    std::optional<PreparedCornerMaskGroup> prepareBatchableCornerMaskGroup(
        const DeferredGroup &group,
        const DrawListRequest &list,
        DrawListBackend &backend
    );

    void executeCornerMaskedBatch(
        std::vector<PreparedCornerMaskGroup> &batch,
        const DrawListRequest &list,
        DrawListBackend &backend,
        ContentList &consumed
    );

    struct PreparedVibrantGroup {
        size_t listIndex = 0;
        std::shared_ptr<RenderContent> sourceEntry;
        std::shared_ptr<Layer> layer;
        const DeferredGroup *group = nullptr;
        PointwiseFilterDraw draw;
        uint32_t slotWidth = 0;
        uint32_t slotHeight = 0;
        std::optional<PixelBounds> readBounds;
        std::optional<PixelBounds> writeBounds;
    };

    std::optional<PreparedVibrantGroup> prepareBatchableVibrantGroup(
        size_t listIndex,
        const std::shared_ptr<RenderContent> &sourceEntry,
        const DeferredGroup &group,
        const CaptureTarget &capture,
        const std::optional<PixelBounds> &readBounds,
        const std::optional<PixelBounds> &writeBounds,
        double renderScale
    );

    bool executeVibrantBatch(
        std::vector<PreparedVibrantGroup> &batch,
        DrawListBackend &backend,
        ContentList &outputs,
        ContentList &consumed
    );

    struct PreparedMaterialBlurGroup {
        size_t listIndex = 0;
        std::shared_ptr<RenderContent> sourceEntry;
        std::shared_ptr<Layer> layer;
        const DeferredGroup *group = nullptr;
        BatchedMaterialBlurItem item;
        Point chainOrigin{};
        double chainRenderScale = 1.0;
        PixelBounds bufferRect{};
        float finalScale = 1.0f;
        Size sourceSurfaceSize{};
        size_t filterApplicationCount = 0;
    };

    std::optional<PreparedMaterialBlurGroup> prepareBatchableMaterialBlurGroup(
        size_t listIndex,
        const std::shared_ptr<RenderContent> &sourceEntry,
        const DeferredGroup &group,
        const CaptureTarget &capture,
        double renderScale
    );

    bool executeMaterialBlurBatch(
        std::vector<PreparedMaterialBlurGroup> &batch,
        DrawListBackend &backend,
        ContentList &outputs,
        ContentList &consumed
    );

    void drawAliasedCornerMask(
        const MaskCorners &masks,
        const DeferredGroup &group,
        const DrawListRequest &list,
        DrawListBackend &backend,
        ContentList &consumed,
        const Rect &destinationClip,
        std::array<double, 2> targetSize
    );

    /// Records the prepared contents once the scene's layer pass is complete: a rebuilt table drops
    /// the nodes past its end; solid fills and rastered contents are listed for the frame.
    void contentsPrepared(bool reused, size_t count);
    void prepareStandaloneResources(size_t node, const std::shared_ptr<RenderContext> &context, ContentBackend &backend);
    /// Records the render task of `layer`'s encoded content (`EncodedContentDraw`) once per frame and
    /// makes its surface the layer's standalone surface; nothing is recorded for a content that draws no
    /// pixel, and a content whose task cannot be recorded draws as failed.
    void prepareEncodedContent(
        const std::shared_ptr<Layer> &layer,
        const std::shared_ptr<const EncodedContent> &content,
        const ContentHandle &handle,
        double renderScale,
        ContentBackend &backend
    );
    /// Node `node`'s content: the rasterizer its preparation found this frame, else the backend's
    /// lookup (a content of no drawable size is prepared without one).
    ContentHandle layerContent(size_t node, ContentBackend &backend) const {
        if (node < preparedContents_.size() && preparedContents_[node].content) {
            return preparedContents_[node].content;
        }
        return backend.contentForLayer(scene_.layers()[node]);
    }
};

} // namespace ipr::rendering
