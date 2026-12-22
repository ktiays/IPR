//
//  Created by ktiays on 2026/11/14.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/FrameBuilder.h"
#include "Rendering/SceneSnapshot.h"
#include "Path/Path.h"
#include "Scene/GradientLayer.h"
#include "Scene/MeshTransform.h"
#include "Scene/SDFElementLayer.h"
#include "Scene/SDFLayer.h"
#include "Support/SolidContents.h"
#include "Support/TestProjection.h"
#include "Support/TestShadows.h"
#include "Support/TestSupport.h"
#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

using namespace ipr::rendering;
using ipr::Layer;
using ipr::Rect;

namespace {

bool near(double a, double b) {
    return std::fabs(a - b) < 1e-9;
}

/// A layer named "content" draws content over its bounds; the others draw none.
ProjectionBounds prepareContent(const std::shared_ptr<Layer> &layer, NodeID) {
    if (layer->name() == std::optional<std::string>("content")) {
        return {ProjectionBoundsKind::Finite, layer->bounds()};
    }
    return {};
}

std::shared_ptr<Layer> layer(Rect frame, bool content) {
    auto result = std::make_shared<Layer>();
    result->setFrame(frame);
    if (content) {
        result->setName("content");
    }
    return result;
}

/// A raster's execution that records its draw list: its surfaces come from a registry, and its chain
/// has no filters to run.
class RecordingRaster final : public RasterExecution {
public:
    RecordingRaster(const ipr::RenderContext &context, SurfaceRegistry &surfaces, std::vector<std::string> &calls)
        : context_(context), surfaces_(surfaces), calls_(calls) {}
    const ipr::RenderContext &context() const override { return context_; }
    std::optional<FilterOutput> applyFilter(const std::shared_ptr<ipr::Filter> &, const FilterInputs &) override { return std::nullopt; }
    std::optional<FilterOutput> drawColorMatrix(const FilterChainNode &, const RenderContent &, bool) override { return std::nullopt; }
    void releaseSurface(const SurfaceRef &) override {}
    bool isPlaceholderSurface(const SurfaceRef &) const override { return false; }
    bool supportsProgrammableBlending() const override { return true; }
    SurfaceRef acquireRasterSurface() override {
        SurfaceDescription description;
        description.requestedWidth = description.allocatedWidth = (size_t)context_.drawablePixelSize.width;
        description.requestedHeight = description.allocatedHeight = (size_t)context_.drawablePixelSize.height;
        description.lifetime = SurfaceLifetime::frame;
        return surfaces_.add(description, std::make_shared<int>(0));
    }
    void drawList(const ContentList &contents, const SurfaceRef &, const CaptureTarget *) override {
        calls_.push_back("offscreen " + std::to_string(context_.instance) + " entries " + std::to_string(contents.size()));
    }
    SurfaceRef copyOutput(const OutputCopy &) override { return nullptr; }
    SurfaceRef acquireFieldSurface(size_t width, size_t height) override {
        calls_.push_back("sdf field " + std::to_string(width) + "x" + std::to_string(height));
        return surface(width, height);
    }
    SurfaceRef allocateRetainedFieldSurface(const ipr::rendering::PixelBounds &) override {
        calls_.push_back("retained sdf field");
        return nullptr;
    }
    bool drawSDFField(const ipr::rendering::SDFFieldDraw &draw, const SurfaceRef &) override {
        lastFieldDraw = draw;
        return true;
    }
    std::optional<ipr::rendering::SDFFieldDraw> lastFieldDraw;
    std::optional<ipr::rendering::SDFEffectDraws> lastEffectDraws;
    ipr::DestinationPrecision destinationPrecision() const override {
        return ipr::DestinationPrecision::Unknown;
    }
    SurfaceRef prepareBlurSource(const RenderContent &, const ipr::rendering::PixelBounds &) override {
        return nullptr;
    }
    ipr::rendering::BlurCapabilities blurCapabilities() const override {
        return {};
    }
    SurfaceRef drawBlur(const ipr::rendering::BlurDraw &blur) override {
        const auto &region = blur.destinationBounds;
        calls_.push_back("draw blur " + std::to_string(region.x) + " " + std::to_string(region.y) + " " +
            std::to_string(region.width) + " " + std::to_string(region.height));
        return surface((size_t)region.width, (size_t)region.height);
    }
    SurfaceRef drawVariableBlur(const ipr::rendering::VariableBlurDraw &) override {
        calls_.push_back("draw variable blur");
        return nullptr;
    }
    const ipr::rendering::BackdropChain *backdropChainFor(const SurfaceRef &) const override {
        return nullptr;
    }
    SurfaceRef drawPointwiseFilter(const ipr::rendering::PointwiseFilterDraw &) override {
        return nullptr;
    }
    SurfaceRef drawGlassBackground(const ipr::rendering::GlassBackgroundFilterDraw &) override {
        calls_.push_back("draw glass background");
        return nullptr;
    }
    SurfaceRef drawGlassForeground(const ipr::rendering::GlassForegroundFilterDraw &) override {
        calls_.push_back("draw glass foreground");
        return nullptr;
    }
    SurfaceRef drawSDFEffect(
        const ipr::rendering::SDFEffectDraws &draws,
        const RenderContent &,
        const std::array<uint32_t, 4> &scissor,
        const ipr::RenderContext &
    ) override {
        calls_.push_back("sdf effect " + std::to_string(scissor[2]) + "x" + std::to_string(scissor[3]));
        lastEffectDraws = draws;
        return surface(scissor[2], scissor[3]);
    }
    SurfaceRef surface(size_t width, size_t height) {
        SurfaceDescription description;
        description.requestedWidth = description.allocatedWidth = width;
        description.requestedHeight = description.allocatedHeight = height;
        description.lifetime = SurfaceLifetime::frame;
        return surfaces_.add(description, std::make_shared<int>(0));
    }

private:
    ipr::RenderContext context_;
    SurfaceRegistry &surfaces_;
    std::vector<std::string> &calls_;
};

/// Records the traversal's calls into the backend; a layer's content is a solid fill.
class RecordingBackend final : public FrameTraversalBackend {
public:
    std::vector<std::string> calls;
    SurfaceRegistry surfaces;

