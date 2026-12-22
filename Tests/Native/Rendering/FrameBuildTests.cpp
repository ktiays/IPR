//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

// Complete frames built by Core without a GPU: the phase
// order a backend executes, and the passes, load actions and composite runs of plain scenes and of
// draw lists split by barriers, as a second backend will receive them.

#include "Rendering/CompositeBatcher.h"
#include "Rendering/FrameBuilder.h"
#include "Rendering/SceneSnapshot.h"
#include "Scene/BackdropLayer.h"
#include "Scene/BlurFilter.h"
#include "Scene/ColorMatrixFilter.h"
#include "Scene/GlassBackgroundFilter.h"
#include "Scene/LuminanceCurveMapFilter.h"
#include "Scene/PortalLayer.h"
#include "Scene/SDFElementLayer.h"
#include "Scene/SDFLayer.h"
#include "Scene/VibrantColorMatrixFilter.h"
#include "Support/SolidContents.h"
#include "Support/TestProjection.h"
#include "Support/TestShadows.h"
#include "Support/TestSupport.h"
#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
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

/// Surfaces with a native object each, which nothing interprets.
struct Surfaces {
    SurfaceRegistry registry;

    SurfaceRef make(size_t width, size_t height, SurfaceLifetime lifetime = SurfaceLifetime::frame) {
        SurfaceDescription description;
        description.requestedWidth = description.allocatedWidth = width;
        description.requestedHeight = description.allocatedHeight = height;
        description.lifetime = lifetime;
        return registry.add(description, std::make_shared<int>(0));
    }
};

/// An entry drawing `surface` (or a solid color) over `frame`, ready to composite.
std::shared_ptr<RenderContent> entry(Rect frame, SurfaceRef surface = nullptr, bool pooled = false) {
    auto result = std::make_shared<RenderContent>();
    result->frame = frame;
    result->atlasRect = result->sampleRect = {0, 0, 1, 1};
    result->opacity = 1;
    result->state = ipr::RenderState::Ready;
    result->encoding = ipr::colorEncoding();
    result->surface = std::move(surface);
    result->pooled = pooled;
    if (!result->surface) {
        result->solidColor = std::array<double, 4>{1, 0, 0, 1};
    }
    return result;
}

/// An offscreen raster's execution: pooled surfaces, a recorded draw list, and stubbed blur and pointwise draws.
class Raster final : public RasterExecution {
public:
    Raster(const ipr::RenderContext &context, Surfaces &surfaces, std::vector<std::string> &calls, bool programmableBlending = true)
        : context_(context), surfaces_(surfaces), calls_(calls), programmableBlending_(programmableBlending) {}
    const ipr::RenderContext &context() const override { return context_; }
    std::optional<FilterOutput> applyFilter(const std::shared_ptr<ipr::Filter> &, const FilterInputs &) override { return std::nullopt; }
    std::optional<FilterOutput> drawColorMatrix(const FilterChainNode &, const RenderContent &, bool) override { return std::nullopt; }
    void releaseSurface(const SurfaceRef &) override {}
    bool isPlaceholderSurface(const SurfaceRef &) const override { return false; }
    bool supportsProgrammableBlending() const override { return programmableBlending_; }
    SurfaceRef acquireRasterSurface() override {
        return surfaces_.make((size_t)context_.drawablePixelSize.width, (size_t)context_.drawablePixelSize.height);
    }
    void drawList(const ContentList &contents, const SurfaceRef &, const CaptureTarget *) override {
        calls_.push_back("offscreen " + std::to_string(context_.instance) + " entries " + std::to_string(contents.size()));
    }
    SurfaceRef copyOutput(const OutputCopy &) override { return nullptr; }
    SurfaceRef acquireFieldSurface(size_t width, size_t height) override {
        return surfaces_.make(width, height);
    }
    SurfaceRef allocateRetainedFieldSurface(const ipr::rendering::PixelBounds &) override { return nullptr; }
    bool drawSDFField(const ipr::rendering::SDFFieldDraw &, const SurfaceRef &) override {
        calls_.push_back("sdfField " + std::to_string(context_.instance));
        return true;
    }
    ipr::DestinationPrecision destinationPrecision() const override {
        return ipr::DestinationPrecision::Unorm8;
    }
    SurfaceRef prepareBlurSource(const RenderContent &, const ipr::rendering::PixelBounds &bounds) override {
        const size_t width = (size_t)std::max<int32_t>(1, bounds.width);
        const size_t height = (size_t)std::max<int32_t>(1, bounds.height);
        return surfaces_.make(width, height);
    }
    ipr::rendering::BlurCapabilities blurCapabilities() const override {
        return {};
    }
    SurfaceRef drawBlur(const ipr::rendering::BlurDraw &blur) override {
        const size_t width = (size_t)std::max<int32_t>(1, blur.destinationBounds.width);
        const size_t height = (size_t)std::max<int32_t>(1, blur.destinationBounds.height);
        return surfaces_.make(width, height);
    }
    SurfaceRef drawVariableBlur(const ipr::rendering::VariableBlurDraw &) override {
        return nullptr;
    }
    const ipr::rendering::BackdropChain *backdropChainFor(const SurfaceRef &) const override {
        return nullptr;
    }
    SurfaceRef drawPointwiseFilter(const ipr::rendering::PointwiseFilterDraw &) override {
        const size_t width = std::max<size_t>(1, (size_t)context_.drawablePixelSize.width);
        const size_t height = std::max<size_t>(1, (size_t)context_.drawablePixelSize.height);
        return surfaces_.make(width, height);
    }
    SurfaceRef drawGlassBackground(const ipr::rendering::GlassBackgroundFilterDraw &) override {
        return nullptr;
    }
    SurfaceRef drawGlassForeground(const ipr::rendering::GlassForegroundFilterDraw &) override {
        return nullptr;
    }
    SurfaceRef drawSDFEffect(
        const ipr::rendering::SDFEffectDraws &,
        const RenderContent &,
        const std::array<uint32_t, 4> &,
        const ipr::RenderContext &effectContext
    ) override {
        calls_.push_back("sdfEffect " + std::to_string(effectContext.instance));
        return surfaces_.make((size_t)effectContext.drawablePixelSize.width, (size_t)effectContext.drawablePixelSize.height);
    }

private:
    ipr::RenderContext context_;
    Surfaces &surfaces_;
    std::vector<std::string> &calls_;
    bool programmableBlending_ = true;
};

/// The traversal's backend: a layer's content is a solid fill; an offscreen layer is a pooled raster.
class Traversal final : public FrameTraversalBackend {
public:
    Traversal(Surfaces &surfaces, iprtest::SolidContents &contents) : surfaces_(surfaces), contents_(contents) {}
    std::vector<std::string> calls;
    bool programmableBlending = true;

    std::unique_ptr<RasterExecution> rasterExecution(const ipr::RenderContext &context) override {
        return std::make_unique<Raster>(context, surfaces_, calls, programmableBlending);
    }
    bool supportsProgrammableBlending() const override { return programmableBlending; }
    SurfaceRef transparentSurface() override { return nullptr; }
    uint64_t allocatedBytes(const SurfaceRef &) const override { return 0; }
    bool retainSurfaceForCache(const SurfaceRef &) override {
        calls.push_back("retain");
        return true;
    }
    SurfaceRegistry projectionSurfaces;
    std::unique_ptr<ProjectionBackend> projection() override {
        return std::make_unique<iprtest::TestProjection>(projectionSurfaces, calls);
    }
    iprtest::TestShadows testShadows;
    ShadowBackend &shadows() override { return testShadows; }
    ContentBackend &contents() override { return contents_; }
    SurfaceRef errorSurface() override { return nullptr; }

private:
    Surfaces &surfaces_;
    iprtest::SolidContents &contents_;
};

/// One composite run as the backend received it.
struct RecordedRun {
    LoadAction load = LoadAction::dontCare;
    bool opensPass = false;
    std::vector<CompositeBatch> batches;

    size_t itemCount() const {
        size_t count = 0;
        for (const auto &batch : batches) {
            count += batch.items.size();
        }
        return count;
    }
    std::vector<std::shared_ptr<RenderContent>> items() const {
        std::vector<std::shared_ptr<RenderContent>> result;
        for (const auto &batch : batches) {
            for (const auto &item : batch.items) {
                result.push_back(item.content);
            }
        }
        return result;
    }
};

/// A draw list's backend that records what the list asks for, in order.
class RecordingDrawList final : public DrawListBackend {
public:
    RecordingDrawList(const ipr::RenderContext &context, Surfaces &surfaces) : context_(context), surfaces_(surfaces) {}

    std::vector<std::string> calls;
    std::vector<RecordedRun> runs;
    std::vector<SurfaceRef> released;
    std::vector<bool> groupTargetComposition;
    /// Groups that keep their backdrop buffer this frame.
    std::vector<const DeferredGroup *> keptGroups;
    bool passOpen = false;
    /// With a recorder, the list's passes and copies are recorded as a renderer records them, so the
    /// frame can be scheduled; `target` is the list's target.
    FrameRecorder *recorder = nullptr;
    SurfaceRef target;
    size_t openOperation = 0;

