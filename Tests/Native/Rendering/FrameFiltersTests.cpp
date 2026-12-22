//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/FrameBuilder.h"
#include "Rendering/SceneSnapshot.h"
#include "Rendering/SourceSurface.h"
#include "Scene/AlphaThresholdFilter.h"
#include "Scene/BlurFilter.h"
#include "Scene/DisplacementMapFilter.h"
#include "Scene/GlassBackgroundFilter.h"
#include "Scene/GlassForegroundFilter.h"
#include "Scene/LuminanceCurveMapFilter.h"
#include "Scene/OpacityPairFilter.h"
#include "Scene/SDFLayer.h"
#include "Scene/VariableBlurFilter.h"
#include "Support/SolidContents.h"
#include "Support/TestProjection.h"
#include "Support/TestShadows.h"
#include "Support/TestSupport.h"
#include <memory>
#include <string>
#include <vector>

using namespace ipr::rendering;
using ipr::Layer;
using ipr::Rect;

namespace {

/// Surfaces with a native object each, which nothing interprets.
struct Surfaces {
    SurfaceRegistry registry;
    /// The surface made last.
    SurfaceRef last;

    SurfaceRef make(size_t width, size_t height) {
        SurfaceDescription description;
        description.requestedWidth = description.allocatedWidth = width;
        description.requestedHeight = description.allocatedHeight = height;
        description.lifetime = SurfaceLifetime::frame;
        last = registry.add(description, std::make_shared<int>(0));
        return last;
    }
};

/// A chain's backend that records what it is asked: each filter writes a new surface, each matrix a
/// new surface or its input's, as `inPlace` says.
class RecordingChain : public RasterExecution {
public:
    RecordingChain(const ipr::RenderContext &context, Surfaces &surfaces, std::vector<std::string> &calls)
        : context_(context), surfaces_(surfaces), calls_(calls) {}
    bool programmable = true;
    std::vector<SurfaceRef> released;
    std::optional<ipr::rendering::BlurDraw> lastBlur;
    std::optional<ipr::rendering::VariableBlurDraw> lastVariableBlur;
    std::optional<ipr::rendering::PointwiseFilterDraw> lastPointwiseFilter;
    std::optional<ipr::rendering::GlassBackgroundFilterDraw> lastGlassBackground;
    std::optional<ipr::rendering::GlassForegroundFilterDraw> lastGlassForeground;
    /// The backdrop chain the list reads, for an input whose surface is `chainSource`.
    const ipr::rendering::BackdropChain *chain = nullptr;
    SurfaceRef chainSource;

