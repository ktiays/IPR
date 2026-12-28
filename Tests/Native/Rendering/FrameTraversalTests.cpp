//
//  Created by ktiays on 2026/11/8.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/FrameBuilder.h"
#include "Rendering/SceneSnapshot.h"
#include "Path/Path.h"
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

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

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
    RecordingRaster(
        const ipr::RenderContext &context,
        SurfaceRegistry &surfaces,
        std::vector<std::string> &calls,
        const FrameRecorder *recorder = nullptr,
        std::vector<std::pair<size_t, ipr::RenderPassReason>> *listReasons = nullptr
    )
        : context_(context), surfaces_(surfaces), calls_(calls), recorder_(recorder), listReasons_(listReasons) {}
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
        if (recorder_ && listReasons_) {
            listReasons_->push_back({context_.instance, recorder_->attribution().reason});
        }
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
    const FrameRecorder *recorder_ = nullptr;
    std::vector<std::pair<size_t, ipr::RenderPassReason>> *listReasons_ = nullptr;
};

/// Records the traversal's calls into the backend; a layer's content is a solid fill.
class RecordingBackend final : public FrameTraversalBackend {
public:
    std::vector<std::string> calls;
    SurfaceRegistry surfaces;

    std::unique_ptr<RasterExecution> rasterExecution(const ipr::RenderContext &context) override {
        return std::make_unique<RecordingRaster>(context, surfaces, calls, &recorder, &listReasons);
    }
    /// Each raster list drawn, by its context's node, and the reason it was attributed to.
    std::vector<std::pair<size_t, ipr::RenderPassReason>> listReasons;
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
        backend.listReasons.clear();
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

// A direct layer's entries come in painter order: shadows under, its own content, its
// sublayers' entries in order, shadows over; each attribution scope closes.
void directLayersDrawInOrder() {
    auto root = layer({0, 0, 100, 100}, false);
    auto a = layer({10, 10, 20, 20}, true);
    auto b = layer({40, 40, 20, 20}, true);
    for (const auto &shadowed : {a, b}) {
        shadowed->setShadowOpacity(1);
        shadowed->setShadowRadius(2);
        shadowed->setShadowPathIsBounds(true);
    }
    b->setInvertsShadow(true);
    root->addSublayer(a);
    root->addSublayer(b);
    Frame frame(root);
    const size_t na = frame.node(a);
    const size_t nb = frame.node(b);
    const auto &entries = frame.builder.results(0);
    // a's shadow parts, a's content, b's content, b's inverted shadow parts.
    size_t aContent = SIZE_MAX;
    size_t bContent = SIZE_MAX;
    for (size_t index = 0; index < entries.size(); ++index) {
        if (!entries[index]->shadowDraw) {
            (entries[index]->layer.lock() == a ? aContent : bContent) = index;
        }
    }
    CHECK(aContent != SIZE_MAX && bContent == aContent + 1);
    CHECK(aContent > 0);
    for (size_t index = 0; index < entries.size(); ++index) {
        if (entries[index]->shadowDraw) {
            CHECK(entries[index]->layer.lock() == (index < aContent ? a : b));
            CHECK(index < aContent || index > bContent);
            CHECK(entries[index]->shadowDraw->inverted == (index > bContent) || entries[index]->shadowDraw->kind == ShadowDrawKind::solid);
        }
    }
    CHECK(bContent + 1 < entries.size());
    CHECK(entries[aContent]->frame == (Rect{10, 10, 20, 20}) && entries[bContent]->frame == (Rect{40, 40, 20, 20}));
    CHECK(entries[aContent]->solidColor.has_value() && !entries[aContent]->surface);
    const auto content = frame.call("content " + std::to_string(na));
    CHECK(content != SIZE_MAX && content < frame.call("content " + std::to_string(nb)));
    // The root has no content of its own: its traversal asks for none.
    CHECK(frame.call("content 0") == SIZE_MAX);
    // Every attribution the traversal opened was closed.
    CHECK(frame.backend.recorder.attributionDepth() == 0);
}

// A translucent container of two overlapping entries groups them: the backend rasters it offscreen
// with the container's opacity, while its children are drawn at full opacity in its raster.
void groupOpacityRoutesOffscreen() {
    auto root = layer({0, 0, 100, 100}, false);
    auto group = layer({10, 10, 50, 50}, false);
    group->setOpacity(0.5);
    auto first = layer({0, 0, 30, 30}, true);
    auto second = layer({10, 10, 30, 30}, true);
    group->addSublayer(first);
    group->addSublayer(second);
    root->addSublayer(group);
    Frame frame(root);
    const size_t node = frame.node(group);
    // Its raster is drawn from both children and composited at the container's opacity; the raster
    // cache, off here, keeps nothing.
    CHECK(frame.call("offscreen " + std::to_string(node) + " entries 2") != SIZE_MAX);
    CHECK(frame.call("retain") == SIZE_MAX);
    const auto &entries = frame.builder.results(0);
    CHECK(entries.size() == 1 && entries[0]->layer.lock() == group && near(entries[0]->opacity, 0.5) && entries[0]->surface);
    const auto &child = frame.builder.context(frame.node(first));
    CHECK(child && near(child->opacity, 1));
}

// A translucent container of one entry stays direct: its child's context carries the opacity.
void directOpacityReachesTheChild() {
    auto root = layer({0, 0, 100, 100}, false);
    auto parent = layer({10, 10, 50, 50}, false);
    parent->setOpacity(0.5);
    auto child = layer({5, 5, 20, 20}, true);
    parent->addSublayer(child);
    root->addSublayer(parent);
    Frame frame(root);
    CHECK(frame.call("offscreen " + std::to_string(frame.node(parent)) + " entries 1") == SIZE_MAX);
    const auto &context = frame.builder.context(frame.node(child));
    CHECK(context && near(context->opacity, 0.5));
    const auto &entries = frame.builder.results(0);
    CHECK(entries.size() == 1 && near(entries[0]->opacity, 0.5));
    CHECK(entries[0]->frame == (Rect{15, 15, 20, 20}));
}

// Edge antialiasing moves each named edge out to the pixel it touches and extends the texture coordinates with
// it; the coverage records how far each edge moved.
void edgeAntialiasingMovesEdgesOut() {
    auto root = layer({0, 0, 100, 100}, false);
    auto content = layer({10.25, 10.5, 20, 20}, true);
    content->setAllowsEdgeAntialiasing(true);
    content->setEdgeAntialiasingMask(ipr::EdgeAntialiasingAllEdges);
    root->addSublayer(content);
    Frame frame(root);
    const auto &entries = frame.builder.results(0);
    CHECK(entries.size() == 1);
    const auto &entry = *entries[0];
    CHECK(entry.frame == (Rect{10, 10, 21, 21}));
    CHECK(near(entry.edgeCoverage[0], 0.25) && near(entry.edgeCoverage[1], 0.5));
    CHECK(near(entry.edgeCoverage[2], 0.75) && near(entry.edgeCoverage[3], 0.5));
    CHECK(near(entry.atlasRect.origin.x, -0.25 / 20) && near(entry.atlasRect.size.width, 21.0 / 20));
    CHECK(near(entry.atlasRect.origin.y, -0.5 / 20) && near(entry.atlasRect.size.height, 21.0 / 20));
    // Without it the edges stay where they are.
    content->setAllowsEdgeAntialiasing(false);
    Frame plain(root);
    CHECK(plain.builder.results(0).size() == 1);
    CHECK(plain.builder.results(0)[0]->frame == (Rect{10.25, 10.5, 20, 20}));
    CHECK(plain.builder.results(0)[0]->edgeCoverage[0] < 0);
}

// The raster cache in Core: a subtree's raster is stored once its key held for a frame (the first
// frame leaves a pending entry), is reused the frame after, and the reuse cuts its subtree: no
// contexts below it, nothing drawn, its cached raster composited with the layer's color.
void reusedRasterCutsTheSubtree() {
    auto root = layer({0, 0, 100, 100}, false);
    auto group = layer({10, 10, 50, 50}, false);
    group->setOpacity(0.5);
    auto first = layer({0, 0, 30, 30}, true);
    auto second = layer({10, 10, 30, 30}, true);
    group->addSublayer(first);
    group->addSublayer(second);
    root->addSublayer(group);
    Frame frame(root, {}, true);
    const size_t node = frame.node(group);
    CHECK(frame.scene.rasterCacheState(node).eligible);
    CHECK(!frame.builder.reusesRaster(node));
    CHECK(frame.call("retain") == SIZE_MAX);
    frame.render(root, {}, true);
    CHECK(!frame.builder.reusesRaster(node));
    CHECK(frame.call("retain") != SIZE_MAX);
    CHECK(frame.builder.rasterCache().bytes() == 4096);
    frame.render(root, {}, true);
    CHECK(frame.builder.reusesRaster(node));
    CHECK(frame.call("offscreen " + std::to_string(node) + " entries 2") == SIZE_MAX);
    for (const auto child : frame.scene.composition().nodes[node].children) {
        CHECK(!frame.builder.context(child));
    }
    // The root takes the cached raster's entry from the group.
    const auto &entries = frame.builder.results(0);
    CHECK(entries.size() == 1 && entries[0]->layer.lock() == group && near(entries[0]->opacity, 0.5) && entries[0]->surface);
    // A new revision misses: the subtree is drawn again.
    first->setBackgroundColor(ipr::Color{0, 0, 1, 1});
    frame.render(root, {}, true);
    CHECK(!frame.builder.reusesRaster(node));
    // Without caching nothing is reused.
    Frame uncached(root);
    uncached.render(root);
    uncached.render(root);
    CHECK(!uncached.builder.reusesRaster(node));
    CHECK(uncached.call("retain") == SIZE_MAX);
}

// A layer the frame cannot draw yields a failed entry in its parent's list.
void unsupportedLayersFail() {
    auto root = layer({0, 0, 100, 100}, false);
    auto broken = layer({10, 10, 20, 20}, true);
    root->addSublayer(broken);
    Frame frame(root, {broken});
    const auto &entries = frame.builder.results(0);
    CHECK(entries.size() == 1 && entries[0]->state == ipr::RenderState::Failed && entries[0]->layer.lock() == broken);
    CHECK(frame.call("content " + std::to_string(frame.node(broken))) == SIZE_MAX);
}

} // namespace