    const ipr::RenderContext &context() const override { return context_; }
    bool canDrawComposites() override { return true; }
    bool hasOpenPass() const override { return passOpen; }
    void drawCompositeRun(CompositeBatcher &batcher, CompositeRun &run, LoadAction load) override {
        RecordedRun recorded;
        recorded.load = load;
        recorded.opensPass = !passOpen;
        if (recorder && !passOpen) {
            openOperation = recorder->append(FrameOperationKind::draw, this, recorder->attribution().reason, recorder->attribution().owner());
            recorder->operation(openOperation).output = target;
            recorder->operation(openOperation).load = load;
        }
        passOpen = true;
        std::vector<CompositeBatch> storage;
        batcher.takeRun(run, storage);
        if (recorder) {
            for (const auto &batch : storage) {
                for (const auto &item : batch.items) {
                    recorder->operation(openOperation).reads.append(item.content->surface);
                }
            }
        }
        recorded.batches = std::move(storage);
        calls.push_back(std::string("run ") + (load == LoadAction::clear ? "clear" : "load"));
        runs.push_back(std::move(recorded));
    }
    void endPass() override {
        if (passOpen) {
            calls.push_back("end");
            if (recorder) {
                recorder->operation(openOperation).ended = true;
            }
        }
        passOpen = false;
    }
    void releaseSurface(const SurfaceRef &surface) override {
        calls.push_back("release");
        released.push_back(surface);
    }
    uint64_t allocatedBytes(const SurfaceRef &surface) const override {
        return surface ? surface->description().allocatedWidth * surface->description().allocatedHeight * 4 : 0;
    }
    SurfaceRef acquireDrawableSurface(size_t width, size_t height) override { return surfaces_.make(width, height); }
    SurfaceRef acquireTargetSurface(size_t width, size_t height) override {
        if (!supportsLocalBlit) {
            return nullptr;
        }
        return surfaces_.make(width, height);
    }
    void drawNestedList(const DrawListRequest &request, const std::optional<GroupSurfaceLayout> &) override {
        calls.push_back("nested " + std::to_string(request.contents ? request.contents->size() : 0));
    }
    bool copySurfaceRegion(const BlitStep &step) override {
        if (!supportsLocalBlit || step.kind != BlitStepKind::copy || !isValidBlitStep(step)) {
            return false;
        }
        endPass();
        calls.push_back("copy region " + std::to_string(step.width) + "x" + std::to_string(step.height));
        return true;
    }
    SurfaceRef errorSurface() override { return nullptr; }
    std::unique_ptr<RasterExecution> groupExecution(const ipr::RenderContext &layout, const BackdropChain *, const SurfaceRef &) override {
        return std::make_unique<Raster>(layout, surfaces_, calls, programmableBlending);
    }
    void drawGroupList(const DrawListRequest &request, const ipr::RenderContext &layout, const BackdropChain *, const SurfaceRef &) override {
        calls.push_back("group list " + std::to_string(request.contents ? request.contents->size() : 0));
        if (builder && executeGroupLists) {
            RecordingDrawList nested(layout, surfaces_);
            nested.programmableBlending = programmableBlending;
            nested.builder = builder;
            nested.executeGroupLists = executeGroupLists;
            builder->drawList(request, nested);
            for (const auto &run : nested.runs) {
                nestedGroupRuns.push_back(run);
            }
        }
    }
    bool compositeVibrantColorMatrix(const ipr::rendering::PointwiseFilterDraw &, const DeferredGroup &, const ipr::RenderContext &) override {
        if (!programmableBlending) {
            return false;
        }
        calls.push_back("in place");
        return true;
    }
    bool supportsVibrantBatching() const override { return vibrantBatching; }
    SurfaceRef drawVibrantBatch(size_t width, size_t height, const std::vector<BatchedPointwiseDraw> &draws) override {
        if (!vibrantBatching || draws.empty()) {
            return nullptr;
        }
        endPass();
        calls.push_back("vibrant batch " + std::to_string(draws.size()));
        return surfaces_.make(width, height);
    }
    bool supportsMaterialBlurBatching() const override { return materialBlurBatching; }
    std::optional<BatchedMaterialBlurResult> drawMaterialBlurBatch(
        const std::vector<BatchedMaterialBlurItem> &items
    ) override {
        if (!materialBlurBatching || items.size() < 2) {
            return std::nullopt;
        }
        endPass();
        calls.push_back("material blur batch " + std::to_string(items.size()));
        BatchedMaterialBlurResult result;
        result.atlas = surfaces_.make(256, 64);
        uint32_t x = 1;
        for (const auto &item : items) {
            const uint32_t w = static_cast<uint32_t>(std::max<int32_t>(1, item.outputBounds.width));
            const uint32_t h = static_cast<uint32_t>(std::max<int32_t>(1, item.outputBounds.height));
            result.slots.push_back({x, 1, w, h});
            x += w + 2;
        }
        return result;
    }
    SurfaceRegistry projectionSurfaces;
    std::unique_ptr<ProjectionBackend> projection() override {
        return std::make_unique<iprtest::TestProjection>(projectionSurfaces, calls);
    }
    /// Whether the device has image blocks (the compute form of a backdrop copy).
    bool imageBlocks = false;
    bool supportsImageBlocks() override { return imageBlocks; }
    SurfaceRef acquireCaptureSurface(size_t width, size_t height, BackdropCopyForm) override { return surfaces_.make(width, height); }
    std::vector<BackdropCopy> copies;
    bool encodeBackdropCopy(const BackdropCopy &copy) override {
        calls.push_back(copy.form == BackdropCopyForm::Compute ? "copy compute" : "copy render");
        copies.push_back(copy);
        if (recorder) {
            const Attribution &attribution = recorder->attribution();
            if (copy.form == BackdropCopyForm::Compute) {
                const size_t index = recorder->joinComputeOperation(this, attribution.reason, attribution.owner()).first;
                recorder->operation(index).reads.append(copy.source);
                recorder->operation(index).writes.append(copy.surface);
            } else {
                const size_t index = recorder->append(FrameOperationKind::draw, this, attribution.reason, attribution.owner());
                recorder->operation(index).output = copy.surface;
                recorder->operation(index).load = copy.updateBounds ? LoadAction::load : LoadAction::clear;
                recorder->operation(index).reads.append(copy.source);
                recorder->operation(index).ended = true;
            }
        }
        return true;
    }
    std::optional<BackdropChain> prepareGlassChain(const SurfaceRef &, const PixelBounds &, const ipr::rendering::VariableBlurChain &) override {
        calls.push_back("glass chain");
        return std::nullopt;
    }
    void retainForPersistentUse(const SurfaceRef &) override { calls.push_back("retain"); }
    void returnFromPersistentUse(const SurfaceRef &) override { calls.push_back("return"); }
    bool isTargetSampleable() override { return targetSampleable; }
    bool supportsProgrammableBlending() const override { return programmableBlending; }
    bool supportsCornerMaskAttachment() override { return attachment; }
    bool hasAliasedCornerMaskPipelines() override { return true; }
    bool hasPackedCornerMaskPipelines(CornerMaskRestore) override { return true; }
    OpenPassIdentity openPass() const override { return {passOpen ? this : nullptr, passes, 0, nullptr}; }
    bool openLoadingPass() override {
        if (!passOpen) {
            calls.push_back("run load");
            passOpen = true;
            passes += 1;
        }
        return true;
    }
    SurfaceRef saveCornerRegions(size_t width, size_t height, const std::vector<CornerMaskSave> &saves, uint64_t) override {
        endPass();
        calls.push_back("save corners " + std::to_string(saves.size()));
        return surfaces_.make(width, height);
    }
    bool encodeCornerMaskIndices(const CornerMaskIndices &) override { return true; }
    void drawCornerMaskCopy(const CornerMaskDraw &draw) override {
        calls.push_back("copy corners " + std::to_string(draw.quadCount));
    }
    void drawCornerMaskRestore(const CornerMaskDraw &draw, const SurfaceRef &saved) override {
        calls.push_back(std::string("restore corners ") + std::to_string(draw.quadCount) + (saved ? " from copy" : " from attachment"));
    }
    void encodeBackdropLumaMeasurement(
        const SurfaceRef &,
        const PixelBounds &,
        std::function<void(float)>
    ) override {
        calls.push_back("luma");
        lumaMeasurements += 1;
    }
    size_t lumaMeasurements = 0;
    bool targetSampleable = true;
    bool attachment = false;
    bool programmableBlending = true;
    bool supportsLocalBlit = false;
    bool vibrantBatching = false;
    bool materialBlurBatching = false;
    bool executeGroupLists = false;
    FrameBuilder *builder = nullptr;
    std::vector<RecordedRun> nestedGroupRuns;
    uint64_t passes = 0;
    void traceAccumulatedCapture(const DeferredGroup &, const CaptureTarget &, size_t, size_t, const SurfaceRef &, const PixelEdges &) override {}
    bool tracesGroups() const override { return false; }
    void traceGroup(const DeferredGroup &, bool, uint64_t, uint64_t, bool) override {}

private:
    const ipr::RenderContext &context_;
    Surfaces &surfaces_;
};

/// The frame's backend: the scene preparation a renderer performs, recorded in order, and the root
/// list drawn by a `RecordingDrawList`.
class RecordingFrame final : public FrameBuildBackend {
public:
    RecordingFrame(SceneSnapshot &scene, FrameBuilder &builder, std::shared_ptr<Layer> root, Surfaces &surfaces)
        : scene_(scene), builder_(builder), root_(std::move(root)), surfaces_(surfaces), traversal_(surfaces, contents_) {
        contents_.calls = &calls;
    }

    std::vector<std::string> calls;
    bool drawableSampleable = true;
    /// Whether the root list's passes carry the auxiliary attachment a corner copy aliases.
    bool cornerMaskAttachment = false;
    /// Whether the root list's device has image blocks.
    bool imageBlocks = false;
    /// Whether the backend composites vibrant stages in place with programmable blending.
    bool programmableBlending = true;
    bool supportsLocalBlit = false;
    bool vibrantBatching = false;
    bool materialBlurBatching = false;
    bool executeGroupLists = false;
    SurfaceRef ownedTarget;
    SurfaceRef drawnTarget;
    bool drawnWithCapture = false;
    std::unique_ptr<RecordingDrawList> rootList;

    Traversal &traversalBackend() { return traversal_; }

    double now = 0;
    double clock() override { return now; }
    double currentTime() override { return now; }
    bool takeWholeFrameRedraw() override { return false; }
    const void *targetIdentity() override { return this; }
    bool isSampleable(const SurfaceRef &surface) override { return surface != drawable || drawableSampleable; }
    SurfaceRef frameTarget() override {
        calls.push_back("frameTarget");
        ownedTarget = surfaces_.make(100, 100, SurfaceLifetime::persistent);
        return ownedTarget;
    }
    FrameTraversalBackend &traversal() override { return traversal_; }
    void beginComposition() override { calls.push_back("beginComposition"); }
    void drawRootList(const ContentList &contents, const SurfaceRef &target, const CaptureTarget *capture) override {
        calls.push_back("drawRootList");
        drawnTarget = target;
        drawnWithCapture = capture != nullptr;
        rootList = std::make_unique<RecordingDrawList>(*rootContext, surfaces_);
        rootList->recorder = builder_.frameRecorder();
        rootList->target = target;
        rootList->attachment = cornerMaskAttachment;
        rootList->imageBlocks = imageBlocks;
        rootList->programmableBlending = programmableBlending;
        rootList->supportsLocalBlit = supportsLocalBlit;
        rootList->vibrantBatching = vibrantBatching;
        rootList->materialBlurBatching = materialBlurBatching;
        rootList->executeGroupLists = executeGroupLists;
        rootList->builder = &builder_;
        DrawListRequest request;
        request.contents = &contents;
        request.target = target;
        request.capture = capture;
        builder_.drawList(request, *rootList);
    }
    std::shared_ptr<Layer> rootLayer() override { return root_; }
    const RenderTree *renderTree() override { return nullptr; }
    ContentBackend &contents() override { return contents_; }
    double takeUpdateTime() override {
        calls.push_back("takeUpdateTime");
        return now;
    }
    void verifyScene() override { calls.push_back("verifyScene"); }
    void sceneDidUpdate() override { calls.push_back("sceneDidUpdate"); }

    SurfaceRef drawable;
    const ipr::RenderContext *rootContext = nullptr;

private:
    SceneSnapshot &scene_;
    FrameBuilder &builder_;
    std::shared_ptr<Layer> root_;
    Surfaces &surfaces_;
    iprtest::SolidContents contents_;
    Traversal traversal_;
};

/// A 100 × 100 frame of `root` at scale 1, with metrics.
struct Frame {
    Surfaces surfaces;
    SceneSnapshot scene;
    FrameBuilder builder{scene};
    /// The root list's operations, scheduled once the frame is built (`schedule`).
    FrameRecorder recorder;
    ipr::RenderContext root;
    RecordingFrame backend;
    FrameBuildResult result;