    const ipr::RenderContext &context() const override { return context_; }
    std::optional<FilterOutput> applyFilter(const std::shared_ptr<ipr::Filter> &, const FilterInputs &inputs) override {
        calls_.push_back(std::string("filter") + (inputs.result ? "" : " without input"));
        return FilterOutput{surfaces_.make(64, 64), ipr::colorEncoding()};
    }
    std::optional<FilterOutput> drawColorMatrix(const FilterChainNode &, const RenderContent &input, bool inPlace) override {
        calls_.push_back(inPlace ? "matrix in place" : "matrix");
        return FilterOutput{inPlace ? input.surface : surfaces_.make(64, 64), ipr::colorEncoding()};
    }
    void releaseSurface(const SurfaceRef &surface) override {
        calls_.push_back("release");
        released.push_back(surface);
    }
    bool isPlaceholderSurface(const SurfaceRef &) const override { return false; }
    bool supportsProgrammableBlending() const override { return programmable; }
    SurfaceRef acquireRasterSurface() override {
        return surfaces_.make((size_t)context_.drawablePixelSize.width, (size_t)context_.drawablePixelSize.height);
    }
    void drawList(const ContentList &contents, const SurfaceRef &, const CaptureTarget *) override {
        calls_.push_back("draw " + std::to_string(contents.size()));
    }
    SurfaceRef copyOutput(const OutputCopy &) override { return nullptr; }
    SurfaceRef acquireFieldSurface(size_t, size_t) override { return nullptr; }
    SurfaceRef allocateRetainedFieldSurface(const ipr::rendering::PixelBounds &) override { return nullptr; }
    bool drawSDFField(const ipr::rendering::SDFFieldDraw &, const SurfaceRef &) override { return false; }
    ipr::DestinationPrecision destinationPrecision() const override {
        return ipr::DestinationPrecision::Unknown;
    }
    SurfaceRef prepareBlurSource(const RenderContent &, const ipr::rendering::PixelBounds &bounds) override {
        calls_.push_back("blur source");
        return surfaces_.make((size_t)bounds.width + 96, (size_t)bounds.height + 96);
    }
    ipr::rendering::BlurCapabilities blurCapabilities() const override {
        return {};
    }
    SurfaceRef drawBlur(const ipr::rendering::BlurDraw &blur) override {
        calls_.push_back("blur");
        lastBlur = blur;
        return surfaces_.make((size_t)blur.destinationBounds.width, (size_t)blur.destinationBounds.height);
    }
    SurfaceRef drawVariableBlur(const ipr::rendering::VariableBlurDraw &draw) override {
        calls_.push_back("variable blur");
        lastVariableBlur = draw;
        return surfaces_.make((size_t)context_.drawablePixelSize.width, (size_t)context_.drawablePixelSize.height);
    }
    SurfaceRef drawPointwiseFilter(const ipr::rendering::PointwiseFilterDraw &draw) override {
        calls_.push_back("pointwise filter");
        lastPointwiseFilter = draw;
        return surfaces_.make((size_t)context_.drawablePixelSize.width, (size_t)context_.drawablePixelSize.height);
    }
    const ipr::rendering::BackdropChain *backdropChainFor(const SurfaceRef &surface) const override {
        return surface && surface == chainSource ? chain : nullptr;
    }
    SurfaceRef drawGlassBackground(const ipr::rendering::GlassBackgroundFilterDraw &draw) override {
        calls_.push_back("glass background");
        lastGlassBackground = draw;
        return surfaces_.make((size_t)context_.drawablePixelSize.width, (size_t)context_.drawablePixelSize.height);
    }
    SurfaceRef drawGlassForeground(const ipr::rendering::GlassForegroundFilterDraw &draw) override {
        calls_.push_back("glass foreground");
        lastGlassForeground = draw;
        return surfaces_.make((size_t)context_.drawablePixelSize.width, (size_t)context_.drawablePixelSize.height);
    }
    SurfaceRef drawSDFEffect(
        const ipr::rendering::SDFEffectDraws &,
        const RenderContent &,
        const std::array<uint32_t, 4> &,
        const ipr::RenderContext &
    ) override {
        return nullptr;
    }

private:
    ipr::RenderContext context_;
    Surfaces &surfaces_;
    std::vector<std::string> &calls_;
};

ipr::RenderContext rasterContext() {
    ipr::RenderContext context;
    context.targetSize = {64, 64};
    context.drawablePixelSize = {64, 64};
    context.targetBounds = Rect{0, 0, 64, 64};
    context.frameMetrics = std::make_shared<ipr::FrameMetrics>();
    return context;
}

/// A layer's rendered raster, the chain's input, pooled as an offscreen raster is.
std::shared_ptr<RenderContent> raster(Surfaces &surfaces, const std::shared_ptr<Layer> &layer, const ipr::RenderContext &context) {
    return chainContentForLayer(layer, surfaces.make(64, 64), ipr::colorEncoding(), context, true);
}

FilterChainNode filterNode() {
    FilterChainNode node;
    auto blur = std::make_shared<ipr::BlurFilter>();
    blur->setRadius(4);
    node.filter = blur;
    return node;
}

FilterChainNode matrixNode(bool allowsInPlace) {
    FilterChainNode node;
    ipr::ColorMatrix matrix;
    matrix.m11 = 0.5f;
    node.colorMatrix = matrix;
    node.allowsInPlace = allowsInPlace;
    return node;
}

// Two Gaussian blurs run in order, in Core: each prepares its source, draws its sequence and returns
// the source; the first's output returns to the pool once the second replaces it, and the chain's
// input, which it does not own, never does.
void filtersRunInOrderAndReleaseIntermediates() {
    Surfaces surfaces;
    SceneSnapshot scene;
    FrameBuilder builder(scene);
    std::vector<std::string> calls;
    const auto context = rasterContext();
    RecordingChain chain(context, surfaces, calls);
    auto layer = std::make_shared<Layer>();
    const auto input = raster(surfaces, layer, context);
    const auto result = builder.renderFilterNodes({{filterNode(), filterNode()}}, layer, input, chain);
    CHECK((calls == std::vector<std::string>{"blur source", "blur", "release", "blur source", "blur", "release", "release"}));
    CHECK(chain.released.size() == 3);
    for (const auto &surface : chain.released) {
        CHECK(surface != input->surface);
    }
    // The second blur reads the first's output; the destination is the drawable on the target's grid.
    CHECK(chain.lastBlur && chain.lastBlur->destinationBounds == (ipr::rendering::PixelBounds{0, 0, 64, 64}));
    CHECK(chain.lastBlur && chain.lastBlur->sequence.outcome == ipr::rendering::BlurOutcome::upsample);
    CHECK(result && result->surface && result->surface != input->surface && result->pooled);
    CHECK(context.frameMetrics->filterApplications == 2);
    // The chain reads one source surface sized to the raster.
    CHECK(result->sourceSurfaceSize == sourceSurfaceSize(context.drawablePixelSize));
}

void variableBlurRunsInCore() {
    Surfaces surfaces;
    SceneSnapshot scene;
    FrameBuilder builder(scene);
    std::vector<std::string> calls;
    const auto context = rasterContext();
    RecordingChain chain(context, surfaces, calls);
    auto layer = std::make_shared<Layer>();
    const auto input = raster(surfaces, layer, context);
    auto blur = std::make_shared<ipr::VariableBlurFilter>();
    blur->setRadius(4);
    FilterChainNode node;
    node.filter = blur;
    auto transparent = builder.renderFilterNodes({{node}}, layer, input, chain);
    CHECK((calls == std::vector<std::string>{"variable blur"}));
    CHECK(chain.lastVariableBlur && chain.lastVariableBlur->transparent);
    CHECK(transparent && transparent->surface != input->surface);

    // A mask the frame has not drawn (no source for it in the inputs) still lays the chain out.
    blur->setMask(std::make_shared<Layer>());
    FilterInputs inputs;
    inputs.result = input;
    ipr::DiagnosticGate gate;
    const auto output = ipr::rendering::drawVariableBlur(*blur, inputs, chain, gate);
    CHECK(output && output->surface);
    CHECK(chain.lastVariableBlur && !chain.lastVariableBlur->transparent);
    const auto &draw = *chain.lastVariableBlur;
    CHECK(draw.hasMask && !draw.mask);
    CHECK(draw.chain.levels == 5 && !draw.chain.skipsBaseLevel);
    CHECK(draw.chain.originX == -32 && draw.chain.originY == -32);
    CHECK(draw.chain.fullWidth == 128 && draw.chain.fullHeight == 128);
    CHECK(draw.maxBlur == 8.0f);
    CHECK(context.frameMetrics->filterApplications == 1);
}

void variableBlurChainSkipsLevels() {
    ipr::rendering::VariableBlurChainRequest request;
    request.frameMaxX = 100;
    request.frameMaxY = 50;
    request.side = 100;
    request.largest = 10;
    request.smallest = 3;
    request.alignmentCap = ipr::rendering::kVariableBlurAlignmentLevels - 1;
    const auto chain = ipr::rendering::variableBlurChain(request);
    CHECK(chain && chain->levels == 6 && chain->skipsBaseLevel && chain->count() == 5);
    CHECK(chain && chain->originX == -32 && chain->originY == -32);
    CHECK(chain && chain->fullWidth == 192 && chain->fullHeight == 128);
    CHECK(chain && chain->width() == 96 && chain->height() == 64);
    request.smallest = 0.5;
    const auto full = ipr::rendering::variableBlurChain(request);
    CHECK(full && !full->skipsBaseLevel && full->count() == 6);
    request.largest = 0;
    CHECK(!ipr::rendering::variableBlurChain(request));
}

/// A shape surface's field over the raster context's 64 × 64 pixels.
std::shared_ptr<RenderContent> fieldContent(Surfaces &surfaces) {
    auto field = std::make_shared<RenderContent>();
    field->surface = surfaces.make(64, 64);
    field->frame = {0, 0, 64, 64};
    field->atlasRect = field->sampleRect = {0, 0, 1, 1};
    field->encoding = ipr::fieldEncoding();
    field->state = ipr::RenderState::Ready;
    return field;
}

// `GlassBackgroundFilter::render`'s source runs in Core: a chain laid out for the folded radii, the backdrop
// group's chain when the input is its buffer's output, the capture when no radius asks for a chain.
void glassBackgroundSelectsItsSource() {
    Surfaces surfaces;
    std::vector<std::string> calls;
    const auto context = rasterContext();
    RecordingChain chain(context, surfaces, calls);
    auto layer = std::make_shared<Layer>();
    const auto input = raster(surfaces, layer, context);
    auto shape = std::make_shared<ipr::SDFLayer>();
    auto glass = std::make_shared<ipr::GlassBackgroundFilter>();
    glass->setShape(shape);
    auto in = glass->inputs();
    in.blurRadius = 4;
    in.blurOpacity0 = in.blurOpacity1 = in.blurOpacity2 = in.blurOpacity3 = 1;
    in.bleedOpacity = 0;
    in.shadowOpacity = 0;
    in.blurFillDarkenOpacity = in.blurFillLightenOpacity = in.blurFillNormalOpacity = 0;
    glass->setInputs(in);
    FilterInputs inputs;
    inputs.result = input;
    inputs.setSource(fieldContent(surfaces), shape);
    ipr::DiagnosticGate gate;

    // Radii of 4 pixels: five levels, base level skipped (sigma = 8 px >= level 1), aligned to 32.
    CHECK(ipr::rendering::drawGlassBackground(*glass, inputs, chain, gate).has_value());
    CHECK(chain.lastGlassBackground.has_value());
    if (chain.lastGlassBackground) {
        const auto &draw = *chain.lastGlassBackground;
        CHECK(!draw.sdf && !draw.groupChain && draw.chain && draw.chainRenderScale == 1);
        CHECK(draw.chain && draw.chain->levels == 5 && draw.chain->skipsBaseLevel);
        CHECK(draw.chain && draw.chain->originX == -32 && draw.chain->width() == 64);
        CHECK(draw.geometry.sourceMap[0] == 0.5f / 64.0f);
        CHECK(draw.geometry.sourceMap[2] == 32.0f * (0.5f / 64.0f));
        CHECK((draw.geometry.sourceClamp == std::array<float, 4>{0, 0, 1, 1}));
        CHECK(draw.glass.params.outerAndBlur[3] > 0);
    }

    // The input is the backdrop group's buffer output: its chain is read, none is built.
    ipr::rendering::BackdropChain group;
    group.origin = {5, 7};
    group.size = {40, 30};
    chain.chain = &group;
    chain.chainSource = input->surface;
    CHECK(ipr::rendering::drawGlassBackground(*glass, inputs, chain, gate).has_value());
    if (chain.lastGlassBackground) {
        const auto &draw = *chain.lastGlassBackground;
        CHECK(draw.groupChain == &group && !draw.chain);
        CHECK(draw.geometry.sourceMap[0] == 1.0f / 40.0f && draw.geometry.sourceMap[2] == 5.0f * (1.0f / 40.0f));
    }
    chain.chain = nullptr;

    // No radius: the capture is read, kept half a texel inside it.
    in.blurRadius = 0;
    glass->setInputs(in);
    CHECK(ipr::rendering::drawGlassBackground(*glass, inputs, chain, gate).has_value());
    if (chain.lastGlassBackground) {
        const auto &draw = *chain.lastGlassBackground;
        CHECK(!draw.groupChain && !draw.chain);
        CHECK(draw.geometry.sourceMap[0] == 1.0f / 64.0f && draw.geometry.sourceMap[2] == 0);
        CHECK(draw.geometry.sourceClamp[0] == 0.5f / 64.0f && draw.geometry.sourceClamp[2] == 1 - 0.5f / 64.0f);
        CHECK(draw.geometry.shapeMap[0] == 1.0f / 64.0f);
    }

    // Without the shape's field nothing is drawn.
    inputs.setSource(nullptr, shape);
    CHECK(!ipr::rendering::drawGlassBackground(*glass, inputs, chain, gate).has_value());
    CHECK((calls == std::vector<std::string>{"glass background", "glass background", "glass background"}));
}

// `GlassForegroundFilter::render` in Core: the source surface's coordinate over the modeled surface and the
// shape surface's draw over the input's rectangle.
void glassForegroundMapsItsSourceSurface() {
    Surfaces surfaces;
    std::vector<std::string> calls;
    const auto context = rasterContext();
    RecordingChain chain(context, surfaces, calls);
    auto layer = std::make_shared<Layer>();
    const auto input = raster(surfaces, layer, context);
    auto shape = std::make_shared<ipr::SDFLayer>();
    ipr::GlassForegroundFilter glass;
    glass.setShape(shape);
    FilterInputs inputs;
    inputs.result = input;
    inputs.setSource(fieldContent(surfaces), shape);
    ipr::DiagnosticGate gate;
    CHECK(ipr::rendering::drawGlassForeground(glass, inputs, chain, gate).has_value());
    CHECK(chain.lastGlassForeground.has_value());
    if (chain.lastGlassForeground) {
        const auto &draw = *chain.lastGlassForeground;
        CHECK(!draw.sdf);
        CHECK((draw.geometry.quad == std::array<float, 4>{0, 0, 64, 64}));
        CHECK((draw.geometry.sourceTextureMap == std::array<float, 4>{1, 1, 0, 0}));
        CHECK(draw.geometry.sourceMap[0] == 1.0f / 64.0f);
    }
}

void colorFilterReportsTransparentPadding() {
    Surfaces surfaces;
    std::vector<std::string> calls;
    auto context = rasterContext();
    RecordingChain chain(context, surfaces, calls);
    auto input = raster(surfaces, std::make_shared<Layer>(), context);
    FilterInputs inputs;
    inputs.result = input;
    ipr::DiagnosticGate gate;
    ipr::LuminanceCurveMapFilter curve({0.1, 0.4, 0.8, 0.95}, 0.65);
    FilterChainNode matrix;
    matrix.colorMatrix = ipr::ColorMatrix::saturation(1.4f);
    const auto padded = [&] {
        const auto output = drawPointwiseFilter(curve, inputs, chain, gate, &matrix);
        return output && output->hasClearPadding;
    };
    CHECK(padded());
    input->frame.size.width += 1;
    CHECK(!padded());
    input->frame.size.width -= 1;
    matrix.colorMatrix->m45 = 0.4f;
    CHECK(!padded());
}

// The pointwise filters run in Core: their values and regions reach `drawPointwiseFilter`, an opacity pair of
// zero passes its input through without a draw, and an identity vibrant matrix is not composited in place.
void pointwiseFiltersRunInCore() {
    Surfaces surfaces;
    std::vector<std::string> calls;
    auto context = rasterContext();
    context.renderScale = 2;
    context.mapping.scaleX = 1.5;
    RecordingChain chain(context, surfaces, calls);
    auto layer = std::make_shared<Layer>();
    const auto input = raster(surfaces, layer, rasterContext());
    FilterInputs inputs;
    inputs.result = input;
    ipr::DiagnosticGate gate;

    ipr::AlphaThresholdFilter threshold;
    threshold.setColor({1, 0.5, 0, 0.5});
    threshold.setAmount(0.25);
    CHECK(ipr::rendering::drawPointwiseFilter(threshold, inputs, chain, gate).has_value());
    CHECK(chain.lastPointwiseFilter.has_value());
    if (chain.lastPointwiseFilter) {
        const auto *values = std::get_if<ipr::rendering::AlphaThresholdDraw>(&chain.lastPointwiseFilter->values);
        CHECK(values && (values->color == std::array<float, 4>{0.5f, 0.25f, 0, 0.5f}) && values->amount == 0.25f);
        CHECK(chain.lastPointwiseFilter->inputRegion.frameMaxPx[0] == 128 && !chain.lastPointwiseFilter->mipmappedSampling);
    }

    // The map's vectors span the render scale times the mapping's scale on each axis; an unbound map draws none.
    auto map = std::make_shared<Layer>();
    ipr::DisplacementMapFilter displacement;
    displacement.setMap(map);
    displacement.setAmount(4);
    CHECK(ipr::rendering::drawPointwiseFilter(displacement, inputs, chain, gate).has_value());
    if (chain.lastPointwiseFilter) {
        const auto *values = std::get_if<ipr::rendering::DisplacementMapDraw>(&chain.lastPointwiseFilter->values);
        CHECK(values && (values->amount == std::array<float, 2>{12, 8}) && !values->hasMap);
        CHECK(!chain.lastPointwiseFilter->secondary);
    }

    ipr::OpacityPairFilter pair;
    const auto passed = ipr::rendering::drawPointwiseFilter(pair, inputs, chain, gate);
    CHECK(passed && passed->surface == input->surface);
    CHECK((calls == std::vector<std::string>{"pointwise filter", "pointwise filter"}));

    ipr::VibrantColorMatrixFilter vibrant;
    CHECK(!ipr::rendering::vibrantColorMatrixCompositeDraw(vibrant, inputs, context, gate));
    ipr::ColorMatrix matrix;
    matrix.m11 = 0.5f;
    vibrant.setColorMatrix(matrix);
    const auto composite = ipr::rendering::vibrantColorMatrixCompositeDraw(vibrant, inputs, context, gate);
    CHECK(composite && std::get<ipr::rendering::VibrantColorMatrixDraw>(composite->values).rows[0][0] == 0.5f);
}

// The last node, a matrix that needs no surface, is not drawn: the result carries it into the
// destination; without `destination` it is drawn into a surface.
void lastMatrixDrawsIntoTheDestination() {
    Surfaces surfaces;
    SceneSnapshot scene;
    FrameBuilder builder(scene);
    std::vector<std::string> calls;
    const auto context = rasterContext();
    RecordingChain chain(context, surfaces, calls);
    auto layer = std::make_shared<Layer>();
    const auto input = raster(surfaces, layer, context);
    auto carried = builder.renderFilterNodes({{matrixNode(false)}}, layer, input, chain, {}, true);
    CHECK(calls.empty());
    CHECK(carried && carried->destinationColorMatrix && carried->destinationColorMatrix->colorMatrix->m11 == 0.5f);
    CHECK(carried->surface == input->surface);
    CHECK(context.frameMetrics->filterNodesInDestination == 1);
    auto drawn = builder.renderFilterNodes({{matrixNode(false)}}, layer, input, chain, {}, false);
    CHECK((calls == std::vector<std::string>{"matrix"}));
    CHECK(drawn && !drawn->destinationColorMatrix && drawn->surface != input->surface);
}

// A matrix the chain allows in place is drawn on a surface the chain owns when the backend can read
// its destination pixel; otherwise, and on a surface it does not own, into a surface of its own.
void inPlaceMatrixFollowsTheCapability() {
    Surfaces surfaces;
    SceneSnapshot scene;
    FrameBuilder builder(scene);
    std::vector<std::string> calls;
    const auto context = rasterContext();
    RecordingChain chain(context, surfaces, calls);
    auto layer = std::make_shared<Layer>();
    // The inputs stay alive, as a frame's rasters do: surfaces compare by their native objects.
    const auto first = raster(surfaces, layer, context);
    const auto second = raster(surfaces, layer, context);
    const auto third = raster(surfaces, layer, context);
    // After a filter the chain owns its value.
    builder.renderFilterNodes({{filterNode(), matrixNode(true)}}, layer, first, chain);
    CHECK((calls == std::vector<std::string>{"blur source", "blur", "release", "matrix in place"}));
    calls.clear();
    chain.programmable = false;
    builder.renderFilterNodes({{filterNode(), matrixNode(true)}}, layer, second, chain);
    CHECK((calls == std::vector<std::string>{"blur source", "blur", "release", "matrix", "release"}));
    calls.clear();
    // The chain's input is not its own: never drawn over.
    chain.programmable = true;
    builder.renderFilterNodes({{matrixNode(true)}}, layer, third, chain);
    CHECK((calls == std::vector<std::string>{"matrix"}));
}

std::shared_ptr<RenderContent> backdropMember(size_t instance, Rect rasterRect, double margin) {
    auto group = std::make_shared<DeferredGroup>();
    group->capturesBackdrop = true;
    group->rasterRect = rasterRect;
    group->marginWidth = margin;
    group->context.instance = instance;
    auto entry = std::make_shared<RenderContent>();
    entry->frame = rasterRect;
    entry->deferredGroup = group;
    return entry;
}

// A capture's source surface is its raster grown by its margin, clipped to the target, in target
// pixels; a list drawn later with new group objects for the same instance keeps the settled size.
void sourceSurfacesAreSettledOncePerFrame() {
    SceneSnapshot scene;
    FrameBuilder builder(scene);
    Surfaces surfaces;
    const CaptureTarget capture = {surfaces.make(100, 100), ipr::Size{100, 100}, ipr::Point{}};
    const auto member = backdropMember(3, {10, 10, 20, 20}, 5);
    builder.prepareSourceSurfaces({member}, capture, 2);
    const auto region = sourceSurfaceRegion(Rect{5, 5, 30, 30}, ipr::Size{100, 100}, 2);
    CHECK(region && member->deferredGroup->sourceSurfaceSize == sourceSurfaceSize(region->size));
    const auto replay = backdropMember(3, {0, 0, 4, 4}, 0);
    builder.prepareSourceSurfaces({replay}, capture, 2);
    CHECK(replay->deferredGroup->sourceSurfaceSize == member->deferredGroup->sourceSurfaceSize);
}

/// A traversal backend whose rasters record into `calls`.
class Traversal final : public FrameTraversalBackend {
public:
    Surfaces surfaces;
    std::vector<std::string> calls;