    std::unique_ptr<RasterExecution> rasterExecution(const ipr::RenderContext &context) override {
        return std::make_unique<RecordingRaster>(context, surfaces, calls);
    }
    SurfaceRef transparentSurface() override { return nullptr; }
    uint64_t allocatedBytes(const SurfaceRef &) const override { return 4096; }
    bool retainSurfaceForCache(const SurfaceRef &) override {
        calls.push_back("retain");
        return true;
    }
    std::optional<ProjectionDraw> lastProjection;
    /// The frame's recorder (`FrameBuilder::setFrameRecorder`) and the reason the last projection draw
    /// was attributed to.
    FrameRecorder recorder;
    ipr::RenderPassReason projectionReason = ipr::RenderPassReason::unattributed;
    std::optional<MeshDraw> lastMesh;
    ipr::RenderPassReason meshReason = ipr::RenderPassReason::unattributed;
    std::unique_ptr<ProjectionBackend> projection() override {
        return std::make_unique<iprtest::TestProjection>(
            surfaces, calls, &lastProjection, &recorder, &projectionReason, &lastMesh, &meshReason
        );
    }
    iprtest::TestShadows testShadows;
    ShadowBackend &shadows() override { return testShadows; }
    iprtest::SolidContents solid;
    ContentBackend &contents() override { return solid; }
    SurfaceRef errorSurface() override { return nullptr; }
    /// Colour maps become 256 x 1 surfaces; each creation appends "gradient map".
    bool failsColorMaps = false;
    SurfaceRef createGradientColorMapSurface(const GradientColorMap &, ipr::FrameMetrics *) override {
        calls.push_back("gradient map");
        if (failsColorMaps) {
            return nullptr;
        }
        SurfaceDescription description;
        description.requestedWidth = description.allocatedWidth = kGradientColorMapWidth;
        description.requestedHeight = description.allocatedHeight = 1;
        return surfaces.add(description, std::make_shared<int>(0));
    }
};

/// A scene, builder and traversal over `root`, as the Metal renderer runs them; the constructor draws
/// the first frame and `render` draws the next one.
struct Frame {
    SceneSnapshot scene;
    FrameBuilder builder{scene};
    RecordingBackend backend;

    explicit Frame(const std::shared_ptr<Layer> &root, const std::vector<std::shared_ptr<Layer>> &unsupported = {}, bool cachesRasters = false) {
        builder.setFrameRecorder(&backend.recorder);
        render(root, unsupported, cachesRasters);
    }

