//
//  Created by ktiays on 2026/11/14.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

// Encoded contents built by Core without a GPU: the content's
// render task is scheduled before the pass that composites it and adds no pass of its own beyond it, its
// pooled surface has the content's pixel size and format, the entry samples only the texels the task drew
// and reads luminance-alpha and opaque contents according to their image formats, a missing
// encoder fails the content visibly, and a new parameter block damages the layer.

#include "Rendering/CompositeBatcher.h"
#include "Rendering/DamageRegion.h"
#include "Rendering/FrameBuilder.h"
#include "Rendering/SceneSnapshot.h"
#include "Scene/EncodedContent.h"
#include "Support/TestProjection.h"
#include "Support/TestShadows.h"
#include "Support/TestSupport.h"
#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

using namespace ipr::rendering;
using ipr::EncodedContent;
using ipr::Layer;
using ipr::PixelFormat;
using ipr::Rect;

namespace {

bool near(double a, double b) {
    return std::fabs(a - b) < 1e-9;
}

const char *formatName(PixelFormat format) {
    switch (format) {
        case PixelFormat::BGRA8Unorm:
            return "BGRA8Unorm";
        case PixelFormat::RGB10A2Unorm:
            return "RGB10A2Unorm";
        case PixelFormat::RG16Float:
            return "RG16Float";
        case PixelFormat::RGBA16Float:
            return "RGBA16Float";
        default:
            return "other";
    }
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


/// The contents of a frame whose layers hold encoded contents: a content is drawn by its task, recorded
/// as a renderer records it (one draw operation that clears the pooled surface and stores it, one native
/// draw), when its encoder is in `encoders`. Pooled surfaces round up to the pool's 64-texel grid. Each
/// acquisition appends "acquire <width>x<height> <format>" and each task "task <encoder> <revision>".
class EncodedContents final : public ContentBackend {
public:
    std::vector<std::string> *calls = nullptr;
    Surfaces *surfaces = nullptr;
    FrameRecorder *recorder = nullptr;
    std::vector<std::string> encoders;
    /// The tasks recorded: their draws, their operations and the attribution each was recorded under.
    std::vector<EncodedContentDraw> draws;
    std::vector<size_t> operations;
    std::vector<Attribution> attributions;

    ContentHandle contentForLayer(const std::shared_ptr<Layer> &layer) override {
        if (!layer || !std::dynamic_pointer_cast<EncodedContent>(layer->content())) {
            return nullptr;
        }
        auto &handle = handles_[layer->content().get()];
        if (!handle) {
            handle = std::make_shared<int>(0);
        }
        return handle;
    }
    ipr::Size preparedSize(const ContentHandle &, double) override { return {0, 0}; }
    ipr::Size preparedRasterSize(const ContentHandle &, double) override { return {0, 0}; }
    std::optional<ipr::Color> prepareSolidFill(const ContentHandle &) override { return std::nullopt; }
    bool isImageContent(const ContentHandle &) override { return false; }
    bool requiresHighPrecisionTexture(const ContentHandle &) override { return false; }
    bool rendersRegions(const ContentHandle &) override { return false; }
    ipr::RenderState preparationState(const ContentHandle &) override { return ipr::RenderState::Ready; }
    bool rendersOpaque(const ContentHandle &) override { return false; }
    SurfaceRef standaloneSurface(const ContentHandle &, ipr::Size, const ipr::RenderContext &) override {
        calls->push_back("standaloneSurface");
        return nullptr;
    }
    SurfaceRef acquireContentSurface(size_t width, size_t height, PixelFormat format) override {
        calls->push_back("acquire " + std::to_string(width) + "x" + std::to_string(height) + " " + formatName(format));
        SurfaceDescription description;
        description.requestedWidth = width;
        description.requestedHeight = height;
        description.allocatedWidth = (width + 63) / 64 * 64;
        description.allocatedHeight = (height + 63) / 64 * 64;
        description.format = format;
        description.usage = ipr::TextureUsage::RenderTarget | ipr::TextureUsage::ShaderRead;
        description.lifetime = SurfaceLifetime::frame;
        return surfaces->registry.add(description, std::make_shared<int>(0));
    }
    bool drawEncodedContent(const ContentHandle &, const EncodedContentDraw &draw) override {
        if (std::find(encoders.begin(), encoders.end(), draw.content->encoder()) == encoders.end()) {
            return false;
        }
        calls->push_back("task " + draw.content->encoder() + " " + std::to_string(draw.parametersRevision));
        const Attribution &attribution = recorder->attribution();
        const size_t index = recorder->append(FrameOperationKind::draw, this, attribution.reason, attribution.owner());
        auto &operation = recorder->operation(index);
        operation.output = draw.target;
        operation.outputWidth = draw.width;
        operation.outputHeight = draw.height;
        operation.load = LoadAction::clear;
        operation.clears = true;
        recorder->appendNativeDrawStep(index);
        operation.ended = true;
        draws.push_back(draw);
        operations.push_back(index);
        attributions.push_back(attribution);
        return true;
    }
    SurfaceRef allocateContentSurface(AtlasKind, size_t, size_t) override { return nullptr; }
    void clearRects(const SurfaceRef &, const std::vector<Rect> &) override {}
    void copyContentSurface(const SurfaceRef &, const SurfaceRef &) override {}
    bool moveWindowPixels(const SurfaceRef &, const SurfaceRef &, const Rect &, const Rect &, const Rect &) override { return false; }
    void beginAtlasUpdate() override { calls->push_back("beginAtlasUpdate"); }
    void endAtlasUpdate() override { calls->push_back("endAtlasUpdate"); }
    void rasterize(const ContentHandle &, const SurfaceRef &, const Rect &, const std::optional<Rect> &, std::function<void(bool)> completion) override {
        calls->push_back("rasterize");
        completion(false);
    }
    void retireSurface(const SurfaceRef &) override {}
    void traceAtlasRefresh(const ContentHandle &, const AtlasSlot &, const AtlasSlotRequest &, bool, bool) override {}

private:
    std::unordered_map<const ipr::LayerContent *, ContentHandle> handles_;
};

/// An offscreen raster's execution: pooled surfaces, a recorded draw list, no filters to run.
class Raster final : public RasterExecution {
public:
    Raster(const ipr::RenderContext &context, Surfaces &surfaces, std::vector<std::string> &calls)
        : context_(context), surfaces_(surfaces), calls_(calls) {}
    const ipr::RenderContext &context() const override { return context_; }
    std::optional<FilterOutput> applyFilter(const std::shared_ptr<ipr::Filter> &, const FilterInputs &) override { return std::nullopt; }
    std::optional<FilterOutput> drawColorMatrix(const FilterChainNode &, const RenderContent &, bool) override { return std::nullopt; }
    void releaseSurface(const SurfaceRef &) override {}
    bool isPlaceholderSurface(const SurfaceRef &) const override { return false; }
    bool supportsProgrammableBlending() const override { return true; }
    SurfaceRef acquireRasterSurface() override {
        return surfaces_.make((size_t)context_.drawablePixelSize.width, (size_t)context_.drawablePixelSize.height);
    }
    void drawList(const ContentList &contents, const SurfaceRef &, const CaptureTarget *) override {
        calls_.push_back("offscreen " + std::to_string(context_.instance) + " entries " + std::to_string(contents.size()));
    }
    SurfaceRef copyOutput(const OutputCopy &) override { return nullptr; }
    SurfaceRef acquireFieldSurface(size_t, size_t) override { return nullptr; }
    SurfaceRef allocateRetainedFieldSurface(const ipr::rendering::PixelBounds &) override { return nullptr; }
    bool drawSDFField(const ipr::rendering::SDFFieldDraw &, const SurfaceRef &) override { return false; }
    ipr::DestinationPrecision destinationPrecision() const override {
        return ipr::DestinationPrecision::Unknown;
    }
    SurfaceRef prepareBlurSource(const RenderContent &, const ipr::rendering::PixelBounds &) override {
        return nullptr;
    }
    ipr::rendering::BlurCapabilities blurCapabilities() const override {
        return {};
    }
    SurfaceRef drawBlur(const ipr::rendering::BlurDraw &) override {
        return nullptr;
    }
    SurfaceRef drawVariableBlur(const ipr::rendering::VariableBlurDraw &) override {
        return nullptr;
    }
    const ipr::rendering::BackdropChain *backdropChainFor(const SurfaceRef &) const override {
        return nullptr;
    }
    SurfaceRef drawPointwiseFilter(const ipr::rendering::PointwiseFilterDraw &) override {
        return nullptr;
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
        const ipr::RenderContext &
    ) override {
        return nullptr;
    }

private:
    ipr::RenderContext context_;
    Surfaces &surfaces_;
    std::vector<std::string> &calls_;
};

/// The traversal's backend: a layer's content is a solid fill; an offscreen layer is a pooled raster.
class Traversal final : public FrameTraversalBackend {
public:
    Traversal(Surfaces &surfaces, EncodedContents &contents) : surfaces_(surfaces), contents_(contents) {}
    std::vector<std::string> calls;

    std::unique_ptr<RasterExecution> rasterExecution(const ipr::RenderContext &context) override {
        return std::make_unique<Raster>(context, surfaces_, calls);
    }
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
    EncodedContents &contents_;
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
    void drawNestedList(const DrawListRequest &, const std::optional<GroupSurfaceLayout> &) override { calls.push_back("nested"); }
    SurfaceRef errorSurface() override { return nullptr; }
    std::unique_ptr<RasterExecution> groupExecution(const ipr::RenderContext &layout, const BackdropChain *, const SurfaceRef &) override {
        return std::make_unique<Raster>(layout, surfaces_, calls);
    }
    void drawGroupList(const DrawListRequest &request, const ipr::RenderContext &, const BackdropChain *, const SurfaceRef &) override {
        calls.push_back("group list " + std::to_string(request.contents ? request.contents->size() : 0));
    }
    bool compositeVibrantColorMatrix(const ipr::rendering::PointwiseFilterDraw &, const DeferredGroup &, const ipr::RenderContext &) override {
        calls.push_back("in place");
        return true;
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
                recorder->operation(index).load = LoadAction::clear;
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
    bool supportsProgrammableBlending() const override { return true; }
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
    bool targetSampleable = true;
    bool attachment = false;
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
        contents_.surfaces = &surfaces;
        contents_.recorder = builder.frameRecorder();
    }

    EncodedContents &encodedContents() { return contents_; }

    std::vector<std::string> calls;
    bool drawableSampleable = true;
    /// Whether the root list's passes carry the auxiliary attachment a corner copy aliases.
    bool cornerMaskAttachment = false;
    /// Whether the root list's device has image blocks.
    bool imageBlocks = false;
    SurfaceRef ownedTarget;
    SurfaceRef drawnTarget;
    bool drawnWithCapture = false;
    std::unique_ptr<RecordingDrawList> rootList;

    Traversal &traversalBackend() { return traversal_; }

    double clock() override { return 0; }
    double currentTime() override { return 0; }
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
        return 0;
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
    EncodedContents contents_;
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
        std::vector<std::string> encoders = {"light"},
        double scale = 1,
        bool sampleable = true,
        bool cornerMaskAttachment = false,
        bool imageBlocks = false
    ) : backend(scene, builder, rootLayer, surfaces) {
        builder.setFrameRecorder(&recorder);
        backend.encodedContents().recorder = &recorder;
        backend.encodedContents().encoders = std::move(encoders);
        root.renderScale = scale;
        root.targetSize = {100, 100};
        root.drawablePixelSize = {100 * scale, 100 * scale};
        root.targetBounds = Rect{0, 0, 100, 100};
        root.clipRect = Rect{0, 0, 100, 100};
        root.frameMetrics = std::make_shared<ipr::FrameMetrics>();
        backend.drawable = surfaces.make((size_t)(100 * scale), (size_t)(100 * scale), SurfaceLifetime::external);
        backend.drawableSampleable = sampleable;
        backend.cornerMaskAttachment = cornerMaskAttachment;
        backend.imageBlocks = imageBlocks;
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

std::shared_ptr<Layer> layer(Rect frame) {
    auto result = std::make_shared<Layer>();
    result->setFrame(frame);
    return result;
}

/// A layer at `frame` showing a content of `encoder`.
std::pair<std::shared_ptr<Layer>, std::shared_ptr<EncodedContent>> encodedLayer(Rect frame, const std::string &encoder = "light") {
    auto result = layer(frame);
    auto content = std::make_shared<EncodedContent>(encoder);
    result->setContent(content);
    return {result, content};
}

/// The root list's composite entries.
std::vector<std::shared_ptr<RenderContent>> rootEntries(const Frame &frame) {
    std::vector<std::shared_ptr<RenderContent>> entries;
    for (const auto &run : frame.list().runs) {
        for (const auto &item : run.items()) {
            entries.push_back(item);
        }
    }
    return entries;
}

size_t indexOf(const std::vector<std::string> &calls, const std::string &call) {
    const auto found = std::find(calls.begin(), calls.end(), call);
    return found == calls.end() ? SIZE_MAX : static_cast<size_t>(found - calls.begin());
}

/// The task is recorded before the atlas update and the traversal, and its pass precedes the root pass
/// that reads its surface, which depends on it; the frame has those two passes and no other.
void taskPrecedesItsReader() {
    auto root = layer({0, 0, 100, 100});
    auto [light, content] = encodedLayer({10, 10, 30, 20});
    content->setParameters(std::vector<uint8_t>{1, 2, 3, 4});
    root->addSublayer(light);
    Frame frame(root);
    const auto &calls = frame.backend.calls;
    CHECK(indexOf(calls, "task light 1") != SIZE_MAX);
    CHECK(indexOf(calls, "task light 1") < indexOf(calls, "beginAtlasUpdate"));
    CHECK(indexOf(calls, "standaloneSurface") == SIZE_MAX);
    CHECK(indexOf(calls, "rasterize") == SIZE_MAX);
    const auto &contents = frame.backend.encodedContents();
    CHECK_EQUAL(contents.draws.size(), 1u);
    CHECK(contents.attributions.size() == 1 && contents.attributions[0].reason == ipr::RenderPassReason::content &&
        contents.attributions[0].layer == light.get());
    const auto &schedule = frame.schedule();
    CHECK_EQUAL(schedule.passes.size(), 2u);
    if (schedule.passes.size() != 2 || contents.draws.empty()) {
        return;
    }
    CHECK_EQUAL(schedule.passes[0].firstOperation, (uint32_t)contents.operations[0]);
    const auto &operations = frame.recorder.operations();
    CHECK(operations[schedule.passes[0].firstOperation].output == contents.draws[0].target);
    CHECK(operations[schedule.passes[1].firstOperation].output == frame.backend.drawable);
    CHECK(operations[schedule.passes[1].firstOperation].reads.contains(contents.draws[0].target.get()));
    bool dependsOnTask = false;
    for (const auto &dependency : schedule.dependencies) {
        dependsOnTask |= dependency.from == schedule.passes[0].firstOperation &&
            dependency.to == schedule.passes[1].firstOperation && dependency.kind == DependencyKind::readAfterWrite;
    }
    CHECK(dependsOnTask);
    const auto entries = rootEntries(frame);
    CHECK_EQUAL(entries.size(), 1u);
    if (entries.size() == 1) {
        CHECK(entries[0]->surface == contents.draws[0].target);
        CHECK(near(entries[0]->frame.origin.x, 10) && near(entries[0]->frame.size.width, 30) && near(entries[0]->frame.size.height, 20));
        CHECK(entries[0]->state == ipr::RenderState::Ready);
        CHECK(!entries[0]->pooled);
    }
}

/// The surface has the content's pixel size (the bounds times the render scale, truncated, or its own
/// size) and format, and the entry samples only the texels the task drew.
void surfacesHaveTheContentsSizeAndFormat() {
    auto root = layer({0, 0, 100, 100});
    auto [byBounds, boundsContent] = encodedLayer({0, 0, 30.4, 20.75});
    auto [sized, sizedContent] = encodedLayer({40, 0, 50, 50});
    CHECK(sizedContent->setPixelFormat(PixelFormat::RG16Float));
    CHECK(sizedContent->setPixelSize(ipr::Size{7.9, 5}));
    CHECK(!sizedContent->setPixelSize(ipr::Size{0, 5}));
    CHECK(!sizedContent->setPixelFormat(PixelFormat::RGBA16Unorm));
    CHECK(boundsContent->setPixelFormat(PixelFormat::RGB10A2Unorm));
    root->addSublayer(byBounds);
    root->addSublayer(sized);
    Frame frame(root, {"light"}, 2);
    const auto &calls = frame.backend.calls;
    CHECK(indexOf(calls, "acquire 60x41 RGB10A2Unorm") != SIZE_MAX);
    CHECK(indexOf(calls, "acquire 7x5 RG16Float") != SIZE_MAX);
    const auto &contents = frame.backend.encodedContents();
    CHECK_EQUAL(contents.draws.size(), 2u);
    for (const auto &draw : contents.draws) {
        CHECK(draw.target->description().format == draw.format);
    }
    const auto entries = rootEntries(frame);
    CHECK_EQUAL(entries.size(), 2u);
    if (entries.size() == 2) {
        CHECK(near(entries[0]->atlasRect.size.width, 60.0 / 64) && near(entries[0]->atlasRect.size.height, 41.0 / 64));
        CHECK(near(entries[1]->sampleRect.size.width, 7.0 / 64) && near(entries[1]->sampleRect.size.height, 5.0 / 64));
        // The Resize gravity stretches the content's own size over the bounds.
        CHECK(near(entries[1]->frame.size.width, 50) && near(entries[1]->frame.size.height, 50));
    }
}

/// Luminance-alpha contents composite as (L, L, L, A); opaque and ten-bit contents with alpha one;
/// premultiplied four-channel contents as they are.
void entriesReadTheContentsChannels() {
    auto root = layer({0, 0, 100, 100});
    auto [plain, plainContent] = encodedLayer({0, 0, 10, 10});
    auto [luminance, luminanceContent] = encodedLayer({10, 0, 10, 10});
    auto [opaque, opaqueContent] = encodedLayer({20, 0, 10, 10});
    auto [tenBit, tenBitContent] = encodedLayer({30, 0, 10, 10});
    luminanceContent->setPixelFormat(PixelFormat::RG16Float);
    opaqueContent->setAlpha(ipr::EncodedContentAlpha::Opaque);
    tenBitContent->setPixelFormat(PixelFormat::RGB10A2Unorm);
    for (const auto &child : {plain, luminance, opaque, tenBit}) {
        root->addSublayer(child);
    }
    Frame frame(root);
    const auto entries = rootEntries(frame);
    CHECK_EQUAL(entries.size(), 4u);
    if (entries.size() != 4) {
        return;
    }
    CHECK(!entries[0]->colorMatrixDraw);
    const auto &swizzle = entries[1]->colorMatrixDraw;
    CHECK(swizzle && swizzle->operation == ColorOperation::Matrix4x4BiasPremultiplied);
    if (swizzle) {
        // Columns: the red input feeds red, green and blue; the green input feeds alpha.
        CHECK((swizzle->columns[0] == std::array<float, 4>{1, 1, 1, 0}));
        CHECK((swizzle->columns[1] == std::array<float, 4>{0, 0, 0, 1}));
        CHECK((swizzle->columns[2] == std::array<float, 4>{0, 0, 0, 0}));
        CHECK((swizzle->columns[3] == std::array<float, 4>{0, 0, 0, 0}));
        CHECK((swizzle->columns[4] == std::array<float, 4>{0, 0, 0, 0}));
    }
    for (size_t index : {2u, 3u}) {
        const auto &matrix = entries[index]->colorMatrixDraw;
        CHECK(matrix && matrix->operation == ColorOperation::Matrix4x4BiasPremultiplied);
        if (matrix) {
            CHECK((matrix->columns[3] == std::array<float, 4>{0, 0, 0, 0}));
            CHECK((matrix->columns[4] == std::array<float, 4>{0, 0, 0, 1}));
        }
    }
    CHECK(near(entries[1]->opacity, 1));
}

/// A content without a registered encoder records nothing and draws as failed.
void contentsWithoutAnEncoderFail() {
    auto root = layer({0, 0, 100, 100});
    auto [light, content] = encodedLayer({10, 10, 30, 20}, "missing");
    root->addSublayer(light);
    Frame frame(root);
    CHECK(frame.backend.encodedContents().draws.empty());
    CHECK_EQUAL(frame.schedule().passes.size(), 1u);
    // A failed entry is drawn from the error surface (null in these frames), never from a content surface.
    const auto entries = rootEntries(frame);
    CHECK_EQUAL(entries.size(), 1u);
    if (entries.size() == 1) {
        CHECK(!entries[0]->surface && !entries[0]->solidColor);
    }
}

/// A content with no whole pixel records no task.
void emptyContentsRecordNothing() {
    auto root = layer({0, 0, 100, 100});
    auto [light, content] = encodedLayer({10, 10, 0.4, 20});
    root->addSublayer(light);
    Frame frame(root, {"light"}, 1);
    CHECK(frame.backend.encodedContents().draws.empty());
    CHECK(indexOf(frame.backend.calls, "rasterize") == SIZE_MAX);
}

void offscreenSubtreePreparesContentOnEntry() {
    auto root = layer({0, 0, 100, 100});
    auto container = layer({0, 160, 100, 40});
    auto [light, content] = encodedLayer({0, 0, 40, 30});
    container->addSublayer(light);
    root->addSublayer(container);
    Frame frame(root);
    CHECK(frame.backend.encodedContents().draws.empty());
    content->setParameters(std::vector<uint8_t>{7});
    container->setFrame({0, 60, 100, 40});
    frame.scene.noteChange(*container, ipr::LayerChange::Layout);
    frame.rebuild();
    const auto &draws = frame.backend.encodedContents().draws;
    CHECK_EQUAL(draws.size(), 1u);
    CHECK(!draws.empty() && draws.back().parametersRevision == content->parametersRevision());
}

/// Each frame runs the task with the block the content holds then; a new block is a content change that
/// damages the layer, as replaced contents do.
void parameterRevisionsDamageTheLayer() {
    auto root = layer({0, 0, 100, 100});
    auto [light, content] = encodedLayer({10, 10, 30, 20});
    root->addSublayer(light);
    Frame frame(root);
    CHECK(indexOf(frame.backend.calls, "task light 0") != SIZE_MAX);
    content->setParameters(std::vector<uint8_t>{9});
    CHECK_EQUAL(content->parametersRevision(), 1u);
    frame.rebuild();
    CHECK(indexOf(frame.backend.calls, "task light 1") != SIZE_MAX);
    const auto &draws = frame.backend.encodedContents().draws;
    CHECK(!draws.empty() && draws.back().parameters && draws.back().parameters->size() == 1 && (*draws.back().parameters)[0] == 9);

    // The damage of a new block, as the scene snapshot records it from the layer's change.
    auto damageRoot = layer({0, 0, 100, 100});
    auto [damaged, damagedContent] = encodedLayer({10, 10, 20, 20});
    damageRoot->addSublayer(damaged);
    SceneSnapshot scene;
    damageRoot->addRenderingObserver(&scene, [&scene](Layer &changed, ipr::LayerChange change) {
        scene.noteChange(changed, change);
    });
    const auto prepare = [&damaged](const std::shared_ptr<Layer> &candidate, NodeID) {
        return candidate == damaged ? ProjectionBounds{ProjectionBoundsKind::Finite, candidate->bounds()} : ProjectionBounds{};
    };
    const auto update = [&]() -> const DamageRegion & {
        scene.releaseFrame();
        scene.beginIncrementalFrame();
        scene.prepareLayersIncrementally(damageRoot, prepare, [](const auto &, const auto &) {}, 1);
        return scene.damage();
    };
    update();
    CHECK(update().isEmpty());
    damagedContent->setParameters(std::vector<uint8_t>{1});
    const auto &damage = update();
    CHECK(!damage.isEmpty());
    bool covers = false;
    for (const auto &rect : damage.rects()) {
        covers |= rect.x <= 10 && rect.y <= 10 && rect.x + rect.width >= 30 && rect.y + rect.height >= 30;
    }
    CHECK(covers);
    damageRoot->removeRenderingObserver(&scene);
}

/// A render copy carries the block, its revision and the content's configuration; it has the model's
/// identity.
void renderCopiesCarryTheBlock() {
    EncodedContent content("light");
    content.setPixelFormat(PixelFormat::RG16Float);
    content.setPixelSize(ipr::Size{8, 4});
    content.setParameters(std::vector<uint8_t>{1, 2});
    const auto copy = std::static_pointer_cast<EncodedContent>(content.makeCopy());
    CHECK(copy && copy->renderID() == content.renderID());
    CHECK(copy->parameters() == content.parameters() && copy->parametersRevision() == 1);
    CHECK(copy->pixelFormat() == PixelFormat::RG16Float && copy->pixelSize() == std::optional<ipr::Size>(ipr::Size{8, 4}));
    content.setParameters(std::vector<uint8_t>{3});
    CHECK((*copy->parameters())[0] == 1);
    copy->copyParameters(content);
    CHECK((*copy->parameters())[0] == 3 && copy->parametersRevision() == 2);
    const auto pixels = content.drawnPixelSize({100, 100}, 3);
    CHECK(pixels[0] == 8 && pixels[1] == 4);
    EncodedContent byBounds("light");
    const auto truncated = byBounds.drawnPixelSize({33.5, 10.2}, 3);
    CHECK(truncated[0] == 100 && truncated[1] == 30);
}

} // namespace

int main() {
    return iprtest::runTests({
        {"TaskPrecedesItsReader", taskPrecedesItsReader},
        {"SurfacesHaveTheContentsSizeAndFormat", surfacesHaveTheContentsSizeAndFormat},
        {"EntriesReadTheContentsChannels", entriesReadTheContentsChannels},
        {"ContentsWithoutAnEncoderFail", contentsWithoutAnEncoderFail},
        {"EmptyContentsRecordNothing", emptyContentsRecordNothing},
        {"OffscreenSubtreePreparesContentOnEntry", offscreenSubtreePreparesContentOnEntry},
        {"ParameterRevisionsDamageTheLayer", parameterRevisionsDamageTheLayer},
        {"RenderCopiesCarryTheBlock", renderCopiesCarryTheBlock},
    });
}