    explicit Frame(
        const std::shared_ptr<Layer> &rootLayer,
        bool sampleable = true,
        bool cornerMaskAttachment = false,
        bool imageBlocks = false,
        bool programmableBlending = true
    ) : backend(scene, builder, rootLayer, surfaces) {
        root.targetSize = {100, 100};
        root.drawablePixelSize = {100, 100};
        root.targetBounds = Rect{0, 0, 100, 100};
        root.clipRect = Rect{0, 0, 100, 100};
        root.frameMetrics = std::make_shared<ipr::FrameMetrics>();
        backend.drawable = surfaces.make(100, 100, SurfaceLifetime::external);
        backend.drawableSampleable = sampleable;
        backend.cornerMaskAttachment = cornerMaskAttachment;
        backend.imageBlocks = imageBlocks;
        backend.programmableBlending = programmableBlending;
        backend.traversalBackend().programmableBlending = programmableBlending;
        backend.rootContext = &root;
        builder.setFrameRecorder(&recorder);
        result = builder.buildFrame(root, backend.drawable, backend);
    }

    /// The frame's schedule, derived from the root list's recorded operations.
    const FrameSchedule &schedule() {
        recorder.scheduleEncodable();
        recorder.finishSchedule();
        return recorder.schedule();
    }

    const RecordingDrawList &list() const { return *backend.rootList; }

    /// Ends the frame as a renderer does (`LayerRenderer::finishFrame`) and builds the next frame of the
    /// same scene with fresh metrics.
    void rebuild() {
        builder.contentAtlases().endFrame();
        builder.filterBindings().clear();
        builder.clearTraversal();
        builder.releaseBackdropBuffers();
        scene.finishBackdropUpdate();
        scene.releaseFrame();
        backend.calls.clear();
        recorder.discard();
        root.frameMetrics = std::make_shared<ipr::FrameMetrics>();
        result = builder.buildFrame(root, backend.drawable, backend);
    }
};

void removedFilterReleasesItsDrawDescription() {
    auto root = layer({0, 0, 100, 100}, false);
    auto child = layer({0, 0, 40, 40}, true);
    auto blur = std::make_shared<ipr::BlurFilter>();
    blur->setRadius(4);
    child->setFilters({blur});
    root->addSublayer(child);
    Frame frame(root);
    std::weak_ptr<ipr::Filter> previous = blur;
    blur.reset();
    child->setFilters({});
    frame.scene.noteChange(*child, ipr::LayerChange::Filters);
    frame.builder.invalidatePreparedFilters(*child, ipr::LayerChange::Filters);
    CHECK(previous.expired());
    frame.rebuild();
    CHECK(previous.expired());
}

/// The frame phases run in order and the root list is always drawn.
void phasesRunInOrder() {
    auto root = layer({0, 0, 100, 100}, false);
    root->addSublayer(layer({0, 0, 20, 20}, true));
    Frame frame(root);
    const std::vector<std::string> expected = {
        "takeUpdateTime", "verifyScene",
        "sceneDidUpdate", "beginComposition",
        "beginAtlasUpdate", "endAtlasUpdate", "drawRootList",
    };
    CHECK(frame.backend.calls == expected);
    CHECK(frame.result.target == frame.backend.drawable);
    CHECK(frame.backend.drawnWithCapture);
    CHECK(frame.root.frameMetrics->analyzedLayers == 2);
}

/// Plain layers are one pass that clears the target and one run holding every entry in painter's
/// order, drawn from their colors; the pass then ends.
void plainSceneIsOnePass() {
    auto root = layer({0, 0, 100, 100}, false);
    root->addSublayer(layer({0, 0, 40, 40}, true));
    root->addSublayer(layer({30, 30, 40, 40}, true));
    auto translucent = layer({60, 10, 20, 20}, true);
    translucent->setOpacity(0.5);
    root->addSublayer(translucent);
    Frame frame(root);
    const auto &list = frame.list();
    // The root's capture is the drawable: source surfaces are settled before any read.
    CHECK((list.calls == std::vector<std::string>{"run clear", "end"}));
    CHECK(list.runs.size() == 1);
    CHECK(list.runs[0].opensPass);
    const auto items = list.runs[0].items();
    CHECK(items.size() == 3);
    if (items.size() == 3) {
        CHECK(near(items[0]->frame.origin.x, 0) && near(items[0]->frame.size.width, 40));
        CHECK(near(items[1]->frame.origin.x, 30) && near(items[1]->frame.origin.y, 30));
        CHECK(near(items[2]->frame.origin.x, 60) && near(items[2]->opacity, 0.5));
        for (const auto &item : items) {
            CHECK(item->solidColor.has_value());
        }
    }
    CHECK(frame.root.frameMetrics->frameTarget == reinterpret_cast<uintptr_t>(frame.backend.drawable->backendObject()));
}

/// An empty scene still clears the target: one run without batches.
void emptySceneClears() {
    Frame frame(layer({0, 0, 100, 100}, false));
    const auto &list = frame.list();
    CHECK((list.calls == std::vector<std::string>{"run clear", "end"}));
    CHECK(list.runs.size() == 1 && list.runs[0].batches.empty());
}

/// A translucent container draws offscreen with its opacity; its pooled raster composites in the
/// pass and returns to the pool only after the pass ends.
void groupOpacityCompositesItsRaster() {
    auto root = layer({0, 0, 100, 100}, false);
    auto group = layer({10, 10, 50, 50}, false);
    group->setOpacity(0.5);
    group->addSublayer(layer({0, 0, 30, 30}, true));
    group->addSublayer(layer({10, 10, 30, 30}, true));
    root->addSublayer(group);
    Frame frame(root);
    const auto &traversal = frame.backend.traversalBackend();
    CHECK((traversal.calls == std::vector<std::string>{"offscreen 1 entries 2"}));
    CHECK(frame.list().runs.size() == 1 && frame.list().runs[0].itemCount() == 1);
    const auto &list = frame.list();
    CHECK((list.calls == std::vector<std::string>{"run clear", "end", "release"}));
    CHECK(list.runs.size() == 1 && list.runs[0].itemCount() == 1);
}

/// An opaque fill that covers an earlier entry hides it: one item drawn, the skip counted.
void coveredEntryIsSkipped() {
    auto root = layer({0, 0, 100, 100}, false);
    root->addSublayer(layer({10, 10, 20, 20}, true));
    root->addSublayer(layer({0, 0, 100, 100}, true));
    Frame frame(root);
    const auto &list = frame.list();
    CHECK(list.runs.size() == 1 && list.runs[0].itemCount() == 1);
    CHECK(frame.root.frameMetrics->occludedEntries == 1);
}

/// A direct, axis-aligned container that clips to rounded bounds over a child that fills it: its
/// in-place corner mask bracket masks all four corners (`FrameBuilder::clipEntriesToRoundedBounds`).
std::shared_ptr<Layer> roundedContainer() {
    auto container = layer({10, 10, 60, 60}, false);
    container->setCornerRadius(10);
    container->setClipToBounds(true);
    container->addSublayer(layer({0, 0, 60, 60}, true));
    return container;
}

/// A corner mask over a drawable that cannot be sampled draws the frame into the backend's frame
/// target, which captures read.
void cornerMaskUsesFrameTarget() {
    auto root = layer({0, 0, 100, 100}, false);
    root->addSublayer(roundedContainer());
    Frame frame(root, false);
    CHECK(frame.result.target == frame.backend.ownedTarget);
    CHECK(frame.backend.drawnTarget == frame.backend.ownedTarget);
    CHECK(frame.backend.drawnWithCapture);
    CHECK(frame.root.frameMetrics->cornerMaskFrameTargets == 1);
    // A sampleable drawable needs none.
    Frame direct(root, true);
    CHECK(direct.result.target == direct.backend.drawable);
    CHECK(direct.root.frameMetrics->cornerMaskFrameTargets == 0);
    // A container without rounded corners masks nothing.
    auto plain = layer({0, 0, 100, 100}, false);
    plain->addSublayer(layer({0, 0, 20, 20}, true));
    Frame unmasked(plain, false);
    CHECK(unmasked.result.target == unmasked.backend.drawable);
}

/// The packed route saves the corners after ending the destination's pass, draws the children in a
/// pass that loads it, restores from the copy and returns it; the aliased route copies the corners
/// into the pass's attachment, draws the children in that pass and restores from the attachment.
void cornerMaskRoutes() {
    auto root = layer({0, 0, 100, 100}, false);
    root->addSublayer(roundedContainer());
    Frame packed(root);
    CHECK(packed.list().calls == (std::vector<std::string>{
        "run clear", "end", "save corners 4", "run load", "restore corners 4 from copy", "release", "end",
    }));
    CHECK(packed.root.frameMetrics->cornerMasks == 1);
    CHECK(packed.root.frameMetrics->cornerMaskRegions == 4);
    CHECK(packed.root.frameMetrics->cornerMaskAliases == 0);

    Frame aliased(root, true, true);
    CHECK(aliased.list().calls == (std::vector<std::string>{
        "run clear", "copy corners 4", "run load", "restore corners 4 from attachment", "end",
    }));
    // The children drew within the pass the copy aliases.
    CHECK(aliased.list().runs.size() == 2 && !aliased.list().runs[1].opensPass);
    CHECK(aliased.root.frameMetrics->cornerMasks == 1);
    CHECK(aliased.root.frameMetrics->cornerMaskAliases == 1);
}

/// A draw list fixture: a target, a capture of it and the list's backend.
struct List {
    Surfaces surfaces;
    SceneSnapshot scene;
    FrameBuilder builder{scene};
    ipr::RenderContext context;
    SurfaceRef target;
    CaptureTarget capture;
    std::unique_ptr<RecordingDrawList> backend;

    List() {
        context.frameMetrics = std::make_shared<ipr::FrameMetrics>();
        target = surfaces.make(100, 100, SurfaceLifetime::external);
        capture = {target, ipr::Size{100, 100}, ipr::Point{}};
        backend = std::make_unique<RecordingDrawList>(context, surfaces);
    }

    void draw(const ContentList &contents, bool withCapture = true, ContentList *kept = nullptr, bool loads = false) {
        DrawListRequest request;
        request.contents = &contents;
        request.target = target;
        request.capture = withCapture ? &capture : nullptr;
        request.keptPassReleases = kept;
        request.loadsTarget = loads;
        builder.drawList(request, *backend);
    }
};

/// A content layer under a backdrop layer, both in the root.
std::shared_ptr<Layer> backdropScene(std::shared_ptr<ipr::BackdropLayer> &backdrop) {
    auto root = layer({0, 0, 100, 100}, false);
    root->addSublayer(layer({0, 0, 60, 60}, true));
    backdrop = std::make_shared<ipr::BackdropLayer>();
    backdrop->setFrame({20, 20, 40, 40});
    root->addSublayer(backdrop);
    return root;
}

/// A backdrop is captured right before its member is drawn (`FrameBuilder::captureBackdrop`): the run
/// before it clears, the copy reads the target as drawn so far, the member ends the pass (a
/// frame-target segment) and draws up from its buffer in the run after it, which loads. The buffer is
/// kept past the frame.
void backdropIsCapturedBeforeItsMember() {
    std::shared_ptr<ipr::BackdropLayer> backdrop;
    Frame frame(backdropScene(backdrop));
    const auto &list = frame.list();
    CHECK((list.calls == std::vector<std::string>{"run clear", "copy render", "retain", "end", "run load", "end"}));
    CHECK(list.runs.size() == 2);
    if (list.runs.size() == 2) {
        CHECK(list.runs[0].itemCount() == 1);
        CHECK(list.runs[1].itemCount() == 1 && list.runs[1].opensPass && list.runs[1].load == LoadAction::load);
    }
    CHECK(frame.root.frameMetrics->backdropCaptures == 1);
    CHECK(list.copies.size() == 1);
    if (!list.copies.empty()) {
        const auto &copy = list.copies[0];
        // At full scale: direct copy, nearest sampling from the drawable.
        CHECK(copy.mode == BackdropDownsampleMode::None && copy.filter == ipr::ContentFilter::Nearest);
        CHECK(copy.source == frame.backend.drawable);
        CHECK(!copy.vertices.empty() && copy.vertices.size() % 6 == 0);
    }
}