    /// One frame: the backend's calls are recorded afresh. With `cachesRasters` the raster cache admits
    /// subtrees (`prepareRasterCache`).
    void render(const std::shared_ptr<Layer> &root, const std::vector<std::shared_ptr<Layer>> &unsupported = {}, bool cachesRasters = false) {
        backend.calls.clear();
        scene.beginIncrementalFrame();
        scene.prepareLayersIncrementally(root, prepareContent, [&](const auto &, const auto &geometry) {
            builder.setLayerBounds(geometry.node, {rectForProjectionBounds(geometry.boundingBox), rectForProjectionBounds(geometry.contentRect)});
        }, 1);
        builder.resizeLayerBounds(scene.layers().size());
        // Every content draws from its solid fill (`prepareContent`, `contentsPrepared`).
        backend.solid.calls = &backend.calls;
        backend.solid.nodeOf = [this](const Layer *layer) {
            for (size_t index = 0; index < scene.layers().size(); ++index) {
                if (scene.layers()[index].get() == layer) {
                    return index;
                }
            }
            return noNode;
        };
        builder.contentAtlases().beginFrame();
        for (const auto &current : scene.layers()) {
            if (const auto content = backend.solid.contentForLayer(current)) {
                builder.contentAtlases().solidFills()[content] = {1, 0, 0, 1};
            }
        }
        scene.updateComposition();
        // The renderer settles raster-cache state before the traversal (`prepareRasterCache`).
        scene.prepareRasterCaching(cachesRasters, {});
        builder.beginTraversal();
        for (const auto &layer : unsupported) {
            builder.markUnsupported(layer);
        }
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
    }

    size_t node(const std::shared_ptr<Layer> &layer) const {
        for (size_t index = 0; index < scene.layers().size(); ++index) {
            if (scene.layers()[index] == layer) {
                return index;
            }
        }
        return noNode;
    }