// MARK: - Shadows

std::shared_ptr<Layer> shadowedLayer(Rect frame, ipr::Point offset = {0, 0}) {
    auto result = layer(frame, true);
    result->setShadowOpacity(1);
    result->setShadowRadius(2);
    result->setShadowOffset(offset);
    result->setShadowPathIsBounds(true);
    return result;
}

/// The shadow entries of `layer` among `entries`.
ContentList shadowEntries(const ContentList &entries, const std::shared_ptr<Layer> &layer) {
    ContentList result;
    for (const auto &entry : entries) {
        if (entry->shadowDraw && entry->layer.lock() == layer) {
            result.push_back(entry);
        }
    }
    return result;
}

// A rectangle's shadow samples the Gaussian lookup, made once and shared by every rectangle shadow;
// its parts of one kind share one draw, which carries the half-rounded colour.
void rectangleShadowsShareTheLookup() {
    auto root = layer({0, 0, 100, 100}, false);
    auto a = shadowedLayer({10, 10, 20, 20});
    auto b = shadowedLayer({50, 50, 20, 20});
    a->setShadowColor(ipr::Color{1, 0, 0, 1});
    a->setShadowOpacity(0.5f);
    root->addSublayer(a);
    root->addSublayer(b);
    Frame frame(root);
    const auto aParts = shadowEntries(frame.builder.results(0), a);
    const auto bParts = shadowEntries(frame.builder.results(0), b);
    CHECK(!aParts.empty() && !bParts.empty());
    CHECK(std::count(frame.backend.testShadows.calls.begin(), frame.backend.testShadows.calls.end(), "shadow lookup") == 1);
    const SurfaceRef lookup = aParts.front()->surface;
    CHECK(lookup && lookup->description().allocatedWidth == 64);
    for (const auto &part : aParts) {
        const auto &draw = *part->shadowDraw;
        CHECK(draw.kind == ShadowDrawKind::rectangle || draw.kind == ShadowDrawKind::solid);
        if (draw.kind == ShadowDrawKind::rectangle) {
            CHECK(part->surface == lookup);
            CHECK(part->shadowDraw == aParts.front()->shadowDraw);
        }
        // Red and alpha are the same value, halved and rounded to half precision twice.
        CHECK(draw.color[0] == draw.color[3] && draw.color[1] == 0 && draw.color[2] == 0);
        CHECK(draw.color[3] > 0.49f && draw.color[3] < 0.51f);
        CHECK(!draw.drawsMesh() && !draw.punchout && !draw.inverted);
    }
    // The second frame reuses the lookup.
    frame.render(root);
    CHECK(frame.backend.testShadows.calls.size() == 1);
}