/// The built frame's schedule: the capture reads the target between its two segments and is
/// attributed to the backdrop; it depends on the first segment, and the member's segment on the capture
/// (it samples the buffer the capture wrote). The drawable ends presented.
void backdropFrameSchedules() {
    std::shared_ptr<ipr::BackdropLayer> backdrop;
    Frame frame(backdropScene(backdrop));
    const FrameSchedule &schedule = frame.schedule();
    const auto &operations = frame.recorder.operations();
    CHECK(operations.size() == 3);
    if (operations.size() != 3) {
        return;
    }
    CHECK(operations[1].reason == ipr::RenderPassReason::backdrop && operations[1].output != frame.backend.drawable);
    CHECK(schedule.passes.size() == 3);
    CHECK(schedule.segments.size() == 2);
    if (schedule.segments.size() == 2) {
        CHECK(schedule.segments[0].pass == 0 && schedule.segments[1].pass == 2 && schedule.segments[1].separatedBy == 1);
    }
    bool captureAfterSegment = false;
    bool memberAfterCapture = false;
    for (const OperationDependency &dependency : schedule.dependencies) {
        captureAfterSegment = captureAfterSegment || (dependency.from == 0 && dependency.to == 1 && dependency.kind == DependencyKind::readAfterWrite);
        memberAfterCapture = memberAfterCapture || (dependency.from == 1 && dependency.to == 2 && dependency.kind == DependencyKind::readAfterWrite);
    }
    CHECK(captureAfterSegment && memberAfterCapture);
    CHECK(schedule.presents && schedule.presentation.after == ResourceUsage::present);
    CHECK(schedule.resources[schedule.presentation.resource].identity == frame.backend.drawable->resourceIdentity());
    CHECK(frame.recorder.attributionDepth() == 0);
}

/// A frame no damage reached draws the member from the buffer it kept, before the target's pass opens
/// (early retention), and captures nothing; damage beneath it recaptures, returning the kept surface
/// to the pool first.
void keptBackdropIsRetainedEarly() {
    std::shared_ptr<ipr::BackdropLayer> backdrop;
    auto root = backdropScene(backdrop);
    Frame frame(root);
    frame.rebuild();
    const auto &kept = frame.list();
    CHECK((kept.calls == std::vector<std::string>{"run clear", "end"}));
    CHECK(kept.runs.size() == 1 && kept.runs[0].itemCount() == 2);
    CHECK(frame.root.frameMetrics->earlyRetainedGroups == 1);
    CHECK(frame.root.frameMetrics->backdropCaptures == 0);

    const auto &under = root->sublayers()[0];
    under->setOpacity(0.5);
    // A renderer's observer reports the change to the scene (`LayerRenderer::layerDidChange`).
    frame.scene.noteChange(*under, ipr::LayerChange::Composition);
    frame.rebuild();
    const auto &recaptured = frame.list();
    CHECK((recaptured.calls == std::vector<std::string>{"run clear", "return", "copy render", "retain", "end", "run load", "end"}));
    CHECK(frame.root.frameMetrics->earlyRetainedGroups == 0);
    CHECK(frame.root.frameMetrics->backdropCaptures == 1);
}

void backdropRecapturesOnlyChangedSourcePixels() {
    for (const bool imageBlocks : {false, true}) {
        auto root = layer({0, 0, 100, 100}, false);
        auto under = layer({40, 40, 6, 8}, true);
        auto above = layer({40, 40, 3, 3}, true);
        auto backdrop = std::make_shared<ipr::BackdropLayer>();
        backdrop->setFrame({12, 12, 76, 76});
        backdrop->setScale(1);
        root->addSublayer(under);
        root->addSublayer(backdrop);
        root->addSublayer(above);
        Frame frame(root, true, false, imageBlocks);
        CHECK(frame.list().copies.size() == 1);
        const auto first = frame.list().copies.at(0).surface;
        above->setOpacity(0.5);
        frame.scene.noteChange(*above, ipr::LayerChange::Composition);
        frame.rebuild();
        CHECK(frame.list().copies.empty());
        under->setOpacity(0.5);
        frame.scene.noteChange(*under, ipr::LayerChange::Composition);
        frame.rebuild();
        CHECK(frame.list().copies.size() == 1);
        const auto &copy = frame.list().copies.at(0);
        CHECK(copy.surface == first);
        CHECK(copy.updateBounds.has_value());
        CHECK(frame.root.frameMetrics->partialBackdropCaptures == 1);
        CHECK(frame.root.frameMetrics->backdropCapturePixels > 0);
        CHECK(frame.root.frameMetrics->backdropCapturePixels < 76 * 76);
        if (imageBlocks) {
            CHECK(!copy.clears && !copy.records.empty());
        }
        backdrop->setPosition({60, 50});
        frame.scene.noteChange(*backdrop, ipr::LayerChange::Layout);
        frame.rebuild();
        CHECK(frame.root.frameMetrics->backdropCaptures == 1);
        CHECK(frame.root.frameMetrics->partialBackdropCaptures == 0);
    }
}

/// The copy's form follows the device: the compute form with image blocks, its records covering the
/// buffer and dispatched in 32-texel tiles; the render form without.
void backdropCopyFormFollowsImageBlocks() {
    std::shared_ptr<ipr::BackdropLayer> backdrop;
    Frame frame(backdropScene(backdrop), true, false, true);
    const auto &list = frame.list();
    CHECK((list.calls == std::vector<std::string>{"run clear", "copy compute", "retain", "end", "run load", "end"}));
    if (!list.copies.empty()) {
        const auto &copy = list.copies[0];
        CHECK(copy.form == BackdropCopyForm::Compute && !copy.records.empty() && copy.clears);
        CHECK(copy.dispatch.x0 % 32 == 0 && copy.dispatch.x1 % 32 == 0 && copy.dispatch.x1 > copy.dispatch.x0);
        CHECK(copy.mode == BackdropDownsampleMode::None);
    }
}

/// Two members of one named group: the first captures, the second draws up from the same buffer in the
/// open pass, so the group is captured once and one run holds both members.
void groupMembersDrawUpInPass() {
    std::shared_ptr<ipr::BackdropLayer> first;
    auto root = backdropScene(first);
    first->setGroupName(std::string("glass"));
    auto second = std::make_shared<ipr::BackdropLayer>();
    second->setFrame({50, 50, 30, 30});
    second->setGroupName(std::string("glass"));
    root->addSublayer(second);
    Frame frame(root);
    const auto &list = frame.list();
    CHECK((list.calls == std::vector<std::string>{"run clear", "copy render", "retain", "end", "run load", "end"}));
    CHECK(list.runs.size() == 2 && list.runs[1].itemCount() == 2);
    CHECK(frame.root.frameMetrics->backdropCaptures == 1);
}

/// A backdrop with a sublayer draws its draw-up and the sublayer into a raster of its own, which the
/// list composites.
void backdropWithSublayerDrawsIntoItsOwnSurface() {
    std::shared_ptr<ipr::BackdropLayer> backdrop;
    auto root = backdropScene(backdrop);
    backdrop->addSublayer(layer({5, 5, 10, 10}, true));
    Frame frame(root);
    const auto &list = frame.list();
    CHECK((list.calls == std::vector<std::string>{"run clear", "copy render", "retain", "end", "group list 2", "run load", "end", "release"}));
    CHECK(list.runs.size() == 2 && list.runs[1].itemCount() == 1);
}

/// A member that filters in place (one vibrant color matrix, `allowsInPlaceFiltering`) composites into
/// the open pass: nothing is captured and the pass does not end.
void inPlaceBackdropCompositesInThePass() {
    std::shared_ptr<ipr::BackdropLayer> backdrop;
    auto root = backdropScene(backdrop);
    backdrop->setAllowsInPlaceFiltering(true);
    // An identity matrix leaves SDR input unchanged and is not composited; this one darkens.
    auto vibrant = std::make_shared<ipr::VibrantColorMatrixFilter>();
    ipr::ColorMatrix matrix;
    matrix.m11 = matrix.m22 = matrix.m33 = 0.5f;
    vibrant->setColorMatrix(matrix);
    backdrop->setFilters({vibrant});
    Frame frame(root);
    const auto &list = frame.list();
    CHECK((list.calls == std::vector<std::string>{"run clear", "in place", "end"}));
    CHECK(frame.root.frameMetrics->backdropCaptures == 0);
    CHECK(frame.root.frameMetrics->inPlaceBackdropStages == 1);
}

/// A list that keeps its pass for the caller leaves it open and hands back what it consumed; a list
/// that loads its target with nothing to draw records nothing.
void keptPassStaysOpen() {
    List list;
    ContentList kept;
    auto raster = entry({0, 0, 10, 10}, list.surfaces.make(16, 16), true);
    list.draw({raster}, false, &kept);
    CHECK((list.backend->calls == std::vector<std::string>{"run clear"}));
    CHECK(list.backend->passOpen);
    CHECK(kept.size() == 1 && kept[0] == raster);

    List empty;
    empty.draw({}, false, nullptr, true);
    CHECK(empty.backend->runs.empty());
}

/// The bands of colour 0 a list draws after an entry whose blend needs a transparent source, in its mode, from
/// a recorded run's items after `first`.
std::vector<Rect> restBands(const RecordingDrawList &backend, size_t first, ipr::CompositingMode mode) {
    std::vector<Rect> bands;
    size_t index = 0;
    for (const auto &run : backend.runs) {
        for (const auto &item : run.items()) {
            if (index++ < first) {
                continue;
            }
            const bool clear = item->solidColor && *item->solidColor == std::array<double, 4>{0, 0, 0, 0};
            if (clear && item->compositingMode == mode) {
                bands.push_back(item->frame);
            }
        }
    }
    return bands;
}

double area(const std::vector<Rect> &rects) {
    double total = 0;
    for (const auto &rect : rects) {
        total += rect.size.width * rect.size.height;
    }
    return total;
}