    std::unique_ptr<RasterExecution> rasterExecution(const ipr::RenderContext &context) override {
        return std::make_unique<RecordingChain>(context, surfaces, calls);
    }
    SurfaceRef transparentSurface() override { return nullptr; }
    uint64_t allocatedBytes(const SurfaceRef &) const override { return 0; }
    bool retainSurfaceForCache(const SurfaceRef &) override {
        calls.push_back("retain");
        return true;
    }
    std::vector<std::string> projectionCalls;
    std::unique_ptr<ProjectionBackend> projection() override {
        return std::make_unique<iprtest::TestProjection>(projectionSurfaces, projectionCalls);
    }
    SurfaceRegistry projectionSurfaces;
    iprtest::TestShadows testShadows;
    ShadowBackend &shadows() override { return testShadows; }
    iprtest::SolidContents solid;
    ContentBackend &contents() override { return solid; }
    SurfaceRef errorSurface() override { return nullptr; }
};

ProjectionBounds prepareContent(const std::shared_ptr<Layer> &layer, NodeID) {
    if (layer->name() == std::optional<std::string>("content")) {
        return {ProjectionBoundsKind::Finite, layer->bounds()};
    }
    return {};
}

// A layer with a filter draws offscreen: its subtree into a raster, the filter over it, the result
// offered to the raster cache and composited from the filter's output.
void filteredLayerRoutesOffscreen() {
    auto root = std::make_shared<Layer>();
    root->setFrame({0, 0, 100, 100});
    auto filtered = std::make_shared<Layer>();
    filtered->setFrame({10, 10, 40, 40});
    auto blur = std::make_shared<ipr::BlurFilter>();
    blur->setRadius(4);
    filtered->setFilters({blur});
    auto child = std::make_shared<Layer>();
    child->setFrame({0, 0, 20, 20});
    child->setName("content");
    filtered->addSublayer(child);
    root->addSublayer(filtered);

    SceneSnapshot scene;
    FrameBuilder builder(scene);
    Traversal backend;
    scene.beginIncrementalFrame();
    scene.prepareLayersIncrementally(root, prepareContent, [&](const auto &, const auto &geometry) {
        builder.setLayerBounds(geometry.node, {rectForProjectionBounds(geometry.boundingBox), rectForProjectionBounds(geometry.contentRect)});
    }, 1);
    builder.resizeLayerBounds(scene.layers().size());
    // The content draws from its solid fill (`prepareContent`, `contentsPrepared`).
    builder.contentAtlases().beginFrame();
    for (const auto &current : scene.layers()) {
        if (const auto content = backend.solid.contentForLayer(current)) {
            builder.contentAtlases().solidFills()[content] = {1, 0, 0, 1};
        }
    }
    builder.buildSceneComposition();
    scene.prepareRasterCaching(false, {});
    builder.beginTraversal();
    ipr::RenderContext rootContext;
    rootContext.targetSize = {100, 100};
    rootContext.drawablePixelSize = {100, 100};
    rootContext.targetBounds = Rect{0, 0, 100, 100};
    builder.prepareCompositionContexts(rootContext, backend);
    for (const auto node : scene.composition().executionOrder) {
        if (builder.context(node) && !builder.reusesRaster(node)) {
            builder.results(node) = builder.renderContentsForLayer(node, backend);
        }
    }
    CHECK((backend.calls == std::vector<std::string>{"draw 1", "blur source", "blur", "release"}));
    const auto &entries = builder.results(0);
    CHECK(entries.size() == 1 && entries[0]->layer.lock() == filtered);
    // The entry composites the filter's output, the surface made after the raster.
    CHECK(entries[0]->surface && entries[0]->surface == backend.surfaces.last);
}

} // namespace

int main() {
    return iprtest::runTests({
        {"filtersRunInOrderAndReleaseIntermediates", filtersRunInOrderAndReleaseIntermediates},
        {"lastMatrixDrawsIntoTheDestination", lastMatrixDrawsIntoTheDestination},
        {"variableBlurRunsInCore", variableBlurRunsInCore},
        {"variableBlurChainSkipsLevels", variableBlurChainSkipsLevels},
        {"glassBackgroundSelectsItsSource", glassBackgroundSelectsItsSource},
        {"glassForegroundMapsItsSourceSurface", glassForegroundMapsItsSourceSurface},
        {"colorFilterReportsTransparentPadding", colorFilterReportsTransparentPadding},
        {"pointwiseFiltersRunInCore", pointwiseFiltersRunInCore},
        {"inPlaceMatrixFollowsTheCapability", inPlaceMatrixFollowsTheCapability},
        {"sourceSurfacesAreSettledOncePerFrame", sourceSurfacesAreSettledOncePerFrame},
        {"filteredLayerRoutesOffscreen", filteredLayerRoutesOffscreen},
    });
}