// Rounded corners take the analytic rounded shadow, which samples no surface.
void roundedShadowsAreAnalytic() {
    auto root = layer({0, 0, 100, 100}, false);
    auto a = shadowedLayer({10, 10, 60, 60});
    a->setCornerRadius(10);
    root->addSublayer(a);
    Frame frame(root);
    const auto parts = shadowEntries(frame.builder.results(0), a);
    CHECK(!parts.empty());
    bool rounded = false;
    for (const auto &part : parts) {
        rounded = rounded || part->shadowDraw->kind == ShadowDrawKind::rounded;
        CHECK(part->shadowDraw->kind != ShadowDrawKind::rectangle && part->shadowDraw->kind != ShadowDrawKind::path);
    }
    CHECK(rounded);
    CHECK(frame.backend.testShadows.calls.empty());
}

// An analytic punchout shadow is one indexed mesh in the destination's points, cropped as one entry.
void punchoutShadowsDrawOneMesh() {
    auto root = layer({0, 0, 100, 100}, false);
    auto a = shadowedLayer({10, 10, 20, 20}, {3, 3});
    a->setPunchoutShadow(true);
    root->addSublayer(a);
    Frame frame(root);
    const auto parts = shadowEntries(frame.builder.results(0), a);
    CHECK(parts.size() == 1);
    const auto &draw = *parts.front()->shadowDraw;
    CHECK(draw.drawsMesh() && draw.punchout && draw.indices.size() % 3 == 0);
    CHECK(!draw.vertices.empty() && draw.meshFrame.size.width > 20);
    CHECK(parts.front()->atlasRect == (Rect{0, 0, 1, 1}));
    CHECK(parts.front()->frame == draw.meshFrame);
    const auto &calls = frame.backend.testShadows.calls;
    CHECK(std::count(calls.begin(), calls.end(), "shadow mesh") == 1);

    // A mesh the backend cannot allocate fails the layer's shadow visibly.
    frame.backend.testShadows.failsMeshes = true;
    a->setShadowOffset({4, 4});
    frame.render(root);
    bool failedEntry = false;
    for (const auto &entry : frame.builder.results(0)) {
        failedEntry = failedEntry || (entry->layer.lock() == a && entry->state == ipr::RenderState::Failed);
    }
    CHECK(failedEntry);
    CHECK(shadowEntries(frame.builder.results(0), a).empty());
}