/// A destination-in or multiply entry also clears the rest of its clip within the target; a source-over or
/// destination-out entry does not.
void transparentSourceRestIsCleared() {
    {
        List list;
        auto mask = entry({20, 20, 40, 40});
        mask->compositingMode = ipr::CompositingMode::DestinationIn;
        mask->transparentSourceClip = Rect{10, 10, 80, 80};
        list.draw({entry({0, 0, 100, 100}), mask}, false);
        const auto bands = restBands(*list.backend, 2, ipr::CompositingMode::DestinationIn);
        CHECK(bands == (std::vector<Rect>{{10, 10, 80, 10}, {10, 60, 80, 30}, {10, 20, 10, 40}, {60, 20, 30, 40}}));
        CHECK(area(bands) + 40 * 40 == 80 * 80);
    }
    {
        // Without a clip the rest is the target's.
        List list;
        auto tint = entry({20, 20, 40, 40});
        tint->compositingMode = ipr::CompositingMode::Multiply;
        list.draw({entry({0, 0, 100, 100}), tint}, false);
        const auto bands = restBands(*list.backend, 2, ipr::CompositingMode::Multiply);
        CHECK(bands.size() == 4 && area(bands) + 40 * 40 == 100 * 100);
    }
    {
        // An entry outside its clip clears the whole clip.
        List list;
        auto mask = entry({70, 70, 10, 10});
        mask->compositingMode = ipr::CompositingMode::DestinationIn;
        mask->transparentSourceClip = Rect{0, 0, 50, 50};
        list.draw({mask}, false);
        CHECK(restBands(*list.backend, 1, ipr::CompositingMode::DestinationIn) == (std::vector<Rect>{{0, 0, 50, 50}}));
    }
    for (const auto mode : {ipr::CompositingMode::SourceOver, ipr::CompositingMode::DestinationOut}) {
        List list;
        auto plain = entry({20, 20, 40, 40});
        plain->compositingMode = mode;
        plain->transparentSourceClip = Rect{10, 10, 80, 80};
        list.draw({plain}, false);
        CHECK(list.backend->runs.size() == 1 && list.backend->runs[0].itemCount() == 1);
    }
}

/// A destination-in layer is drawn as a group whose entry carries the clip of the context it is drawn in, the
/// root's target here, its superlayer not allowing group blending: the root target outside it is cleared. With
/// group blending the superlayer is a group of its own and the rest is cleared in its surface, not in the target.
void destinationInLayerClearsTheRoot() {
    auto root = layer({0, 0, 100, 100}, false);
    root->setAllowsGroupBlending(false);
    root->addSublayer(layer({0, 0, 100, 100}, true));
    auto mask = layer({20, 20, 40, 40}, true);
    mask->setCompositingMode(ipr::CompositingMode::DestinationIn);
    root->addSublayer(mask);
    {
        Frame frame(root);
        const auto bands = restBands(frame.list(), 0, ipr::CompositingMode::DestinationIn);
        CHECK(bands.size() == 4);
        CHECK(area(bands) + 40 * 40 == 100 * 100);
    }
    root->setAllowsGroupBlending(true);
    Frame frame(root);
    CHECK(restBands(frame.list(), 0, ipr::CompositingMode::DestinationIn).empty());
}

/// Disjoint ungrouped backdrops capture the same pending background without opening an intermediate
/// loading pass; when an overlapping backdrop forces a flush, the Bernstein wavefront advances a
/// later disjoint backdrop ahead of that flush so both share the resumed pass.
void disjointBackdropsShareResumedPassAndWavefront() {
    auto root = layer({0, 0, 100, 100}, false);
    root->addSublayer(layer({0, 0, 100, 100}, true));
    auto first = std::make_shared<ipr::BackdropLayer>();
    first->setFrame({10, 10, 20, 20});
    root->addSublayer(first);
    auto independent = layer({10, 60, 20, 20}, true);
    root->addSublayer(independent);
    auto second = std::make_shared<ipr::BackdropLayer>();
    second->setFrame({60, 10, 20, 20});
    root->addSublayer(second);

    Frame disjoint(root);
    const auto &disjointList = disjoint.list();
    CHECK((disjointList.calls == std::vector<std::string>{
        "run clear", "copy render", "retain", "end", "copy render", "retain", "run load", "end",
    }));
    CHECK(disjointList.runs.size() == 2);
    if (disjointList.runs.size() == 2) {
        CHECK(disjointList.runs[0].itemCount() == 1);
        CHECK(disjointList.runs[1].itemCount() == 3);
    }

    second->setFrame({20, 10, 20, 20});
    auto third = std::make_shared<ipr::BackdropLayer>();
    third->setFrame({60, 60, 20, 20});
    root->addSublayer(third);
    Frame overlapping(root);
    const auto &overlappingList = overlapping.list();
    CHECK((overlappingList.calls == std::vector<std::string>{
        "run clear", "copy render", "retain", "end", "copy render", "retain", "run load",
        "copy render", "retain", "end", "run load", "end",
    }));
    CHECK(overlappingList.runs.size() == 3);
    if (overlappingList.runs.size() == 3) {
        CHECK(overlappingList.runs[0].itemCount() == 1);
        CHECK(overlappingList.runs[1].itemCount() == 3);
        CHECK(overlappingList.runs[2].itemCount() == 1);
    }
}

/// An off-screen backdrop layer prunes its unconsumed distance-field shape source so no field pass
/// runs outside the viewport; once on-screen, the shape source is evaluated.
void offscreenBackdropPrunesUnconsumedFieldSource() {
    auto root = layer({0, 0, 100, 100}, false);
    auto container = layer({0, 200, 50, 50}, false);
    auto shape = std::make_shared<ipr::SDFLayer>();
    shape->setFrame({0, 0, 50, 50});
    shape->setSmoothness(2.0);
    shape->setEffect(ipr::SDFOutputEffect{});
    auto firstElement = std::make_shared<ipr::SDFElementLayer>();
    firstElement->setFrame({0, 0, 25, 50});
    auto secondElement = std::make_shared<ipr::SDFElementLayer>();
    secondElement->setFrame({25, 0, 25, 50});
    shape->addSublayer(firstElement);
    shape->addSublayer(secondElement);
    container->addSublayer(shape);

    auto backdrop = std::make_shared<ipr::BackdropLayer>();
    backdrop->setFrame({0, 0, 50, 50});
    auto glass = std::make_shared<ipr::GlassBackgroundFilter>();
    glass->setShape(shape);
    backdrop->setFilters({glass});
    container->addSublayer(backdrop);
    root->addSublayer(container);

    Frame offscreen(root);
    CHECK(offscreen.backend.traversalBackend().calls.empty());

    container->setFrame({10, 10, 50, 50});
    Frame onscreen(root);
    const auto &calls = onscreen.backend.traversalBackend().calls;
    const bool evaluatedField = std::any_of(calls.begin(), calls.end(), [](const std::string &call) {
        return call.rfind("sdfField ", 0) == 0;
    });
    CHECK(evaluatedField);
}

/// A vibrant coverage layer whose sole child is a ready textured surface reuses that surface directly
/// as coverage without an intermediate offscreen draw list; multiple children rasterize into a group.
void singleDirectVibrantCoverageSkipsOffscreenSurface() {
    auto root = layer({0, 0, 100, 100}, false);
    root->addSublayer(layer({0, 0, 100, 100}, true));
    auto vibrantLayer = layer({10, 10, 40, 40}, false);
    auto vibrant = std::make_shared<ipr::VibrantColorMatrixFilter>();
    vibrant->setBackdropAware(true);
    ipr::ColorMatrix matrix;
    matrix.m11 = matrix.m22 = matrix.m33 = 0.5f;
    vibrant->setColorMatrix(matrix);
    vibrantLayer->setFilters({vibrant});

    auto childGroup = layer({0, 0, 40, 40}, false);
    childGroup->setIsolatesCompositing(true);
    childGroup->addSublayer(layer({0, 0, 40, 40}, true));
    vibrantLayer->addSublayer(childGroup);
    root->addSublayer(vibrantLayer);

    Frame singleChild(root);
    const auto &singleCalls = singleChild.backend.traversalBackend().calls;
    CHECK((singleCalls == std::vector<std::string>{"offscreen 3 entries 1"}));
    CHECK(singleChild.root.frameMetrics->inPlaceBackdropStages == 1);

    vibrantLayer->addSublayer(layer({5, 5, 10, 10}, true));
    Frame twoChildren(root);
    const auto &multiCalls = twoChildren.backend.traversalBackend().calls;
    CHECK((multiCalls == std::vector<std::string>{"offscreen 3 entries 1", "offscreen 2 entries 2"}));
    CHECK(twoChildren.root.frameMetrics->inPlaceBackdropStages == 1);
}

/// Disjoint rounded-corner backdrop cards separated by sibling vibrant layers coalesce their corner
/// saves, blurred backdrops and restores into one loading pass and their vibrant siblings into a
/// single wavefront pass; with an aliased attachment and programmable blending, each card keeps its
/// zero-pass attachment alias and in-place vibrant stages.
void disjointCornerMaskedBackdropCardsSharePasses() {
    auto root = layer({0, 0, 100, 100}, false);
    root->addSublayer(layer({0, 0, 100, 100}, true));

    ipr::ColorMatrix matrix;
    matrix.m11 = matrix.m22 = matrix.m33 = 0.5f;
    for (const double cardX : {5.0, 55.0}) {
        auto wrapper = layer({cardX, 10, 40, 60}, false);
        wrapper->setCornerRadius(8);
        wrapper->setClipToBounds(true);
        auto backdrop = std::make_shared<ipr::BackdropLayer>();
        backdrop->setFrame({0, 0, 40, 60});
        backdrop->setScale(0.25);
        auto blur = std::make_shared<ipr::BlurFilter>();
        blur->setRadius(20);
        blur->setNormalizesEdges(true);
        backdrop->setFilters({blur});
        wrapper->addSublayer(backdrop);
        root->addSublayer(wrapper);

        for (const double vibrantY : {14.0, 34.0}) {
            auto vibrantLayer = layer({cardX, vibrantY, 40, 12}, false);
            auto vibrant = std::make_shared<ipr::VibrantColorMatrixFilter>();
            vibrant->setBackdropAware(true);
            vibrant->setColorMatrix(matrix);
            vibrantLayer->setFilters({vibrant});
            vibrantLayer->addSublayer(layer({4, 2, 24, 8}, true));
            root->addSublayer(vibrantLayer);
        }
    }

    Frame packed(root, true, false, false, false);
    const auto &packedList = packed.list();
    CHECK(packed.root.frameMetrics->cornerMasks == 2);
    CHECK(packed.root.frameMetrics->cornerMaskRegions == 8);
    CHECK(packed.root.frameMetrics->cornerMaskAliases == 0);
    CHECK(packedList.copies.size() == 2);
    CHECK(packedList.runs.size() == 3);
    if (packedList.runs.size() == 3) {
        CHECK(packedList.runs[0].itemCount() == 1);
        CHECK(packedList.runs[1].itemCount() == 2);
        CHECK(packedList.runs[2].itemCount() == 4);
    }
    const size_t saveCount = (size_t)std::count(packedList.calls.begin(), packedList.calls.end(), "save corners 8");
    const size_t restoreCount = (size_t)std::count(
        packedList.calls.begin(),
        packedList.calls.end(),
        "restore corners 8 from copy"
    );
    CHECK(saveCount == 1);
    CHECK(restoreCount == 1);

    auto plainRounded = layer({5, 75, 40, 20}, false);
    plainRounded->setCornerRadius(6);
    plainRounded->setClipToBounds(true);
    plainRounded->addSublayer(layer({0, 0, 40, 20}, true));
    root->addSublayer(plainRounded);

    Frame masked(root, true, true, false, true);
    CHECK(masked.root.frameMetrics->cornerMasks == 3);
    CHECK(masked.root.frameMetrics->cornerMaskAliases == 1);
    CHECK(masked.root.frameMetrics->inPlaceBackdropStages == 4);
    CHECK(masked.list().runs.size() == 3);
    if (masked.list().runs.size() == 3) {
        CHECK(masked.list().runs[0].itemCount() == 1);
        CHECK(masked.list().runs[1].itemCount() == 2);
        CHECK(!masked.list().runs[2].opensPass);
    }
}