    size_t call(const std::string &name) const {
        for (size_t index = 0; index < backend.calls.size(); ++index) {
            if (backend.calls[index] == name) {
                return index;
            }
        }
        return SIZE_MAX;
    }
};

std::shared_ptr<ipr::GradientLayer> gradientLayer(Rect frame) {
    auto result = std::make_shared<ipr::GradientLayer>();
    result->setFrame(frame);
    result->setColors({{1, 0, 0, 1}, {0, 0, 1, 0.5f}});
    return result;
}

const RenderContent *gradientEntry(const ContentList &entries) {
    for (const auto &entry : entries) {
        if (entry->gradientDraw) {
            return entry.get();
        }
    }
    return nullptr;
}

// A gradient layer draws its fill after its background colour and before its content and sublayers, as
// one composite entry over its bounds that samples its colour map: no offscreen raster, no pass.
void gradientDrawsBetweenBackgroundAndContent() {
    auto root = layer({0, 0, 100, 100}, false);
    auto gradient = gradientLayer({10, 20, 60, 40});
    gradient->setName("content");
    gradient->setBackgroundColor({0, 1, 0, 1});
    // The harness draws content for layers named "content".
    gradient->backgroundLayer()->setName("content");
    auto sublayer = layer({5, 5, 10, 10}, true);
    gradient->addSublayer(sublayer);
    root->addSublayer(gradient);
    Frame frame(root);
    const auto &entries = frame.builder.results(0);
    CHECK_EQUAL(entries.size(), 4u);
    // The background shape's solid fill, the gradient, the layer's content, the sublayer's.
    CHECK(entries[0]->solidColor.has_value() && entries[0]->layer.lock() == gradient->backgroundLayer());
    CHECK(entries[1]->gradientDraw != nullptr && entries[1]->layer.lock() == gradient);
    CHECK(!entries[2]->gradientDraw && entries[2]->layer.lock() == gradient);
    CHECK(entries[3]->layer.lock() == sublayer);
    const auto &fill = *entries[1];
    CHECK(fill.frame == (Rect{10, 20, 60, 40}));
    CHECK(fill.atlasRect == (Rect{0, 0, 1, 1}));
    CHECK(fill.surface && fill.surface->description().allocatedWidth == kGradientColorMapWidth);
    CHECK(fill.roundedClips.empty());
    CHECK(fill.gradientDraw->colorMap != nullptr);
    CHECK(fill.gradientDraw->function == GradientCoordinateFunction::axial);
    CHECK_EQUAL(fill.opacity, 1.0);
    for (const auto &call : frame.backend.calls) {
        CHECK(call.rfind("offscreen", 0) != 0);
    }
    CHECK(frame.call("gradient map") != SIZE_MAX);
}

// The colour map's surface is made once per map revision: a frame with new colours makes a new one, new
// geometry or a new start point does not.
void colorMapSurfacesFollowTheMapRevision() {
    auto root = layer({0, 0, 100, 100}, false);
    auto gradient = gradientLayer({10, 10, 80, 80});
    gradient->setType(ipr::GradientType::Radial);
    root->addSublayer(gradient);
    Frame frame(root);
    CHECK(frame.call("gradient map") != SIZE_MAX);
    const auto first = gradientEntry(frame.builder.results(0))->surface;
    const auto originalDraw = gradientEntry(frame.builder.results(0))->gradientDraw;
    gradient->setPosition({47, 48});
    frame.render(root);
    CHECK(gradientEntry(frame.builder.results(0))->gradientDraw == originalDraw);
    CHECK(frame.call("gradient map") == SIZE_MAX);
    CHECK(gradientEntry(frame.builder.results(0))->surface == first);
    gradient->setStartPoint({0.25, 0.25});
    gradient->setFrame({0, 0, 50, 50});
    frame.render(root);
    CHECK(frame.call("gradient map") == SIZE_MAX);
    CHECK(gradientEntry(frame.builder.results(0))->gradientDraw != originalDraw);
    gradient->setColors({{1, 1, 1, 0}, {1, 1, 1, 0.75f}});
    frame.render(root);
    CHECK(frame.call("gradient map") != SIZE_MAX);
    const auto second = gradientEntry(frame.builder.results(0))->surface;
    CHECK(second && second != first);
    CHECK_EQUAL(frame.builder.gradientSurfaces().size(), 1u);
    // A layer that leaves the tree gives its map up.
    gradient->removeFromSuperlayer();
    gradient.reset();
    frame.render(root);
    frame.builder.collectGradientResources();
    CHECK(frame.builder.gradientSurfaces().empty());
}

// The fill is rounded with the layer's corners whether or not the layer clips to its bounds, and stays a
// direct entry.
void roundedGradientsCarryTheirCorners() {
    auto root = layer({0, 0, 100, 100}, false);
    auto gradient = gradientLayer({10, 10, 80, 60});
    gradient->setCornerRadius(12);
    root->addSublayer(gradient);
    Frame frame(root);
    const auto *fill = gradientEntry(frame.builder.results(0));
    CHECK(fill != nullptr);
    CHECK_EQUAL(fill->roundedClips.size(), 1u);
    const auto &clip = fill->roundedClips[0];
    CHECK(near(clip.center.x, 40) && near(clip.center.y, 30));
    CHECK(near(clip.halfSize.width, 40) && near(clip.halfSize.height, 30));
    CHECK(near(clip.radii.values()[0], 12));
    for (const auto &call : frame.backend.calls) {
        CHECK(call.rfind("offscreen", 0) != 0);
    }
}

// Fewer than two colours draw nothing; a map whose surface cannot be made fails the layer's entry.
void gradientsWithoutAMapDrawNothing() {
    auto root = layer({0, 0, 100, 100}, false);
    auto gradient = gradientLayer({10, 10, 80, 60});
    gradient->setColors({{1, 0, 0, 1}});
    root->addSublayer(gradient);
    Frame frame(root);
    CHECK(gradientEntry(frame.builder.results(0)) == nullptr);
    CHECK(frame.call("gradient map") == SIZE_MAX);
    gradient->setColors({{1, 0, 0, 1}, {0, 1, 0, 1}});
    frame.backend.failsColorMaps = true;
    frame.render(root);
    const auto &entries = frame.builder.results(0);
    CHECK_EQUAL(entries.size(), 1u);
    CHECK(entries[0]->state == ipr::RenderState::Failed);
}

// A translucent gradient layer inside a group draws its fill into the group's raster.
void groupedGradientsDrawInTheirGroup() {
    auto root = layer({0, 0, 100, 100}, false);
    auto group = layer({0, 0, 100, 100}, false);
    group->setOpacity(0.5);
    group->addSublayer(gradientLayer({10, 10, 40, 40}));
    group->addSublayer(layer({30, 30, 40, 40}, true));
    root->addSublayer(group);
    Frame frame(root);
    // The group's raster holds the gradient's fill and the content: two entries.
    CHECK(frame.call("offscreen " + std::to_string(frame.node(group)) + " entries 2") != SIZE_MAX);
}

} // namespace

int main() {
    return iprtest::runTests({
        {"GradientDrawsBetweenBackgroundAndContent", gradientDrawsBetweenBackgroundAndContent},
        {"ColorMapSurfacesFollowTheMapRevision", colorMapSurfacesFollowTheMapRevision},
        {"RoundedGradientsCarryTheirCorners", roundedGradientsCarryTheirCorners},
        {"GradientsWithoutAMapDrawNothing", gradientsWithoutAMapDrawNothing},
        {"GroupedGradientsDrawInTheirGroup", groupedGradientsDrawInTheirGroup},
    });
}