// A path shadow draws its blurred mask; a punchout also binds the unblurred mask. A mask whose
// surfaces cannot be made fails the layer's shadow visibly.
void pathShadowsDrawTheirMask() {
    auto root = layer({0, 0, 100, 100}, false);
    auto a = layer({10, 10, 40, 40}, true);
    a->setShadowOpacity(1);
    a->setShadowRadius(2);
    a->setShadowPath(ipr::Path::ellipse({0, 0, 40, 40}).data());
    a->setPunchoutShadow(true);
    root->addSublayer(a);
    Frame frame(root);
    const auto parts = shadowEntries(frame.builder.results(0), a);
    CHECK(!parts.empty());
    CHECK((frame.backend.testShadows.calls == std::vector<std::string>{"mask", "mask"}));
    for (const auto &part : parts) {
        CHECK(part->surface && part->surface->description().allocatedWidth > 0);
        if (part->shadowDraw->kind == ShadowDrawKind::path) {
            CHECK(part->shadowDraw->source && part->shadowDraw->source != part->surface);
        }
    }

    auto failing = layer({0, 0, 100, 100}, false);
    auto b = layer({10, 10, 40, 40}, true);
    b->setShadowOpacity(1);
    b->setShadowRadius(3);
    b->setShadowPath(ipr::Path::ellipse({0, 0, 40, 40}).data());
    failing->addSublayer(b);
    Frame failed(failing);
    // A new radius needs a new mask, whose surfaces now fail.
    failed.backend.testShadows.failsMasks = true;
    b->setShadowRadius(5);
    failed.render(failing);
    bool failedEntry = false;
    for (const auto &entry : failed.builder.results(0)) {
        failedEntry = failedEntry || (entry->layer.lock() == b && entry->state == ipr::RenderState::Failed);
    }
    CHECK(failedEntry);
}

// Parts are cropped to the clip: a shadow wholly outside it appends nothing, one cut by it keeps the
// visible fraction of its texture rect.
void shadowPartsAreCropped() {
    auto root = layer({0, 0, 100, 100}, false);
    root->setClipToBounds(true);
    auto hidden = shadowedLayer({10, 10, 20, 20}, {300, 300});
    auto cut = shadowedLayer({90, 10, 20, 20});
    root->addSublayer(hidden);
    root->addSublayer(cut);
    Frame frame(root);
    CHECK(shadowEntries(frame.builder.results(0), hidden).empty());
    const auto parts = shadowEntries(frame.builder.results(0), cut);
    CHECK(!parts.empty());
    for (const auto &part : parts) {
        CHECK(part->frame.origin.x + part->frame.size.width <= 100);
    }
}

// MARK: - Projection

/// A row-vector rotation by `degrees` (`Layer::setTransform`).
ipr::Transform3D rotation(double degrees, double scale = 1) {
    const double radians = degrees * M_PI / 180;
    return ipr::Transform3D::rotation(radians, 0, 0, 1).scaled(scale, scale);
}

// A rotated layer is projected through its matrix: its solid fill rastered, a raster of its projected
// bounds drawn by one projection pass, and the result composited from that raster.
void projectedLayersDrawThroughTheirMatrix() {
    auto root = layer({0, 0, 100, 100}, false);
    auto a = layer({30, 30, 40, 40}, true);
    a->setTransform(rotation(30));
    root->addSublayer(a);
    Frame frame(root);
    const auto &entries = frame.builder.results(0);
    CHECK(entries.size() == 1);
    const auto solid = frame.call("solid");
    const auto projection = frame.call("projection");
    CHECK(solid != SIZE_MAX && projection != SIZE_MAX && solid < projection);
    CHECK(frame.call("mip chain") == SIZE_MAX);
    CHECK(entries[0]->pooled && entries[0]->surface && entries[0]->layer.lock() == a);
    // The rotated 40-point square spans about 54.6 points; its raster is rounded out to pixels.
    CHECK(entries[0]->frame.size.width >= 54 && entries[0]->frame.size.width <= 57);
    const auto &draw = *frame.backend.lastProjection;
    CHECK(draw.drawableSize[0] == (float)entries[0]->frame.size.width);
    CHECK(draw.inverse[2][2] != 0 && draw.inverse[0][3] == 0);
    CHECK(draw.clipRect[0] == 0 && draw.clipRect[2] == draw.drawableSize[0]);
    // The projection draw is attributed to the projection; every attribution was closed.
    CHECK(frame.backend.projectionReason == ipr::RenderPassReason::projection);
    CHECK(frame.backend.recorder.attributionDepth() == 0);
}

// A rotated container of two entries is flattened into one raster first, which the projection then
// reads and returns to the pool.
void projectedSubtreesFlattenFirst() {
    auto root = layer({0, 0, 100, 100}, false);
    auto group = layer({20, 20, 60, 60}, false);
    group->setTransform(rotation(15));
    group->addSublayer(layer({0, 0, 20, 20}, true));
    group->addSublayer(layer({30, 30, 20, 20}, true));
    root->addSublayer(group);
    Frame frame(root);
    const auto list = frame.call("list 2");
    const auto projection = frame.call("projection");
    const auto release = frame.call("release");
    CHECK(list != SIZE_MAX && list < projection && projection < release && release != SIZE_MAX);
    CHECK(frame.builder.results(0).size() == 1);
}