/// Without programmable blending, a vibrant layer that samples the destination flushes any pending
/// clear and overlapping backdrop writes before reading the target, while disjoint vibrant siblings
/// still coalesce into one composite pass.
void destinationSampledVibrantFlushesPrecedingWrites() {
    ipr::ColorMatrix matrix;
    matrix.m11 = matrix.m22 = matrix.m33 = 0.5f;

    auto emptyBackgroundRoot = layer({0, 0, 100, 100}, false);
    auto firstVibrant = layer({10, 10, 40, 20}, false);
    auto vibrantFilter = std::make_shared<ipr::VibrantColorMatrixFilter>();
    vibrantFilter->setBackdropAware(true);
    vibrantFilter->setColorMatrix(matrix);
    firstVibrant->setFilters({vibrantFilter});
    firstVibrant->addSublayer(layer({0, 0, 40, 20}, true));
    emptyBackgroundRoot->addSublayer(firstVibrant);

    Frame clearFirst(emptyBackgroundRoot, true, false, false, false);
    const auto &clearCalls = clearFirst.list().calls;
    CHECK((clearCalls == std::vector<std::string>{"run clear", "end", "run load", "end", "release"}));
    CHECK(clearFirst.list().runs.size() == 2);
    if (clearFirst.list().runs.size() == 2) {
        CHECK(clearFirst.list().runs[0].load == LoadAction::clear);
        CHECK(clearFirst.list().runs[0].itemCount() == 0);
        CHECK(clearFirst.list().runs[1].load == LoadAction::load);
        CHECK(clearFirst.list().runs[1].itemCount() == 1);
    }

    auto root = layer({0, 0, 100, 100}, false);
    root->addSublayer(layer({0, 0, 100, 100}, true));

    auto backdrop = std::make_shared<ipr::BackdropLayer>();
    backdrop->setFrame({10, 10, 80, 40});
    root->addSublayer(backdrop);

    for (const double x : {15.0, 55.0}) {
        auto vibrantLayer = layer({x, 15, 25, 20}, false);
        auto filter = std::make_shared<ipr::VibrantColorMatrixFilter>();
        filter->setBackdropAware(true);
        filter->setColorMatrix(matrix);
        vibrantLayer->setFilters({filter});
        vibrantLayer->addSublayer(layer({0, 0, 25, 20}, true));
        root->addSublayer(vibrantLayer);
    }

    Frame ordered(root, true, false, false, false);
    const auto &orderedCalls = ordered.list().calls;
    CHECK((orderedCalls == std::vector<std::string>{
        "run clear", "copy render", "retain", "end", "run load", "end", "run load", "end", "release", "release",
    }));
    CHECK(ordered.list().runs.size() == 3);
    if (ordered.list().runs.size() == 3) {
        CHECK(ordered.list().runs[0].itemCount() == 1);
        CHECK(ordered.list().runs[1].itemCount() == 1);
        CHECK(ordered.list().runs[2].itemCount() == 2);
    }
}

/// An off-screen SDF source field whose element container is replayed through a portal inside a
/// visible highlight SDF layer stays live while the highlight is visible, and is pruned once both
/// consumers leave the viewport.
void sdfPortalCopyRetainsOffscreenSourceField() {
    auto root = layer({0, 0, 100, 100}, false);
    auto group = layer({10, -55, 50, 80}, false);

    auto shape = std::make_shared<ipr::SDFLayer>();
    shape->setFrame({0, 0, 50, 40});
    shape->setSmoothness(2.0);
    shape->setEffect(ipr::SDFOutputEffect{});
    shape->setCompositesInParent(false);
    auto elementContainer = layer({0, 0, 50, 40}, false);
    auto firstElement = std::make_shared<ipr::SDFElementLayer>();
    firstElement->setFrame({0, 0, 25, 40});
    auto secondElement = std::make_shared<ipr::SDFElementLayer>();
    secondElement->setFrame({25, 0, 25, 40});
    elementContainer->addSublayer(firstElement);
    elementContainer->addSublayer(secondElement);
    shape->addSublayer(elementContainer);
    group->addSublayer(shape);

    auto backdrop = std::make_shared<ipr::BackdropLayer>();
    backdrop->setFrame({0, 0, 50, 40});
    auto glass = std::make_shared<ipr::GlassBackgroundFilter>();
    glass->setShape(shape);
    backdrop->setFilters({glass});
    group->addSublayer(backdrop);

    auto highlight = std::make_shared<ipr::SDFLayer>();
    highlight->setFrame({0, 0, 50, 80});
    highlight->setSmoothness(2.0);
    highlight->setEffect(ipr::SDFKeyFillHighlightEffect{});
    auto portal = std::make_shared<ipr::PortalLayer>();
    portal->setFrame({0, 30, 50, 40});
    portal->setSourceLayer(elementContainer);
    highlight->addSublayer(portal);
    group->addSublayer(highlight);
    root->addSublayer(group);

    Frame partial(root);
    const NodeID shapeNode = partial.scene.nodeID(shape);
    const NodeID highlightNode = partial.scene.nodeID(highlight);
    const auto &partialCalls = partial.backend.traversalBackend().calls;
    const bool evaluatedSource = std::find(
        partialCalls.begin(),
        partialCalls.end(),
        "sdfField " + std::to_string(shapeNode)
    ) != partialCalls.end();
    const bool evaluatedHighlight = std::find(
        partialCalls.begin(),
        partialCalls.end(),
        "sdfField " + std::to_string(highlightNode)
    ) != partialCalls.end();
    CHECK(evaluatedSource);
    CHECK(evaluatedHighlight);

    group->setFrame({10, -120, 50, 80});
    Frame fullyOffscreen(root);
    CHECK(fullyOffscreen.backend.traversalBackend().calls.empty());
}

/// A hidden sublayer inside a rounded clipping container does not prevent `drawsOwnRoundedShapes`,
/// avoiding corner mask save/restore passes until the sublayer composites visibly.
void hiddenSublayerDoesNotBlockOwnRoundedShapes() {
    auto root = layer({0, 0, 100, 100}, false);
    root->addSublayer(layer({0, 0, 100, 100}, true));

    auto card = layer({10, 10, 40, 40}, false);
    card->setBackgroundColor({0.2f, 0.4f, 0.8f, 1.0f});
    card->setCornerRadius(10);
    card->setClipToBounds(true);

    auto hiddenWallpaper = layer({0, 0, 40, 40}, true);
    hiddenWallpaper->setCompositesInParent(false);
    card->addSublayer(hiddenWallpaper);

    auto backdrop = std::make_shared<ipr::BackdropLayer>();
    backdrop->setFrame({10, 10, 40, 40});
    backdrop->setCompositesInParent(false);
    card->addSublayer(backdrop);
    root->addSublayer(card);

    Frame hiddenFrame(root, true, false, false, false);
    CHECK(hiddenFrame.root.frameMetrics->cornerMasks == 0);
    CHECK(hiddenFrame.scene.nodes()[hiddenFrame.scene.nodeID(card)].drawsOwnRoundedShapes);

    hiddenWallpaper->setCompositesInParent(true);
    backdrop->setCompositesInParent(true);
    Frame visibleFrame(root, true, false, false, false);
    CHECK(visibleFrame.root.frameMetrics->cornerMasks == 1);
    CHECK(!visibleFrame.scene.nodes()[visibleFrame.scene.nodeID(card)].drawsOwnRoundedShapes);
}

/// Without programmable blending, a bounded solid + stacked vibrant chain inside a large target
/// copies into a small local target instead of splitting the full target into multiple passes.
void localVibrantClusterComposesIntoSmallTarget() {
    auto root = layer({0, 0, 256, 256}, false);
    root->addSublayer(layer({0, 0, 256, 256}, true));

    auto card = layer({20, 20, 40, 40}, true);
    root->addSublayer(card);

    ipr::ColorMatrix matrix;
    matrix.m11 = matrix.m22 = matrix.m33 = 0.5f;
    for (int i = 0; i < 2; ++i) {
        auto vibrantLayer = layer({24, 24, 32, 32}, false);
        auto filter = std::make_shared<ipr::VibrantColorMatrixFilter>();
        filter->setBackdropAware(true);
        filter->setColorMatrix(matrix);
        vibrantLayer->setFilters({filter});
        vibrantLayer->addSublayer(layer({0, 0, 32, 32}, true));
        root->addSublayer(vibrantLayer);
    }

    Surfaces surfaces;
    SceneSnapshot scene;
    FrameBuilder builder{scene};
    FrameRecorder recorder;
    ipr::RenderContext rootContext;
    rootContext.targetSize = {256, 256};
    rootContext.drawablePixelSize = {256, 256};
    rootContext.targetBounds = Rect{0, 0, 256, 256};
    rootContext.clipRect = Rect{0, 0, 256, 256};
    rootContext.frameMetrics = std::make_shared<ipr::FrameMetrics>();
    RecordingFrame backend(scene, builder, root, surfaces);
    backend.drawable = surfaces.make(256, 256, SurfaceLifetime::external);
    backend.drawableSampleable = true;
    backend.programmableBlending = false;
    backend.supportsLocalBlit = true;
    backend.traversalBackend().programmableBlending = false;
    backend.rootContext = &rootContext;
    builder.setFrameRecorder(&recorder);
    builder.buildFrame(rootContext, backend.drawable, backend);

    const auto &calls = backend.rootList->calls;
    const size_t copyRegions = (size_t)std::count_if(calls.begin(), calls.end(), [](const std::string &call) {
        return call.rfind("copy region ", 0) == 0;
    });
    const size_t nestedCalls = (size_t)std::count_if(calls.begin(), calls.end(), [](const std::string &call) {
        return call.rfind("nested ", 0) == 0;
    });
    CHECK(copyRegions == 2);
    CHECK(nestedCalls == 1);
    CHECK(backend.rootList->runs.size() == 1);
}

/// Without programmable blending, disjoint destination-sampled vibrant siblings pack into one shared
/// vibrant batch atlas pass and one composite run.
void siblingVibrantGroupsBatchIntoOneAtlas() {
    auto root = layer({0, 0, 100, 100}, false);
    root->addSublayer(layer({0, 0, 100, 100}, true));

    ipr::ColorMatrix matrix;
    matrix.m11 = matrix.m22 = matrix.m33 = 0.5f;
    for (const double x : {6.0, 36.0, 66.0}) {
        auto vibrantLayer = layer({x, 20, 24, 24}, false);
        auto filter = std::make_shared<ipr::VibrantColorMatrixFilter>();
        filter->setBackdropAware(true);
        filter->setColorMatrix(matrix);
        vibrantLayer->setFilters({filter});
        vibrantLayer->addSublayer(layer({0, 0, 24, 24}, true));
        root->addSublayer(vibrantLayer);
    }

    Surfaces surfaces;
    SceneSnapshot scene;
    FrameBuilder builder{scene};
    FrameRecorder recorder;
    ipr::RenderContext rootContext;
    rootContext.targetSize = {100, 100};
    rootContext.drawablePixelSize = {100, 100};
    rootContext.targetBounds = Rect{0, 0, 100, 100};
    rootContext.clipRect = Rect{0, 0, 100, 100};
    rootContext.frameMetrics = std::make_shared<ipr::FrameMetrics>();
    RecordingFrame backend(scene, builder, root, surfaces);
    backend.drawable = surfaces.make(100, 100, SurfaceLifetime::external);
    backend.drawableSampleable = true;
    backend.programmableBlending = false;
    backend.vibrantBatching = true;
    backend.traversalBackend().programmableBlending = false;
    backend.rootContext = &rootContext;
    builder.setFrameRecorder(&recorder);
    builder.buildFrame(rootContext, backend.drawable, backend);

    const auto &calls = backend.rootList->calls;
    const size_t batchCalls = (size_t)std::count(calls.begin(), calls.end(), "vibrant batch 3");
    CHECK(batchCalls == 1);
    CHECK(backend.rootList->runs.size() == 2);
    if (backend.rootList->runs.size() == 2) {
        CHECK(backend.rootList->runs[1].itemCount() == 3);
    }
}