// A trilinear layer whose projection minifies its source samples a mip chain of the source's sampled
// region, released after the pass; a linear one samples the source directly.
void trilinearMinificationTakesTheMipChain() {
    auto root = layer({0, 0, 100, 100}, false);
    auto a = layer({30, 30, 40, 40}, true);
    a->setTransform(rotation(10, 0.5));
    a->setMinificationFilter(ipr::ContentFilter::Trilinear);
    root->addSublayer(a);
    Frame frame(root);
    CHECK(frame.call("mip 512x512") != SIZE_MAX && frame.call("mip chain") != SIZE_MAX);
    CHECK(frame.backend.lastProjection->source->mipmapped);
    CHECK(frame.backend.lastProjection->minificationFilter == ipr::ContentFilter::Trilinear);
    CHECK(frame.call("release") > frame.call("projection"));

    auto linearRoot = layer({0, 0, 100, 100}, false);
    auto b = layer({30, 30, 40, 40}, true);
    b->setTransform(rotation(10, 0.5));
    linearRoot->addSublayer(b);
    Frame linear(linearRoot);
    CHECK(linear.call("mip chain") == SIZE_MAX && linear.call("projection") != SIZE_MAX);
}

/// A one-face mesh over the whole layer whose `to` corners are its `from` corners scaled by `grow` about
/// the middle (normalized coordinates).
std::shared_ptr<const ipr::MeshTransform> grownMesh(float grow, bool replicates = false) {
    std::vector<ipr::MeshVertex> vertices;
    for (const float y : {0.0f, 1.0f}) {
        for (const float x : {0.0f, 1.0f}) {
            vertices.push_back({{x, y}, {0.5f + (x - 0.5f) * grow, 0.5f + (y - 0.5f) * grow, 0}});
        }
    }
    return ipr::MeshTransform::create(std::move(vertices), {{{0, 1, 3, 2}, {0, 0, 0, 0}}}, ipr::MeshDepthNormalization::None, -1, replicates);
}

// A meshed layer is drawn as a group (its raster), then through its mesh into a raster of the mesh's
// frame, under the mesh's reason; the layer's bounds clip the mesh's output when it clips to them.
void meshedLayersDrawThroughTheirMesh() {
    auto root = layer({0, 0, 100, 100}, false);
    auto a = layer({20, 20, 40, 40}, true);
    a->setMeshTransform(grownMesh(1.5f));
    root->addSublayer(a);
    Frame frame(root);
    const auto &entries = frame.builder.results(0);
    CHECK(entries.size() == 1);
    CHECK(frame.scene.composition().nodes[frame.node(a)].meshed);
    CHECK(frame.scene.composition().nodes[frame.node(a)].route == RenderRoute::Offscreen);
    const auto mesh = frame.call("mesh");
    CHECK(mesh != SIZE_MAX && frame.call("projection") == SIZE_MAX);
    CHECK(frame.backend.meshReason == ipr::RenderPassReason::mesh);
    CHECK(frame.backend.recorder.attributionDepth() == 0);
    // The 40-point layer grown by half about its middle covers (10, 10, 60, 60).
    CHECK(entries[0]->frame == Rect(10, 10, 60, 60) && entries[0]->pooled && entries[0]->layer.lock() == a);
    const auto &draw = *frame.backend.lastMesh;
    CHECK(draw.drawableSize[0] == 60 && draw.drawableSize[1] == 60);
    const std::array<float, 4> whole{0, 0, 60, 60};
    CHECK(draw.scissor == whole && draw.clipPlaneCount == 0);
    // Three subdivision steps of one face: 64 faces of two triangles, flat.
    CHECK(draw.geometry.flat && draw.geometry.vertices.size() == 64 * 6);
    // The group's raster keeps a one-pixel apron: it is 42 pixels wide and the clamp keeps its texels.
    const auto &source = *draw.source;
    CHECK(source.frame == Rect(-1, -1, 42, 42));
    CHECK(draw.textureClamp[0] > 0 && draw.textureClamp[2] < source.sampleRect.size.width);

    a->setClipToBounds(true);
    frame.render(root);
    const auto &clipped = *frame.backend.lastMesh;
    // The mesh's raster is the frame clipped to the bounds (20, 20, 40, 40), which the scissor covers.
    const std::array<float, 4> bounds{0, 0, 40, 40};
    CHECK(clipped.scissor == bounds);
    CHECK(frame.builder.results(0)[0]->frame == Rect(20, 20, 40, 40));

    // An edge-replicating mesh reads no apron: its raster ends at the layer's bounds.
    a->setClipToBounds(false);
    a->setMeshTransform(grownMesh(1.5f, true));
    frame.render(root);
    CHECK(frame.backend.lastMesh->source->frame == Rect(0, 0, 40, 40));
}

// An invalid mesh draws as no mesh: the layer is drawn directly.
void invalidMeshesDrawAsNoMesh() {
    auto root = layer({0, 0, 100, 100}, false);
    auto a = layer({20, 20, 40, 40}, true);
    std::vector<ipr::MeshVertex> vertices(4);
    a->setMeshTransform(ipr::MeshTransform::create(std::move(vertices), {{{0, 1, 2, 7}, {0, 0, 0, 0}}}));
    root->addSublayer(a);
    Frame frame(root);
    CHECK(frame.call("mesh") == SIZE_MAX);
    CHECK(!frame.scene.composition().nodes[frame.node(a)].meshed);
    CHECK(frame.scene.composition().nodes[frame.node(a)].route == RenderRoute::Direct);
}

// A masked layer (`Layer::mask`) is drawn into its raster; its mask is a node of its own after the layer's
// sublayers, laid out in the layer's raster as a sublayer and drawn into a surface over its extent within that
// raster under the mask's reason, and the layer's entry is cropped to the mask's frame and samples it.
void maskedLayersSampleTheirMask() {
    auto root = layer({0, 0, 100, 100}, false);
    auto a = layer({20, 20, 40, 40}, true);
    a->addSublayer(layer({10, 10, 10, 10}, true));
    auto mask = layer({10, 5, 20, 50}, true);
    a->setMask(mask);
    root->addSublayer(a);
    Frame frame(root);
    const auto masked = frame.node(a);
    const auto maskNode = frame.node(mask);
    const auto &composition = frame.scene.composition().nodes;
    CHECK(maskNode == masked + 2 && frame.scene.subtreeEnd(masked) == maskNode + 1);
    CHECK(frame.scene.nodes()[masked].hasMask && frame.scene.nodes()[maskNode].isMask);
    CHECK(composition[masked].mask == maskNode && composition[masked].children.size() == 1);
    CHECK(composition[masked].route == RenderRoute::Offscreen);
    CHECK(frame.scene.passReason(masked) == ipr::RenderPassReason::mask);
    // The mask is no entry of the layer: its content and one sublayer draw into the raster.
    CHECK(composition[masked].drawnEntries == 2);
    CHECK(frame.call("offscreen " + std::to_string(masked) + " entries 2") != SIZE_MAX);
    CHECK(frame.call("offscreen " + std::to_string(maskNode) + " entries 1") != SIZE_MAX);
    bool attributed = false;
    for (const auto &[node, reason] : frame.backend.listReasons) {
        attributed = attributed || (node == maskNode && reason == ipr::RenderPassReason::mask);
    }
    CHECK(attributed);
    const auto &entries = frame.builder.results(0);
    CHECK(entries.size() == 1);
    const auto &entry = *entries[0];
    // The mask covers (30, 25, 20, 50) in the root; the layer's raster (20, 20, 40, 40).
    CHECK(entry.frame == Rect(30, 25, 20, 35));
    CHECK(entry.maskDraw && entry.maskDraw->pooled && !entry.maskDraw->inverts);
    const auto &surface = entry.maskDraw->surface->description();
    CHECK(surface.requestedWidth == 20 && surface.requestedHeight == 35);
    // The entry's coordinates (10 / 40 … 30 / 40 across) map onto the whole mask surface.
    const auto &transform = entry.maskDraw->transform;
    CHECK(near(transform[0], 2) && near(transform[2], -0.5));
    CHECK(near(transform[1], 40.0 / 35) && near(transform[3], -5.0 / 35));
    CHECK(frame.backend.recorder.attributionDepth() == 0);

    // Inverted, the mask's complement applies everywhere: the entry keeps the raster and the mask surface covers it.
    a->setInvertsMask(true);
    frame.render(root);
    const auto &inverted = *frame.builder.results(0)[0];
    CHECK(inverted.frame == Rect(20, 20, 40, 40) && inverted.maskDraw && inverted.maskDraw->inverts);
    CHECK(inverted.maskDraw->surface->description().requestedWidth == 40);

    // A mask that draws nothing leaves nothing, or the whole layer when inverted.
    auto empty = layer({0, 0, 10, 10}, false);
    a->setMask(empty);
    frame.render(root);
    CHECK(frame.builder.results(0).size() == 1 && !frame.builder.results(0)[0]->maskDraw);
    a->setInvertsMask(false);
    frame.render(root);
    CHECK(frame.builder.results(0).empty());
}

// The mask's subtree is placed in the masked layer's space as a sublayer is, its bounds origin included, and
// is excluded from the layer's routing summaries; it inherits neither the layer's opacity nor its clip.
void masksAreLaidOutAsSublayers() {
    auto root = layer({0, 0, 100, 100}, false);
    auto a = layer({20, 20, 40, 40}, true);
    a->setBounds({5, 5, 40, 40});
    a->setOpacity(0.5);
    a->setClipToBounds(true);
    auto mask = layer({0, 0, 60, 60}, false);
    auto inside = layer({10, 10, 10, 10}, true);
    mask->addSublayer(inside);
    a->setMask(mask);
    root->addSublayer(a);
    Frame frame(root);
    const auto maskNode = frame.node(mask);
    const auto &context = *frame.builder.context(maskNode);
    CHECK(context.opacity == 1 && !context.clipRect);
    // The layer's raster starts at its bounds origin (5, 5): the mask's origin lies 5 points before it.
    CHECK(near(context.mapping.mapX(0), -5) && near(context.mapping.mapY(0), -5));
    // The masked layer is one entry of its parent, and its group opacity is the mask's business no more.
    CHECK(frame.scene.composition().nodes[0].drawnEntries == 1);
    const auto &entries = frame.builder.results(0);
    CHECK(entries.size() == 1 && entries[0]->opacity == 0.5 && entries[0]->maskDraw);
    // The inside layer at (10, 10) of the mask, (5, 5) in the layer's raster, (25, 25) in the root.
    CHECK(entries[0]->frame == Rect(25, 25, 10, 10));
}