/// Sibling shared-group material backdrops (`LuminanceCurveMap + ColorMatrix + Blur(normalizesEdges)`)
/// coalesce into one `drawMaterialBlurBatch` call when the backend supports material blur batching.
void materialBlurGroupsBatchIntoSharedStages() {
    auto root = layer({0, 0, 100, 100}, false);
    root->addSublayer(layer({0, 0, 100, 100}, true));

    const std::array<double, 2> cardXs = {{6.0, 54.0}};
    const std::array<double, 2> curveAmounts = {{0.55, 0.72}};
    for (size_t i = 0; i < cardXs.size(); ++i) {
        auto backdrop = std::make_shared<ipr::BackdropLayer>();
        backdrop->setFrame({cardXs[i], 12, 40, 40});
        backdrop->setGroupName("materials");
        backdrop->setScale(0.25);
        auto curve = std::make_shared<ipr::LuminanceCurveMapFilter>(
            std::array<double, 4>{0.06, 0.94, 0.3, 0.85}, curveAmounts[i]
        );
        auto matrix = std::make_shared<ipr::ColorMatrixFilter>();
        matrix->setColorMatrix(ipr::ColorMatrix::saturation(1.4f + 0.1f * float(i)));
        auto blur = std::make_shared<ipr::BlurFilter>();
        blur->setRadius(20);
        blur->setNormalizesEdges(true);
        backdrop->setFilters({curve, matrix, blur});
        root->addSublayer(backdrop);
    }

    Surfaces surfaces;
    SceneSnapshot scene;
    FrameBuilder builder{scene};
    FrameRecorder recorder;
    ipr::RenderContext rootContext;
    rootContext.targetSize = {100, 100};
    rootContext.drawablePixelSize = {100, 100};
    rootContext.targetBounds = Rect{0, 0, 100, 100};
    rootContext.clipRect = Rect{0, 0, 100, 100};
    rootContext.frameMetrics = std::make_shared<ipr::FrameMetrics>();
    RecordingFrame backend(scene, builder, root, surfaces);
    backend.drawable = surfaces.make(100, 100, SurfaceLifetime::external);
    backend.drawableSampleable = true;
    backend.programmableBlending = false;
    backend.materialBlurBatching = true;
    backend.traversalBackend().programmableBlending = false;
    backend.rootContext = &rootContext;
    builder.setFrameRecorder(&recorder);
    builder.buildFrame(rootContext, backend.drawable, backend);

    const auto &calls = backend.rootList->calls;
    const size_t batchCalls = (size_t)std::count(calls.begin(), calls.end(), "material blur batch 2");
    CHECK(batchCalls == 1);
}

/// An offscreen filtered container (`!capturesTarget && !accumulatesCapture`) whose first child is a
/// nested filtered group capturing the outer backdrop does not emit an empty `draws=0` clear pass.
void nestedBackdropGroupInOffscreenContainerSkipsEmptyClearPass() {
    auto root = layer({0, 0, 100, 100}, false);
    root->addSublayer(layer({0, 0, 100, 100}, true));

    auto outer = layer({10, 10, 60, 60}, false);
    auto outerMatrix = std::make_shared<ipr::ColorMatrixFilter>();
    outerMatrix->setColorMatrix(ipr::ColorMatrix::saturation(1.2f));
    outer->setFilters({outerMatrix});

    auto inner = layer({0, 0, 60, 60}, false);
    auto innerMatrix = std::make_shared<ipr::ColorMatrixFilter>();
    innerMatrix->setColorMatrix(ipr::ColorMatrix::saturation(1.1f));
    inner->setFilters({innerMatrix});

    auto backdrop = std::make_shared<ipr::BackdropLayer>();
    backdrop->setFrame({0, 0, 60, 60});
    inner->addSublayer(backdrop);
    outer->addSublayer(inner);
    root->addSublayer(outer);

    Surfaces surfaces;
    SceneSnapshot scene;
    FrameBuilder builder{scene};
    FrameRecorder recorder;
    ipr::RenderContext rootContext;
    rootContext.targetSize = {100, 100};
    rootContext.drawablePixelSize = {100, 100};
    rootContext.targetBounds = Rect{0, 0, 100, 100};
    rootContext.clipRect = Rect{0, 0, 100, 100};
    rootContext.frameMetrics = std::make_shared<ipr::FrameMetrics>();
    RecordingFrame backend(scene, builder, root, surfaces);
    backend.drawable = surfaces.make(100, 100, SurfaceLifetime::external);
    backend.drawableSampleable = true;
    backend.programmableBlending = false;
    backend.executeGroupLists = true;
    backend.traversalBackend().programmableBlending = false;
    backend.rootContext = &rootContext;
    builder.setFrameRecorder(&recorder);
    builder.buildFrame(rootContext, backend.drawable, backend);

    CHECK(!backend.rootList->nestedGroupRuns.empty());
    for (const auto &run : backend.rootList->nestedGroupRuns) {
        CHECK(run.itemCount() > 0);
    }
}

void backdropLumaUpdateRateThrottlesReadbacks() {
    auto root = layer({0, 0, 100, 100}, false);
    auto background = layer({0, 0, 100, 100}, true);
    root->addSublayer(background);
    auto backdrop = std::make_shared<ipr::BackdropLayer>();
    backdrop->setFrame({10, 10, 60, 20});
    backdrop->setTracksLuma(true);
    backdrop->setLumaUpdateRate(0.25);
    backdrop->setLumaChangedHandler([](double) {});
    root->addSublayer(backdrop);

    struct LumaRun {
        size_t captures = 0;
        size_t measurements = 0;
    };
    Frame frame(root, true, false, false, false);
    // First capture (at t = 0) always measures luminance.
    CHECK(frame.root.frameMetrics->backdropCaptures == 1);
    CHECK(frame.list().lumaMeasurements == 1);

    const auto runAt = [&](double time) -> LumaRun {
        frame.backend.now = time;
        frame.rebuild();
        return {
            frame.root.frameMetrics->backdropCaptures,
            frame.list().lumaMeasurements,
        };
    };

    // Changing background within lumaUpdateRate recaptures backdrop but skips GPU luma readback.
    background->setOpacity(0.8);
    frame.scene.noteChange(*background, ipr::LayerChange::Composition);
    const LumaRun throttled = runAt(0.05);
    CHECK(throttled.captures == 1 && throttled.measurements == 0);
    // Once lumaUpdateRate has elapsed, luma is measured again.
    background->setOpacity(0.6);
    frame.scene.noteChange(*background, ipr::LayerChange::Composition);
    const LumaRun elapsed = runAt(0.30);
    CHECK(elapsed.captures == 1 && elapsed.measurements == 1);
    // Changing lumaSubrect with a backdrop recapture measures immediately without waiting for lumaUpdateRate.
    backdrop->setLumaSubrect({4, 4, 20, 12});
    frame.scene.noteChange(*backdrop, ipr::LayerChange::Composition);
    background->setOpacity(0.4);
    frame.scene.noteChange(*background, ipr::LayerChange::Composition);
    const LumaRun subrectMoved = runAt(0.32);
    CHECK(subrectMoved.captures == 1 && subrectMoved.measurements == 1);
}

void distinctSDFLayersShareMatchingFieldSurfaceWithinFrame() {
    auto root = layer({0, 0, 120, 120}, false);
    root->addSublayer(layer({0, 0, 120, 120}, true));

    auto makeElement = []() {
        auto element = std::make_shared<ipr::SDFElementLayer>();
        element->setFrame({20, 20, 60, 40});
        element->setCornerRadius(16);
        element->setCornerCurve(ipr::CornerCurve::Continuous);
        return element;
    };

    auto outputField = std::make_shared<ipr::SDFLayer>();
    outputField->setFrame({0, 0, 120, 120});
    outputField->setGaussianRadius(6.0);
    outputField->setEffect(ipr::SDFOutputEffect{});
    outputField->addSublayer(makeElement());
    root->addSublayer(outputField);

    auto highlightField = std::make_shared<ipr::SDFLayer>();
    highlightField->setFrame({0, 0, 120, 120});
    highlightField->setGaussianRadius(6.0);
    highlightField->setEffect(ipr::SDFKeyFillHighlightEffect{});
    highlightField->addSublayer(makeElement());
    root->addSublayer(highlightField);

    auto displacementField = std::make_shared<ipr::SDFLayer>();
    displacementField->setFrame({0, 0, 120, 120});
    displacementField->setGaussianRadius(6.0);
    displacementField->setEffect(ipr::SDFGlassDisplacementEffect{});
    displacementField->addSublayer(makeElement());
    root->addSublayer(displacementField);

    Frame frame(root, true, false, false, false);
    size_t fieldDraws = 0;
    for (const auto &call : frame.backend.traversalBackend().calls) {
        if (call.rfind("sdfField ", 0) == 0) {
            ++fieldDraws;
        }
    }
    CHECK(fieldDraws == 1);

    // Unblurred multi-element fields also share one field surface when the output field covers the
    // elements' raster domain with cleared exterior padding (despite the effect layer's 1px input border).
    auto unblurredRoot = layer({0, 0, 160, 160}, false);
    unblurredRoot->addSublayer(layer({0, 0, 160, 160}, true));
    auto makePair = [](ipr::SDFLayer &target) {
        auto a = std::make_shared<ipr::SDFElementLayer>();
        a->setFrame({30, 30, 40, 40});
        a->setCornerRadius(10);
        auto b = std::make_shared<ipr::SDFElementLayer>();
        b->setFrame({55, 30, 40, 40});
        b->setCornerRadius(10);
        target.addSublayer(a);
        target.addSublayer(b);
    };
    auto unblurredOutput = std::make_shared<ipr::SDFLayer>();
    unblurredOutput->setFrame({0, 0, 160, 160});
    ipr::SDFOutputEffect outputEffect;
    outputEffect.maximum = 16;
    outputEffect.minimum = -16;
    unblurredOutput->setEffect(outputEffect);
    makePair(*unblurredOutput);
    unblurredRoot->addSublayer(unblurredOutput);

    auto unblurredHighlight = std::make_shared<ipr::SDFLayer>();
    unblurredHighlight->setFrame({0, 0, 160, 160});
    unblurredHighlight->setEffect(ipr::SDFKeyFillHighlightEffect{});
    makePair(*unblurredHighlight);
    unblurredRoot->addSublayer(unblurredHighlight);

    Frame unblurredFrame(unblurredRoot, true, false, false, false);
    size_t unblurredFieldDraws = 0;
    for (const auto &call : unblurredFrame.backend.traversalBackend().calls) {
        if (call.rfind("sdfField ", 0) == 0) {
            ++unblurredFieldDraws;
        }
    }
    CHECK(unblurredFieldDraws == 1);

    // An edge-touching SDF effect layer replayed into two offscreen targets of different widths
    // shares both its field surface and its rendered effect output within the frame.
    auto edgeRoot = layer({0, 0, 100, 100}, false);
    edgeRoot->addSublayer(layer({0, 0, 100, 100}, true));
    auto edgeHighlight = std::make_shared<ipr::SDFLayer>();
    edgeHighlight->setFrame({0, 0, 100, 100});
    edgeHighlight->setGaussianRadius(4.0);
    edgeHighlight->setEffect(ipr::SDFKeyFillHighlightEffect{});
    auto edgeFilter = std::make_shared<ipr::BlurFilter>();
    edgeFilter->setRadius(1.0);
    edgeHighlight->setFilters({edgeFilter});
    auto edgeElem = std::make_shared<ipr::SDFElementLayer>();
    edgeElem->setFrame({72, 10, 28, 40});
    edgeElem->setCornerRadius(10);
    edgeHighlight->addSublayer(edgeElem);
    edgeRoot->addSublayer(edgeHighlight);
    for (const Rect hostFrame : {Rect{0, 0, 100, 100}, Rect{10, 0, 90, 100}}) {
        auto host = layer(hostFrame, false);
        host->setClipToBounds(true);
        host->setOpacity(0.5);
        host->addSublayer(layer({0, 0, hostFrame.size.width, hostFrame.size.height}, true));
        auto portal = std::make_shared<ipr::PortalLayer>();
        portal->setFrame({0, 0, hostFrame.size.width, hostFrame.size.height});
        portal->setSourceLayer(edgeHighlight);
        portal->setHidesSourceLayer(true);
        portal->setMatchesPosition(true);
        portal->setMatchesTransform(true);
        host->addSublayer(portal);
        edgeRoot->addSublayer(host);
    }

    Frame edgeFrame(edgeRoot, true, false, false, false);
    size_t edgeFieldDraws = 0;
    size_t edgeEffectDraws = 0;
    for (const auto &call : edgeFrame.backend.traversalBackend().calls) {
        if (call.rfind("sdfField ", 0) == 0) {
            ++edgeFieldDraws;
        } else if (call.rfind("sdfEffect ", 0) == 0) {
            ++edgeEffectDraws;
        }
    }
    CHECK(edgeFieldDraws == 1);
    CHECK(edgeEffectDraws == 1);
}

void duplicatePortalReplaysSharePureOffscreenRasterWithinFrame() {
    auto root = layer({0, 0, 100, 100}, false);
    auto source = layer({10, 10, 60, 60}, false);
    auto blur = std::make_shared<ipr::BlurFilter>();
    blur->setRadius(4.0);
    source->setFilters({blur});
    source->addSublayer(layer({4, 4, 52, 52}, true));
    root->addSublayer(source);

    auto makePortal = [&](double opacity) {
        auto host = layer({0, 0, 100, 100}, false);
        host->setOpacity(opacity);
        auto portal = std::make_shared<ipr::PortalLayer>();
        portal->setFrame({0, 0, 100, 100});
        portal->setSourceLayer(source);
        portal->setHidesSourceLayer(true);
        portal->setMatchesPosition(true);
        portal->setMatchesTransform(true);
        host->addSublayer(portal);
        return host;
    };

    root->addSublayer(makePortal(0.3));
    root->addSublayer(makePortal(0.7));

    Frame frame(root, true, false, false, false);
    size_t offscreenSourceDraws = 0;
    for (const auto &call : frame.backend.traversalBackend().calls) {
        if (call.rfind("offscreen ", 0) == 0) {
            ++offscreenSourceDraws;
        }
    }
    // `source` is rendered once and reused by the second portal replay.
    CHECK(offscreenSourceDraws == 1);
}

void nonProgrammableRoundedContainerSkipsCornerMaskForSingleCrossingChild() {
    auto root = layer({0, 0, 100, 100}, false);
    root->addSublayer(layer({0, 0, 100, 100}, true));

    auto singleCrossing = layer({10, 10, 60, 60}, false);
    singleCrossing->setCornerRadius(12);
    singleCrossing->setClipToBounds(true);
    singleCrossing->addSublayer(layer({0, 0, 60, 60}, true));
    singleCrossing->addSublayer(layer({18, 18, 24, 24}, true));
    root->addSublayer(singleCrossing);

    Frame direct(root, true, false, false, false);
    CHECK(direct.root.frameMetrics->cornerMasks == 0);

    // Adding a second child that overlaps the curved corner boundary restores corner masking.
    singleCrossing->addSublayer(layer({0, 0, 60, 60}, true));
    Frame masked(root, true, false, false, false);
    CHECK(masked.root.frameMetrics->cornerMasks == 1);
}

/// A single-item backdrop-aware vibrant layer inside an offscreen container samples its accumulated
/// capture surface directly instead of emitting an extra backdrop copy pass first, without trying
/// to composite in-place onto the container's offscreen target surface.
void accumulatedVibrantSkipsBackdropCopy() {
    for (const bool programmable : {false, true}) {
        auto root = layer({0, 0, 100, 100}, false);
        root->addSublayer(layer({0, 0, 100, 100}, true));

        auto container = layer({0, 0, 100, 100}, false);
        container->setOpacity(0.8);
        container->addSublayer(layer({10, 10, 80, 80}, true));

        auto vibrantLayer = layer({20, 20, 40, 20}, false);
        auto vibrant = std::make_shared<ipr::VibrantColorMatrixFilter>();
        vibrant->setBackdropAware(true);
        ipr::ColorMatrix matrix;
        matrix.m11 = matrix.m22 = matrix.m33 = 0.5f;
        vibrant->setColorMatrix(matrix);
        vibrantLayer->setFilters({vibrant});
        vibrantLayer->addSublayer(layer({0, 0, 40, 20}, true));
        container->addSublayer(vibrantLayer);
        root->addSublayer(container);

        Surfaces surfaces;
        SceneSnapshot scene;
        FrameBuilder builder{scene};
        FrameRecorder recorder;
        ipr::RenderContext rootContext;
        rootContext.targetSize = {100, 100};
        rootContext.drawablePixelSize = {100, 100};
        rootContext.targetBounds = Rect{0, 0, 100, 100};
        rootContext.clipRect = Rect{0, 0, 100, 100};
        rootContext.frameMetrics = std::make_shared<ipr::FrameMetrics>();
        RecordingFrame backend(scene, builder, root, surfaces);
        backend.drawable = surfaces.make(100, 100, SurfaceLifetime::external);
        backend.drawableSampleable = true;
        backend.programmableBlending = programmable;
        backend.executeGroupLists = true;
        backend.traversalBackend().programmableBlending = programmable;
        backend.rootContext = &rootContext;
        builder.setFrameRecorder(&recorder);
        builder.buildFrame(rootContext, backend.drawable, backend);

        CHECK(rootContext.frameMetrics->accumulatedCaptures == 1);
        CHECK(rootContext.frameMetrics->backdropCaptures == 0);
        CHECK(rootContext.frameMetrics->inPlaceBackdropStages == 0);
    }
}

} // namespace

int main() {
    return iprtest::runTests({
        {"transparentSourceRestIsCleared", transparentSourceRestIsCleared},
        {"destinationInLayerClearsTheRoot", destinationInLayerClearsTheRoot},
        {"phasesRunInOrder", phasesRunInOrder},
        {"removedFilterReleasesItsDrawDescription", removedFilterReleasesItsDrawDescription},
        {"plainSceneIsOnePass", plainSceneIsOnePass},
        {"emptySceneClears", emptySceneClears},
        {"groupOpacityCompositesItsRaster", groupOpacityCompositesItsRaster},
        {"coveredEntryIsSkipped", coveredEntryIsSkipped},
        {"cornerMaskUsesFrameTarget", cornerMaskUsesFrameTarget},
        {"cornerMaskRoutes", cornerMaskRoutes},
        {"backdropIsCapturedBeforeItsMember", backdropIsCapturedBeforeItsMember},
        {"backdropFrameSchedules", backdropFrameSchedules},
        {"keptBackdropIsRetainedEarly", keptBackdropIsRetainedEarly},
        {"backdropRecapturesOnlyChangedSourcePixels", backdropRecapturesOnlyChangedSourcePixels},
        {"backdropCopyFormFollowsImageBlocks", backdropCopyFormFollowsImageBlocks},
        {"groupMembersDrawUpInPass", groupMembersDrawUpInPass},
        {"backdropWithSublayerDrawsIntoItsOwnSurface", backdropWithSublayerDrawsIntoItsOwnSurface},
        {"inPlaceBackdropCompositesInThePass", inPlaceBackdropCompositesInThePass},
        {"keptPassStaysOpen", keptPassStaysOpen},
        {"disjointBackdropsShareResumedPassAndWavefront", disjointBackdropsShareResumedPassAndWavefront},
        {"offscreenBackdropPrunesUnconsumedFieldSource", offscreenBackdropPrunesUnconsumedFieldSource},
        {"singleDirectVibrantCoverageSkipsOffscreenSurface",
         singleDirectVibrantCoverageSkipsOffscreenSurface},
        {"disjointCornerMaskedBackdropCardsSharePasses", disjointCornerMaskedBackdropCardsSharePasses},
        {"destinationSampledVibrantFlushesPrecedingWrites", destinationSampledVibrantFlushesPrecedingWrites},
        {"sdfPortalCopyRetainsOffscreenSourceField", sdfPortalCopyRetainsOffscreenSourceField},
        {"hiddenSublayerDoesNotBlockOwnRoundedShapes", hiddenSublayerDoesNotBlockOwnRoundedShapes},
        {"localVibrantClusterComposesIntoSmallTarget", localVibrantClusterComposesIntoSmallTarget},
        {"siblingVibrantGroupsBatchIntoOneAtlas", siblingVibrantGroupsBatchIntoOneAtlas},
        {"materialBlurGroupsBatchIntoSharedStages", materialBlurGroupsBatchIntoSharedStages},
        {"nestedBackdropGroupInOffscreenContainerSkipsEmptyClearPass",
         nestedBackdropGroupInOffscreenContainerSkipsEmptyClearPass},
        {"backdropLumaUpdateRateThrottlesReadbacks", backdropLumaUpdateRateThrottlesReadbacks},
        {"distinctSDFLayersShareMatchingFieldSurfaceWithinFrame",
         distinctSDFLayersShareMatchingFieldSurfaceWithinFrame},
        {"duplicatePortalReplaysSharePureOffscreenRasterWithinFrame",
         duplicatePortalReplaysSharePureOffscreenRasterWithinFrame},
        {"nonProgrammableRoundedContainerSkipsCornerMaskForSingleCrossingChild",
         nonProgrammableRoundedContainerSkipsCornerMaskForSingleCrossingChild},
        {"accumulatedVibrantSkipsBackdropCopy", accumulatedVibrantSkipsBackdropCopy},
    });
}