// The projection's pure decisions: what a list's captures read, the accumulator a backdrop group
// needs, and when a mapping can minify.
void projectionReadsAndMinification() {
    auto group = std::make_shared<DeferredGroup>();
    group->capturesBackdrop = true;
    group->margin = 2;
    group->rasterRect = {10, 10, 20, 20};
    auto barrier = std::make_shared<RenderContent>();
    barrier->frame = {10, 10, 20, 20};
    barrier->deferredGroup = group;
    auto plain = std::make_shared<RenderContent>();
    plain->frame = {50, 0, 10, 10};
    const Rect bounds = projectionCaptureBounds({plain, barrier});
    CHECK(bounds == (Rect{8, 0, 52, 32}));

    CaptureTarget capture;
    capture.pixelSize = {100, 100};
    capture.offset = {1, 1};
    const auto region = accumulatorRegion(*group, capture, 2);
    CHECK(region && (*region)[0] == 18 && (*region)[1] == 18 && (*region)[2] == 66 && (*region)[3] == 66);
    capture.pixelSize = {40, 40};
    CHECK(accumulatorRegion(*group, capture, 2) && (*accumulatorRegion(*group, capture, 2))[2] == 40);

    RenderContent source;
    SurfaceRegistry registry;
    SurfaceDescription description;
    description.allocatedWidth = description.allocatedHeight = 40;
    source.surface = registry.add(description, std::make_shared<int>(0));
    source.frame = {0, 0, 40, 40};
    source.sampleRect = {0, 0, 1, 1};
    CHECK(!projectionMinifies({1, 0, 0, 0, 1, 0, 0, 0, 1}, source));
    CHECK(projectionMinifies({2, 0, 0, 0, 2, 0, 0, 0, 1}, source));
    CHECK(projectionMinifies({1, 0, 0.001, 0, 1, 0, 0, 0, 1}, source));
}

// A projection with no sampleable input fails visibly; a field is never projected.
void unprojectableSourcesFail() {
    auto root = layer({0, 0, 100, 100}, false);
    auto a = layer({30, 30, 40, 40}, true);
    root->addSublayer(a);
    Frame frame(root);
    std::vector<std::string> calls;
    iprtest::TestProjection projection(frame.backend.surfaces, calls);
    ipr::RenderContext context;
    context.renderScale = 1;
    auto empty = std::make_shared<RenderContent>();
    empty->frame = {0, 0, 10, 10};
    auto failed = frame.builder.projectContent(a, empty, {1, 0, 0, 0, 1, 0, 0, 0, 1}, context, projection);
    CHECK(failed.size() == 1 && failed[0]->state == ipr::RenderState::Failed);
    auto field = std::make_shared<RenderContent>(*empty);
    field->encoding = ipr::fieldEncoding();
    failed = frame.builder.projectContent(a, field, {1, 0, 0, 0, 1, 0, 0, 0, 1}, context, projection);
    CHECK(failed.size() == 1 && failed[0]->state == ipr::RenderState::Failed && failed[0]->encoding.kind == ipr::RenderContentKind::Field);
    CHECK(calls.empty());
}

/// An SDF layer of one 40-point element at (30, 30) in a 100-point square, with `gaussianRadius`.
std::shared_ptr<ipr::SDFLayer> sdfLayer(double gaussianRadius) {
    auto field = std::make_shared<ipr::SDFLayer>();
    field->setFrame({0, 0, 100, 100});
    field->setEffect(ipr::SDFVisualizationEffect{});
    field->setGaussianRadius(gaussianRadius);
    auto element = std::make_shared<ipr::SDFElementLayer>();
    element->setFrame({30, 30, 40, 40});
    field->addSublayer(element);
    return field;
}

/// The SDF layer's result in a 100-pixel context at scale 1, with the raster's calls.
struct SDFResult {
    std::shared_ptr<RenderContent> content;
    std::vector<std::string> calls;
    std::shared_ptr<ipr::FrameMetrics> metrics = std::make_shared<ipr::FrameMetrics>();
    /// The field draw the raster was asked for, if any.
    std::optional<ipr::rendering::SDFFieldDraw> fieldDraw;
};

SDFResult renderSDF(Frame &frame, const std::shared_ptr<Layer> &field) {
    SDFResult result;
    size_t node = 0;
    for (size_t index = 0; index < frame.scene.layers().size(); ++index) {
        if (frame.scene.layers()[index] == field) {
            node = index;
        }
    }
    ipr::RenderContext context;
    context.renderScale = 1;
    context.targetSize = {100, 100};
    context.drawablePixelSize = {100, 100};
    context.instance = node;
    context.frameMetrics = result.metrics;
    RecordingRaster raster(context, frame.backend.surfaces, result.calls);
    result.content = frame.builder.renderSDFLayer(node, context, raster);
    result.fieldDraw = raster.lastFieldDraw;
    return result;
}

// A lone union element without a blur is evaluated where it is read: no field surface, and the
// effect drawn in the destination reads the inlined element over its quad.
void sdfElementsInlineWithoutABlur() {
    auto root = layer({0, 0, 100, 100}, false);
    auto field = sdfLayer(0);
    root->addSublayer(field);
    Frame frame(root);
    const auto result = renderSDF(frame, field);
    CHECK(result.calls.empty());
    CHECK(result.metrics->sdfInlinedFields == 1);
    const auto &draw = result.content->sdfEffectDraw;
    CHECK(draw && draw->field && draw->field->sdfElement.has_value());
    CHECK(draw->field->encoding.kind == ipr::RenderContentKind::Field);
    // The effect's draw reads the inlined element: one visualization draw at frequency 0.1.
    CHECK(draw->draws && draw->draws->field.present && draw->draws->field.inlined);
    CHECK(draw->draws && draw->draws->operations.size() == 1 &&
        std::get_if<ipr::rendering::SDFVisualizationDraw>(&draw->draws->operations.front()) &&
        std::get<ipr::rendering::SDFVisualizationDraw>(draw->draws->operations.front()).frequency == 0.1f);
    CHECK(result.content->encoding.kind == ipr::RenderContentKind::Color && !result.content->sdfElement);
    CHECK(result.content->sdfEffect && !result.content->sdfEffect->normalizesDistance);
}

// A blurred field is drawn without the effect's border, blurred over the Gaussian node's domain (the
// elements' domain inset by 3.0 sigma) and returned to the pool; the effect reads the blurred surface.
void sdfGaussianBlursTheField() {
    auto root = layer({0, 0, 100, 100}, false);
    auto field = sdfLayer(4);
    root->addSublayer(field);
    Frame frame(root);
    const auto result = renderSDF(frame, field);
    CHECK(result.calls == (std::vector<std::string>{"sdf field 100x100", "draw blur 0 0 100 100"}));
    CHECK(result.content && result.content->pooled && result.content->surface);
    CHECK(result.content->sdfEffectDraw && result.content->sdfEffectDraw->field->surface == result.content->surface);
    // Core's field draw: the element in nine parts on its 4 × 4 grid, its viewport the whole attachment.
    CHECK(result.fieldDraw && result.fieldDraw->elements.size() == 1);
    if (result.fieldDraw && result.fieldDraw->elements.size() == 1) {
        const auto &element = result.fieldDraw->elements.front();
        // The four corner cells with the corner function; the four edges and the centre with the box function.
        CHECK(element.vertices.size() == 24 && element.boxVertices.size() == 30);
        CHECK((element.targetSize == std::array<float, 2>{100, 100}) && element.smoothness == 0.0001f);
        CHECK(result.fieldDraw->pixelWidth == 100 && result.fieldDraw->scissorWidth <= 100);
    }
    // A blur normalizes the effect's distances.
    CHECK(result.content->sdfEffect && result.content->sdfEffect->normalizesDistance);
}

int main() {
    return iprtest::runTests({
        {"directLayersDrawInOrder", directLayersDrawInOrder},
        {"sdfElementsInlineWithoutABlur", sdfElementsInlineWithoutABlur},
        {"sdfGaussianBlursTheField", sdfGaussianBlursTheField},
        {"groupOpacityRoutesOffscreen", groupOpacityRoutesOffscreen},
        {"directOpacityReachesTheChild", directOpacityReachesTheChild},
        {"edgeAntialiasingMovesEdgesOut", edgeAntialiasingMovesEdgesOut},
        {"reusedRasterCutsTheSubtree", reusedRasterCutsTheSubtree},
        {"unsupportedLayersFail", unsupportedLayersFail},
        {"rectangleShadowsShareTheLookup", rectangleShadowsShareTheLookup},
        {"roundedShadowsAreAnalytic", roundedShadowsAreAnalytic},
        {"punchoutShadowsDrawOneMesh", punchoutShadowsDrawOneMesh},
        {"pathShadowsDrawTheirMask", pathShadowsDrawTheirMask},
        {"shadowPartsAreCropped", shadowPartsAreCropped},
        {"projectedLayersDrawThroughTheirMatrix", projectedLayersDrawThroughTheirMatrix},
        {"projectedSubtreesFlattenFirst", projectedSubtreesFlattenFirst},
        {"trilinearMinificationTakesTheMipChain", trilinearMinificationTakesTheMipChain},
        {"projectionReadsAndMinification", projectionReadsAndMinification},
        {"meshedLayersDrawThroughTheirMesh", meshedLayersDrawThroughTheirMesh},
        {"invalidMeshesDrawAsNoMesh", invalidMeshesDrawAsNoMesh},
        {"maskedLayersSampleTheirMask", maskedLayersSampleTheirMask},
        {"masksAreLaidOutAsSublayers", masksAreLaidOutAsSublayers},
        {"unprojectableSourcesFail", unprojectableSourcesFail},
    });
}
