//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#include "Metal/Filters/FilterRegistry.h"
#include "Metal/Contents/ContentRegistry.h"
#include "Metal/Contents/AtlasUpdateBatch.h"
#include "Metal/RenderOutput.h"
#include "Metal/Submission/FrameSubmissionQueue.h"
#include "Metal/Geometry.h"
#include "Rendering/CompositeDraw.h"
#include "Rendering/SceneSnapshot.h"
#include "Scene/BackdropLayer.h"
#include "Metal/BackdropBuffer.h"
#include "Rendering/LayerRenderer.h"
#include "Rendering/RasterGeometry.h"
#include "Rendering/RasterCache.h"
#include "Rendering/SDFState.h"
#include "Rendering/SurfaceCache.h"
#include "Rendering/Shadow/ShadowCache.h"
#include "Metal/Shadow/ShadowMaskTexture.h"
#include "Rendering/ResourceBudget.h"
#include "Rendering/CompositeVariant.h"
#include "Rendering/FrameMetrics.h"
#include "Rendering/AtlasPolicy.h"
#include "Rendering/ContentRegion.h"
#include "Rendering/FilterBindings.h"
#include "Rendering/FrameBuilder.h"
#include "Rendering/FilterNode.h"
#include "Rendering/LayerGeometry.h"
#include "Diagnostics/Diagnostics.h"
#include "Metal/ShaderResources.h"
#include "Metal/TaskRecorder.h"
#import <QuartzCore/QuartzCore.h>
#include <functional>
#include <optional>
#include <unordered_map>
#include <map>
#include <unordered_set>
#include <deque>
#include <cmath>
#include <cstring>

namespace ipr::metal {
using LayerRef = std::shared_ptr<ipr::Layer>;


using ipr::rendering::AtlasKind;
using ipr::rendering::AtlasSlot;
using ipr::rendering::AtlasSlotRequest;


using ipr::rendering::renderStateEntry;

/// The largest 2D texture the device creates: 16384 pixels on Apple3 and later and on Mac GPUs, 8192
/// on earlier families, which include the iOS simulator's device. Atlases and offscreen rasters stay
/// within it.
inline NSUInteger maximumTextureDimension(id<MTLDevice> device) {
    if ([device supportsFamily:MTLGPUFamilyApple3] || [device supportsFamily:MTLGPUFamilyMac2]) {
        return 16384;
    }
    return 8192;
}

// Conditions reported once per layer while it stays in the tree; the frame builder holds what was
// reported (`rendering::FrameBuilder::reportOnceForLayer`).
using enum ipr::rendering::LayerDiagnostic;

static bool textureIsSampleable(id<MTLTexture> texture) {
    return texture && !texture.framebufferOnly && (texture.usage & MTLTextureUsageShaderRead);
}

using ipr::rendering::RasterRect;

inline MTLPixelFormat pixelFormatForAtlas(AtlasKind kind) {
    switch (kind) {
        case AtlasKind::ColorLow: return MTLPixelFormatBGRA8Unorm;
        case AtlasKind::ColorHigh: return MTLPixelFormatRGBA16Unorm;
        case AtlasKind::ColorFloat16:
            return MTLPixelFormatRGBA16Float;
    }
    return MTLPixelFormatBGRA8Unorm;
}


class LayerRenderer : public ipr::LayerRenderer {
public:
    /// A renderer on the default device, or null when there is none.
    static std::unique_ptr<LayerRenderer> create();
    explicit LayerRenderer(id<MTLDevice> device, ipr::ThreadingMode mode = ipr::ThreadingMode::Synchronous);
    std::shared_ptr<RenderOutput> output() const { return output_; }
    void setOutput(std::shared_ptr<RenderOutput> output);
    ~LayerRenderer() override;
    LayerRenderer(const LayerRenderer &) = delete;
    LayerRenderer &operator=(const LayerRenderer &) = delete;
    void configureMetal();
    id<MTLRenderPipelineState> pipelineStateForPixelFormat(MTLPixelFormat pixelFormat, CompositingMode mode = CompositingMode::SourceOver,
        ipr::rendering::CompositeVariant variant = ipr::rendering::CompositeVariant::General, bool solid = false);
    /// The unblended `Plain` composite for opaque instances (`isOpaqueEntry`): it writes the
    /// source, the same bytes as source-over of an alpha-1 source, and lets hidden-surface removal
    /// discard what it covers.
    id<MTLRenderPipelineState> opaquePipelineForPixelFormat(MTLPixelFormat pixelFormat, bool solid);
    enum class CornerMaskRestore : uint8_t {
        Texture,
        Attachment,
        Copy,
        Multiply,
        Add,
    };

    id<MTLRenderPipelineState> cornerMaskPipeline(MTLPixelFormat pixelFormat, CornerMaskRestore restore);
    /// Attachment verification (`IPR_ATTACHMENT_VERIFY=1`): reads of discarded or memoryless
    /// attachments found since the renderer was created; each is also reported as an error.
    uint64_t attachmentViolationCount() const { return attachmentViolations_; }
    /// Compares what each recorded operation's encoders touch with what it declared
    /// (`TaskRecorder::setAuditsDeclarations`); on under `IPR_ATTACHMENT_VERIFY=1`.
    void setAuditsTaskDeclarations(bool audits) { taskRecorder_.setAuditsDeclarations(audits); }
    /// Textures an operation read or wrote without declaring them, since the renderer was made.
    uint64_t undeclaredTaskAccessCount() const { return taskRecorder_.undeclaredAccessCount(); }
    /// The frame description's checks (`TaskRecorder`): invalid blit steps and the groups recorded.
    const TaskRecorder &taskRecorder() const { return taskRecorder_; }
    uint64_t auditedTaskCount() const { return taskRecorder_.auditedOperationCount(); }
    /// Composite variants: an instance whose clips or edge antialiasing are proven to have no
    /// effect runs a fragment function without them, and a clipped entry with a large interior
    /// is split into that interior and the bands around it. Every variant writes the bytes the
    /// general composite would. `IPR_COMPOSITE_VARIANTS=0` disables it at construction.
    void setCompositeVariantsEnabled(bool enabled) {
        compositeVariantsEnabled_ = enabled;
        frameBuilder_.setCompositeVariantsEnabled(enabled);
    }
    /// Solid fills: content that is one color over its bounds (ShapeLayer::uniformFillColor) is
    /// drawn from its color, without an atlas slot. The color is exact where the slot held it at
    /// the atlas's precision, a declared approximation within the display-space gate.
    /// `IPR_SOLID_FILLS=0` disables it at construction.
    void setSolidFillsEnabled(bool enabled) { frameBuilder_.setSolidFillsEnabled(enabled); }
    void setRasterCacheEnabled(BOOL enabled);
    /// Replaces the queue the renderer encodes into (tests read intermediate stages through it).
    void setCommandQueue(id<MTLCommandQueue> queue) { commandQueue_ = queue; }
    void setSDFCacheEnabled(bool enabled);
    /// Disabling gives SDF layers a new version every frame (`IPR_SDF_INTERFRAME_CACHE=0`), so an
    /// eligible field is redrawn into a new retained surface every frame for cache-reuse comparison.
    void setSDFInterframeCacheEnabled(bool enabled) { frameBuilder_.setSDFInterframeCacheEnabled(enabled); }
    void setRecordsFrameMetrics(BOOL enabled);
    /// Pass details: while frame metrics are recorded, each frame also records every encoder
    /// with its reason and layer, and every draw with its pipeline, instances, clips, shaded
    /// pixels and layers (`FrameMetrics::passes`). `IPR_PASS_LOG=1` enables it at construction.
    void setRecordsPasses(bool records) { recordsPasses_ = records; }
    ipr::FrameMetrics lastFrameMetrics();
    /// Receives each frame's metrics once they are final, on the thread that renders. Frames
    /// that commit nothing are reported with a submission outcome; committed frames are
    /// reported once GPU execution has been observed. Only invoked while metrics are recorded.
    void setFrameMetricsHandler(std::function<void(const ipr::FrameMetrics &)> handler);

    /// GPU execution is asynchronous by default: `renderFrame` returns after commit and at most
    /// `maxFramesInFlight` frames are outstanding. Waiting restores the synchronous contract for
    /// outputs that read the texture back; switching to waiting drains outstanding frames first.
    void setWaitsForCompletion(bool waits);
    bool waitsForCompletion() const { return waitsForCompletion_; }
    /// Clamped to at least one.
    void setMaxFramesInFlight(uint32_t count);
    uint32_t maxFramesInFlight() const { return maxFramesInFlight_; }
    /// True when a frame may be committed without exceeding the in-flight limit.
    bool canSubmitFrame() const;
    /// Applies the outcome of every frame whose GPU execution has finished: final metrics, and
    /// cache invalidation plus a redraw request after a GPU failure. Runs on the thread that
    /// renders and does not depend on the output, a drawable or a pending redraw. Hosts call it
    /// from their completion handler before deciding whether to render.
    void processCompletedFrames();
    /// Invoked from a Metal completion callback, on an arbitrary thread, after a frame's outcome
    /// is recorded. Hosts hop to their rendering thread and call `processCompletedFrames`.
    void setFrameCompletionHandler(std::function<void()> handler);
    /// Blocks until every committed frame has completed, then processes them. Tests and
    /// synchronous hosts only; the destructor never waits.
    void waitForOutstandingFrames();
    /// The queue of committed frames, for hosts and tests that inspect or simulate completion.
    std::shared_ptr<FrameSubmissionQueue> frameSubmissions() const { return submissions_; }
    /// `ThreadingMode::RenderThread`: completed backdrop luma notifications gathered on the render
    /// thread since the last call, for `RenderThread::processNotifications` on the owning thread.
    std::vector<std::function<void()>> takeCompletedLumaNotifications();

    /// Subtrees whose effective opacity is at most this threshold are not rendered when they
    /// produce color composited source-over and nothing outside them reads their results. The
    /// default 0 skips only invisible subtrees and leaves pixels identical; a positive threshold
    /// is an approximation that trades small alpha tails for fewer filter evaluations, and a
    /// negative one disables the cull.
    /// Bytes the transient pool may keep resident when idle; 0 restores the automatic budget
    /// (an envelope of six full-drawable RGBA16 surfaces, clamped to 50-400 MB, less the bytes of
    /// the surfaces the renderer owns outside the pool). An override sets the pool's budget alone.
    void setTexturePoolBudget(uint64_t bytes) { texturePoolBudgetOverride_ = bytes; }
    /// Clears released pool textures to magenta before reuse; see `TexturePool`.
    void setPoisonsReleasedTextures(bool poisons) { poisonsReleasedTextures_ = poisons; }
    /// Creates the shared atlas and dedicated content textures. Tests replace it to make an
    /// allocation fail; a null allocator restores the device's.
    using ContentTextureAllocator = std::function<id<MTLTexture>(MTLTextureDescriptor *)>;
    void setContentTextureAllocator(ContentTextureAllocator allocator) { contentTextureAllocator_ = std::move(allocator); }
    id<MTLDevice> device() const { return device_; }
    uint64_t texturePoolBudget() const { return texturePool_->byteBudget(); }
    uint64_t retiredInFlightBytes() const { return retiredInFlightBytes_; }
    /// The identities of the textures frames refer to (`rendering::SurfaceRegistry`).
    ipr::metal::SurfaceTable &surfaceTable() const { return *surfaces_; }
    /// The renderer-owned frame target of the last frame drawn through one, or nil; for tests.
    id<MTLTexture> frameTarget() const { return frameTarget_; }
    /// The textures the backdrop buffers of the scene's group list hold for this renderer between
    /// frames (surface, output and chain each counted once); for tests.
    size_t backdropBufferTextureCount();
    /// The bytes of the persistent textures of the group buffers this renderer keeps.
    uint64_t backdropBufferBytes() const;
    /// Nodes in the scene snapshot of the last rendered frame, whether or not metrics are recorded.
    /// Drops every transient resource between frames (pool, raster cache, decoded image
    /// textures and bitmaps) and requests a redraw. Hosts call it under memory pressure.
    void releaseTransientResources();
    /// The total over every resident resource; tests and measurements read and resize it.
    ipr::rendering::ResourceBudget &resourceBudget() { return resourceBudget_; }

    void setOpacityCullThreshold(double threshold) { frameBuilder_.setOpacityCullThreshold(threshold); }
    /// The rasterizer executing `content` in this renderer, created through the content registry on
    /// first use and released once the model expires.
    std::shared_ptr<ContentRasterizer> rasterizerForContent(const std::shared_ptr<ipr::LayerContent> &content);
    // A solid fill as a pooled raster of its color, for passes that sample a texture; other
    // entries are returned unchanged.
    std::shared_ptr<RenderContent> materializeSolidFill(const std::shared_ptr<RenderContent> &content, RenderContext &context);
    std::shared_ptr<ContentRasterizer> rasterizerForLayer(const LayerRef &layer);
    std::map<std::weak_ptr<ipr::LayerContent>, std::shared_ptr<ContentRasterizer>, std::owner_less<std::weak_ptr<ipr::LayerContent>>> contentRasterizers_;
    FilterPass *filterPass(const std::shared_ptr<ipr::Filter> &filter);
    std::optional<FilterOutput> applyFilter(const std::shared_ptr<ipr::Filter> &filter, const FilterInputs &inputs, RenderContext &context);
    std::map<std::weak_ptr<ipr::Filter>, std::unique_ptr<FilterPass>, std::owner_less<std::weak_ptr<ipr::Filter>>> filterImplementations_;
    void copyFrame(id<MTLTexture> frame, id<MTLTexture> drawable, std::shared_ptr<RenderContext> context);
    /// Encodes a copy of the frame's pixels into a shared buffer for `framePixelsDigest`; nil
    /// when `frame` cannot be read (a framebuffer-only drawable) or has an unlisted format.
    id<MTLBuffer> copyFramePixels(id<MTLTexture> frame, id<MTLCommandBuffer> commandBuffer, const RenderContext &context);
    static uint64_t framePixelsDigest(id<MTLBuffer> pixels);
    std::shared_ptr<ShaderResources> shaderResources() const { return shaderResources_; }
    std::shared_ptr<ipr::metal::RenderContent> chainContentForLayer(LayerRef layer, const ipr::rendering::SurfaceRef &surface, ipr::ContentEncoding encoding, std::shared_ptr<RenderContext> context);
    /// Sets the texels of `rects` in `texture` to zero with copies from a cleared tile.
    void clearAtlasRects(id<MTLTexture> texture, const std::vector<CGRect> &rects, std::shared_ptr<RenderContext> context);
    id<MTLTexture> newContentTexture(MTLTextureDescriptor *descriptor, RenderContext &context);
    /// Copies the pixels of `kept`, held by `from` for `fromWindow`, to where `to` holds them for
    /// `toWindow` (the two may be one texture). False when a pooled copy could not be acquired.
    bool moveWindowPixels(id<MTLTexture> from, id<MTLTexture> to, const ipr::Rect &fromWindow, const ipr::Rect &toWindow, const ipr::Rect &kept, RenderContext &context);
    id<MTLRenderPipelineState> backdropCopyPipeline(
        ipr::rendering::BackdropDownsampleMode mode, bool blends, MTLPixelFormat pixelFormat
    );
    /// Encodes a backdrop capture's copy (`rendering::BackdropCopy`) in `context`; false when nothing
    /// could be encoded.
    bool encodeBackdropCopy(const ipr::rendering::BackdropCopy &copy, RenderContext &context);
    /// Encodes a two-pass compute reduction of `region` in `surface` and delivers the raw
    /// alpha-weighted Rec.709 luminance once the command buffer completes.
    void encodeBackdropLumaMeasurement(
        const ipr::rendering::SurfaceRef &surface,
        const ipr::rendering::PixelBounds &region,
        std::function<void(float)> completion,
        RenderContext &context
    );
    id<MTLRenderPipelineState> projectionPipelineForFormat(MTLPixelFormat format);
    void encodeProjection(const ipr::rendering::SurfaceRef &target, const ipr::rendering::ProjectionDraw &draw, RenderContext &context);
    id<MTLRenderPipelineState> meshPipelineForFormat(MTLPixelFormat format);
    void encodeMesh(const ipr::rendering::SurfaceRef &target, const ipr::rendering::MeshDraw &draw, RenderContext &context);
    /// Draws `contents` into `texture`; its first pass clears the texture unless `loadsTarget`. With
    /// `keptPassReleases` the list leaves its last pass open in `context` for its caller, which
    /// resumes it (for a corner mask's restoration), and appends there the
    /// textures it consumed, which the caller returns once that
    /// pass has ended (a release under `IPR_POISON_RELEASED` overwrites a texture only outside a
    /// pass). Every other list, including those its entries draw through copied contexts, ends its
    /// own pass and returns its own textures.
    /// The native draw of a composite run, prepared from the run alone; `inputs` receives
    /// the textures it reads.
    RenderTaskDraw prepareCompositeRun(
        const ipr::rendering::CompositeRun &compositeRun,
        std::span<const ipr::rendering::CompositeBatch> batches,
        MTLPixelFormat pixelFormat,
        id<MTLRenderPipelineState> pipelineState,
        const std::shared_ptr<RenderContext> &context,
        bool hasTask,
        TaskInputs &inputs
    );
    void drawContents(const std::vector<std::shared_ptr<ipr::metal::RenderContent>> &contents, const ipr::rendering::SurfaceRef &target, const CaptureTarget *capture, CGPoint translation, std::shared_ptr<RenderContext> context, bool capturesPreviousContents = false, bool loadsTarget = false, std::vector<std::shared_ptr<ipr::metal::RenderContent>> *keptPassReleases = nullptr);
private:
    /// Copies an output's pixels into the output's own texture in `context` (`rendering::OutputCopier`):
    /// the layer's exact pixels, or the result's region.
    ipr::rendering::SurfaceRef copyOutputPixels(const ipr::rendering::OutputCopy &request, RenderContext &context);
    std::shared_ptr<RenderContent> resolvedOutput(const std::shared_ptr<RenderContent> &reference);
    /// A shadow mesh's buffers, made once per `rendering::ShadowDraw` when it is first encoded.
    struct EncodedShadowMesh {
        id<MTLBuffer> vertices = nil;
        id<MTLBuffer> indices = nil;
    };
    /// The mesh buffers of `draw`, made on its first encoding; null when they cannot be allocated.
    const EncodedShadowMesh *encodedShadowMesh(const ipr::rendering::ShadowDraw &draw, ipr::FrameMetrics *metrics);
    // The frame is drawn here when its root contains a backdrop and the drawable cannot be
    // sampled, then copied to the drawable. The renderer owns it outside the texture pool, so it
    // has the drawable's exact pixel size and format and is never bucketed, poisoned or handed to
    // another pass. Created when first needed, recreated when the drawable's size or format
    // changes, dropped by `releaseTransientResources` and `recoverFromFailedFrame`.
    id<MTLTexture> frameTarget_ = nil;
    /// Counts the frame targets made: Core redraws a frame's damage only into the target it drew last.
    uint64_t frameTargetGeneration_ = 0;
    id<MTLTexture> frameTargetForDrawable(id<MTLTexture> drawable, RenderContext &context);
    // Bytes of the frame target and retained shadow textures outside the pool; they
    // count against the automatic pool budget's envelope.
    uint64_t ownedSurfaceBytes() const;
    uint64_t shadowTextureBytes() const;
    void rootLayerDidChange() override;
    void layerDidChange(ipr::Layer &layer, ipr::LayerChange change) override;
    bool renderFrame() override;
    /// Invalidates the rasters of every content `layer`'s subtree reaches, through portals. With
    /// `keepsCurrentRasters` (a subtree that joined the tree, a portal that replaced its source) a
    /// content keeps a raster this renderer made from its current inputs (`rasterIsCurrent`).
    void invalidateContents(const LayerRef &layer, bool keepsCurrentRasters = false);
    /// Releases per-frame state however the frame ended. Performs no recovery and never throws.
    void finishFrame() noexcept;
    struct FrameCleanup {
        LayerRenderer *renderer;
        ~FrameCleanup() { renderer->finishFrame(); }
    };
    /// Reports a frame that committed nothing through the metrics handler.
    void reportUnsubmittedFrame(RenderContext &context, ipr::FrameStatus status, double frameStart);
    /// Restores the state a frame modified before its encoding failed without a commit.
    void restoreUnsubmittedFrame();
    /// Invalidates results a failed command buffer may have produced and requests a redraw.
    void recoverFromFailedFrame(uint64_t submission);
    /// Drops the textures contents keep themselves whose pixels a frame's GPU work was to write,
    /// when that work did not run: an abandoned or failed frame (`discardUnrenderedTextures`).
    void discardUnrenderedResources();
    /// Checks the committed frame's attachment accesses and reports every violation.
    void verifyAttachmentAccesses(ipr::FrameMetrics *metrics);

    std::shared_ptr<RenderOutput> output_;
    id<MTLDevice> device_{};
    NSUInteger maxTextureDimension_ = 8192;
    std::shared_ptr<ipr::metal::TexturePool> texturePool_{};
    /// Core identities of every texture a frame refers to (`rendering::SurfaceRegistry`).
    std::shared_ptr<ipr::metal::SurfaceTable> surfaces_ = std::make_shared<ipr::metal::SurfaceTable>();
    bool poisonsReleasedTextures_ = false;
    /// Records each frame's passes and encodes them before the command buffer is committed.
    /// It serves every frame, under a new generation each.
    TaskRecorder taskRecorder_;
    /// The composite pipelines of one pixel format, by compositing mode, variant and solid fill.
    struct CompositePipelineEntry {
        /// One slot per compositing mode (`CompositingMode`), composite variant and solid fill.
        static constexpr size_t kCount = 4 * ipr::rendering::kCompositeVariantCount * 2;
        MTLPixelFormat format;
        std::array<id<MTLRenderPipelineState>, kCount> pipelines;
        /// The unblended `Plain` pipelines for opaque instances, textured and solid.
        std::array<id<MTLRenderPipelineState>, 2> opaquePipelines;
    };
    /// Looked up per draw without string keys.
    std::vector<CompositePipelineEntry> compositePipelines_;
    bool compositeVariantsEnabled_ = true;

    BOOL recordFrameMetrics_{};
    bool recordsPasses_ = false;
    ipr::FrameMetrics lastMetrics_{};
    std::function<void(const ipr::FrameMetrics &)> frameMetricsHandler_;
    uint64_t metricsSequence_ = 0;
    /// Metrics of committed frames awaiting their GPU outcome, keyed by submission.
    struct PendingMetrics {
        uint64_t submission;
        ipr::FrameMetrics metrics;
    };
    std::deque<PendingMetrics> pendingMetrics_;
    /// Submission whose metrics still need the frame-end pool figures.
    uint64_t metricsSubmissionPendingCleanup_ = 0;
    /// 0 sizes the pool budget from the drawable; otherwise the explicit budget in bytes.
    uint64_t texturePoolBudgetOverride_ = 0;
    /// Textures evicted from the pool while a submitted frame may still retain them, by the
    /// submission that last used them; released and uncounted once that submission completes.
    struct RetiredTextures {
        uint64_t submission;
        std::vector<id<MTLTexture>> textures;
        uint64_t bytes;
    };
    std::deque<RetiredTextures> retiredTextures_;
    uint64_t retiredInFlightBytes_ = 0;
    uint64_t lastCommittedSubmission_ = 0;
    uint64_t dependencyBuildsReported_ = 0;
    std::shared_ptr<FrameSubmissionQueue> submissions_;
    bool waitsForCompletion_ = false;
    uint32_t maxFramesInFlight_ = 2;
    bool processingCompletedFrames_ = false;

    /// Atlas textures replaced during this frame; released once the frame's GPU work has completed.
    std::vector<id<MTLTexture>> retiredAtlases_{};
    /// A zeroed tile per atlas pixel format, the source for clearing a reused slot.
    std::unordered_map<MTLPixelFormat, id<MTLTexture>> atlasClearTiles_{};
    ContentTextureAllocator contentTextureAllocator_{};

    id<MTLCommandQueue> commandQueue_{};
    std::shared_ptr<ShaderResources> shaderResources_;
    /// The composite pass's instanced quad (`ipr::shader::VertexIn`); the full-screen quad lives in the shader resources.
    id<MTLBuffer> quadVertexBuffer_{};
    id<MTLTexture> errorTexture_{};
    id<MTLTexture> transparentTexture_{};
    /// The gradient dither's noise tile (`createGradientNoiseTexture`), made when a gradient is first drawn.
    id<MTLTexture> gradientNoiseTexture_{};
    id<MTLTexture> gradientNoiseTexture();
    ipr::DiagnosticGate frameGate_;
    ipr::DiagnosticGate attachmentVerifyGate_;
    /// A blur sequence Core built that the backend could not execute (`OffscreenExecution::drawBlur`).
    ipr::DiagnosticGate blurGate_;
    ipr::rendering::AttachmentAccessLog attachmentLog_;
    uint64_t attachmentViolations_ = 0;

    void verifySceneAgainstFullWalk(LayerRef layer, CGFloat renderScale, ipr::FrameMetrics *metrics, ipr::rendering::ContentBackend &contents);
    /// Reports the bytes of the categories whose owners keep their own policy to the budget.
    void updateReportedResourceBytes();

    ipr::DiagnosticGate sceneVerifyGate_;
    ipr::rendering::SceneSnapshot scene_;
    /// The frame-construction policy moved into Core.
    ipr::rendering::FrameBuilder frameBuilder_{scene_};
    /// The backend execution adapter for scene traversal (`rendering::FrameTraversalBackend`): the
    /// builder's Core contexts are executed with the frame root's execution state.
    class TraversalBackend final : public ipr::rendering::FrameTraversalBackend {
    public:
        explicit TraversalBackend(LayerRenderer &renderer) : renderer_(renderer) {}
        std::unique_ptr<ipr::rendering::RasterExecution> rasterExecution(const ipr::RenderContext &context) override;
        ipr::rendering::SurfaceRef transparentSurface() override;
        uint64_t allocatedBytes(const ipr::rendering::SurfaceRef &surface) const override;
        bool retainSurfaceForCache(const ipr::rendering::SurfaceRef &surface) override;
        std::unique_ptr<ipr::rendering::ProjectionBackend> projection() override;
        ipr::rendering::ShadowBackend &shadows() override;
        ipr::rendering::ContentBackend &contents() override;
        ipr::rendering::SurfaceRef errorSurface() override;
        ipr::rendering::SurfaceRef createGradientColorMapSurface(
            const ipr::rendering::GradientColorMap &map,
            ipr::FrameMetrics *metrics
        ) override;

    private:
        LayerRenderer &renderer_;
        /// The open attributions, innermost last; a deque constructs each in place.
    };
    TraversalBackend traversalBackend_{*this};
    /// The shadows' surfaces for Core (`rendering::ShadowBackend`): path masks blurred into
    /// textures and the rectangle lookup, registered as surfaces.
    class ShadowExecution final : public ipr::rendering::ShadowBackend {
    public:
        explicit ShadowExecution(LayerRenderer &renderer) : renderer_(renderer) {}
        double clock() override;
        ipr::rendering::SurfaceRef createMaskSurface(
            const std::vector<uint8_t> &pixels,
            int width,
            int height,
            ipr::FrameMetrics *metrics
        ) override;
        ipr::rendering::SurfaceRef createShadowLookupSurface(ipr::FrameMetrics *metrics) override;
        bool prepareShadowMesh(const ipr::rendering::ShadowDraw &draw, DiagnosticGate &diagnostics, ipr::FrameMetrics *metrics) override;

    private:
        LayerRenderer &renderer_;
    };
    ShadowExecution shadowExecution_{*this};
    /// Projection execution for Core (`rendering::ProjectionBackend`) on `base`'s
    /// execution state: the frame root's during the traversal, the drawing list's for a deferred
    /// projection group.
    class ProjectionExecution final : public ipr::rendering::ProjectionBackend {
    public:
        ProjectionExecution(LayerRenderer &renderer, std::shared_ptr<RenderContext> base)
            : renderer_(renderer), base_(std::move(base)) {}
        ipr::rendering::SurfaceRef acquireSurface(size_t width, size_t height, const ipr::RenderContext &context) override;
        ipr::rendering::SurfaceRef acquireMipmappedSurface(size_t width, size_t height, const ipr::rendering::SurfaceRef &source, const ipr::RenderContext &context) override;
        void encodeMipmapChain(std::vector<ipr::rendering::BlitStep> steps, size_t copyWidth, size_t copyHeight, const ipr::rendering::SurfaceRef &mip, const ipr::RenderContext &context) override;
        void releaseSurface(const ipr::rendering::SurfaceRef &surface, const ipr::RenderContext &context) override;
        bool canDrawProjection(const ipr::RenderContext &context) override;
        void drawProjection(const ipr::rendering::SurfaceRef &target, const ipr::rendering::ProjectionDraw &draw, const ipr::RenderContext &context) override;
        bool canDrawMesh(const ipr::RenderContext &context) override;
        void drawMesh(const ipr::rendering::SurfaceRef &target, const ipr::rendering::MeshDraw &draw, const ipr::RenderContext &context) override;
        void drawList(const ipr::rendering::ContentList &contents, const ipr::rendering::SurfaceRef &target, const CaptureTarget *capture, const ipr::RenderContext &context) override;
        std::unique_ptr<ipr::rendering::DrawListBackend> groupLists(const ipr::RenderContext &context) override;
        std::shared_ptr<RenderContent> materializeSolidFill(const std::shared_ptr<RenderContent> &content, const ipr::RenderContext &context) override;
        ipr::rendering::SurfaceRef errorSurface() override;
        ipr::FrameMetrics *frameMetrics() override;
        void traceCaptureMap(
            const DeferredGroup &group,
            const CaptureTarget &capture,
            size_t firstPass,
            const ipr::Rect &bounds,
            const std::shared_ptr<RenderContent> &output,
            double renderScale
        ) override;

    private:
        /// `layout` on the base's execution state, with the draw-time state starting empty.
        std::shared_ptr<RenderContext> execution(const ipr::RenderContext &layout) const;

        LayerRenderer &renderer_;
        std::shared_ptr<RenderContext> base_;
    };
    /// Content facts and execution for Core's content storage (`rendering::ContentBackend`):
    /// content rasterizers through the registry, content surfaces, clears, copies, and the
    /// frame's batched rasterization, in the frame's root execution context.
    class ContentExecution final : public ipr::rendering::ContentBackend {
    public:
        explicit ContentExecution(LayerRenderer &renderer) : renderer_(renderer) {}
        /// The frame's root execution context while a frame is built; null otherwise.
        void setFrameContext(std::shared_ptr<RenderContext> context) { context_ = std::move(context); }
        ipr::rendering::ContentHandle contentForLayer(const LayerRef &layer) override { return renderer_.rasterizerForLayer(layer); }
        ipr::Size preparedSize(const ipr::rendering::ContentHandle &content, double scale) override;
        ipr::Size preparedRasterSize(const ipr::rendering::ContentHandle &content, double scale) override;
        std::optional<ipr::Color> prepareSolidFill(const ipr::rendering::ContentHandle &content) override;
        bool isImageContent(const ipr::rendering::ContentHandle &content) override;
        bool requiresHighPrecisionTexture(const ipr::rendering::ContentHandle &content) override;
        bool rendersRegions(const ipr::rendering::ContentHandle &content) override;
        ipr::RenderState preparationState(const ipr::rendering::ContentHandle &content) override;
        bool rendersOpaque(const ipr::rendering::ContentHandle &content) override;
        ipr::rendering::SurfaceRef standaloneSurface(const ipr::rendering::ContentHandle &content, ipr::Size targetPixelSize, const ipr::RenderContext &context) override;
        ipr::rendering::SurfaceRef acquireContentSurface(size_t width, size_t height, ipr::PixelFormat format) override;
        bool drawEncodedContent(const ipr::rendering::ContentHandle &content, const ipr::rendering::EncodedContentDraw &draw) override;
        ipr::rendering::SurfaceRef allocateContentSurface(AtlasKind kind, size_t width, size_t height) override;
        void clearRects(const ipr::rendering::SurfaceRef &surface, const std::vector<ipr::Rect> &rects) override;
        bool overwritesFullAtlasSlot(const ipr::rendering::ContentHandle &content) const override;
        void copyContentSurface(const ipr::rendering::SurfaceRef &from, const ipr::rendering::SurfaceRef &to) override;
        bool moveWindowPixels(
            const ipr::rendering::SurfaceRef &from,
            const ipr::rendering::SurfaceRef &to,
            const ipr::Rect &fromWindow,
            const ipr::Rect &toWindow,
            const ipr::Rect &kept
        ) override;
        void beginAtlasUpdate() override;
        void endAtlasUpdate() override;
        void rasterize(
            const ipr::rendering::ContentHandle &content,
            const ipr::rendering::SurfaceRef &target,
            const ipr::Rect &targetRect,
            const std::optional<ipr::Rect> &region,
            std::function<void(bool)> completion
        ) override;
        void retireSurface(const ipr::rendering::SurfaceRef &surface) override;
        void traceAtlasRefresh(
            const ipr::rendering::ContentHandle &content,
            const ipr::rendering::AtlasSlot &slot,
            const ipr::rendering::AtlasSlotRequest &request,
            bool invalidated,
            bool scaleChanged
        ) override;

    private:
        static ContentRasterizer &rasterizer(const ipr::rendering::ContentHandle &content) {
            return *static_cast<ContentRasterizer *>(content.get());
        }
        LayerRenderer &renderer_;
        std::shared_ptr<RenderContext> context_;
        std::optional<AtlasUpdateBatch> batch_;
        std::optional<PassAttributionScope> attribution_;
    };
    ContentExecution contentExecution_{*this};
    /// Backend execution of the phases of one frame Core builds (`rendering::FrameBuilder::buildFrame`)
    /// and the facts those phases read.
    class FrameExecution final : public ipr::rendering::FrameBuildBackend {
    public:
        FrameExecution(LayerRenderer &renderer, std::shared_ptr<RenderContext> context, id<MTLTexture> drawable);
        ~FrameExecution() override;
        double clock() override;
        double currentTime() override;
        bool takeWholeFrameRedraw() override { return renderer_.takeWholeFrameRedraw(); }
        const void *targetIdentity() override { return &renderer_; }
        bool isSampleable(const ipr::rendering::SurfaceRef &surface) override;
        ipr::rendering::SurfaceRef frameTarget() override;
        ipr::rendering::FrameTraversalBackend &traversal() override { return renderer_.traversalBackend_; }
        void beginComposition() override { renderer_.traversalRoot_ = *context_; }
        void drawRootList(const ipr::rendering::ContentList &contents, const ipr::rendering::SurfaceRef &target, const CaptureTarget *capture) override;
        bool retainsFrameTarget() override { return true; }
        uint64_t frameTargetGeneration() override { return renderer_.frameTargetGeneration_; }
        ipr::rendering::SurfaceRef acquireFrameSurface(size_t width, size_t height) override;
        void releaseFrameSurface(const ipr::rendering::SurfaceRef &surface) override;
        void copyFrameRegion(
            const ipr::rendering::SurfaceRef &from,
            std::array<int32_t, 2> sourceOrigin,
            const ipr::rendering::SurfaceRef &to,
            ipr::rendering::PixelBounds region
        ) override;
        LayerRef rootLayer() override { return renderer_.renderLayer(); }
        const ipr::rendering::RenderTree *renderTree() override { return renderer_.renderTree(); }
        ipr::rendering::ContentBackend &contents() override { return renderer_.contentExecution_; }
        double takeUpdateTime() override;
        void verifyScene() override;
        void sceneDidUpdate() override;

    private:
        LayerRenderer &renderer_;
        std::shared_ptr<RenderContext> context_;
        id<MTLTexture> drawable_;
    };
    /// Executes a Core draw list (`rendering::FrameBuilder::drawList`) into one target in
    /// one execution context.
    class DrawListExecution final : public ipr::rendering::DrawListBackend {
    public:
        DrawListExecution(LayerRenderer &renderer, id<MTLTexture> target, std::shared_ptr<RenderContext> context)
            : renderer_(renderer), target_(target), context_(std::move(context)) {}
        const ipr::RenderContext &context() const override { return *context_; }
        bool canDrawComposites() override;
        bool hasOpenPass() const override { return (bool)context_->currentRenderTask; }
        void drawCompositeRun(ipr::rendering::CompositeBatcher &batcher, ipr::rendering::CompositeRun &run, ipr::rendering::LoadAction load) override;
        void endPass() override { context_->endRenderEncoding(); }
        void releaseSurface(const ipr::rendering::SurfaceRef &surface) override;
        uint64_t allocatedBytes(const ipr::rendering::SurfaceRef &surface) const override;
        ipr::rendering::SurfaceRef acquireDrawableSurface(size_t width, size_t height) override;
        ipr::rendering::SurfaceRef acquireTargetSurface(size_t width, size_t height) override;
        void drawNestedList(const ipr::rendering::DrawListRequest &request, const std::optional<ipr::rendering::GroupSurfaceLayout> &layout) override;
        bool copySurfaceRegion(const ipr::rendering::BlitStep &step) override;
        ipr::rendering::SurfaceRef errorSurface() override;
        std::unique_ptr<ipr::rendering::RasterExecution> groupExecution(
            const ipr::RenderContext &layout,
            const ipr::rendering::BackdropChain *chain,
            const ipr::rendering::SurfaceRef &chainSource
        ) override;
        void drawGroupList(
            const ipr::rendering::DrawListRequest &request,
            const ipr::RenderContext &layout,
            const ipr::rendering::BackdropChain *chain,
            const ipr::rendering::SurfaceRef &chainSource
        ) override;
        bool compositeVibrantColorMatrix(
            const ipr::rendering::PointwiseFilterDraw &draw,
            const DeferredGroup &group,
            const ipr::RenderContext &layout
        ) override;
        std::unique_ptr<ipr::rendering::ProjectionBackend> projection() override;
        bool supportsImageBlocks() override;
        ipr::rendering::SurfaceRef acquireCaptureSurface(size_t width, size_t height, ipr::rendering::BackdropCopyForm form) override;
        bool encodeBackdropCopy(const ipr::rendering::BackdropCopy &copy) override;
        void encodeBackdropLumaMeasurement(
            const ipr::rendering::SurfaceRef &surface,
            const ipr::rendering::PixelBounds &region,
            std::function<void(float)> completion
        ) override;
        std::optional<ipr::rendering::BackdropChain> prepareGlassChain(
            const ipr::rendering::SurfaceRef &output,
            const ipr::rendering::PixelBounds &rect,
            const ipr::rendering::VariableBlurChain &chain
        ) override;
        void retainForPersistentUse(const ipr::rendering::SurfaceRef &surface) override;
        void returnFromPersistentUse(const ipr::rendering::SurfaceRef &surface) override;
        bool isTargetSampleable() override { return textureIsSampleable(target_); }
        bool supportsProgrammableBlending() const override;
        bool supportsCornerMaskAttachment() override;
        bool hasAliasedCornerMaskPipelines() override;
        bool hasPackedCornerMaskPipelines(ipr::rendering::CornerMaskRestore restore) override;
        ipr::rendering::OpenPassIdentity openPass() const override;
        bool openLoadingPass() override;
        ipr::rendering::SurfaceRef saveCornerRegions(
            size_t width,
            size_t height,
            const std::vector<ipr::rendering::CornerMaskSave> &saves,
            uint64_t savedPixels
        ) override;
        bool encodeCornerMaskIndices(const ipr::rendering::CornerMaskIndices &indices) override;
        void drawCornerMaskCopy(const ipr::rendering::CornerMaskDraw &draw) override;
        void drawCornerMaskRestore(const ipr::rendering::CornerMaskDraw &draw, const ipr::rendering::SurfaceRef &saved) override;
        void traceAccumulatedCapture(
            const DeferredGroup &group,
            const CaptureTarget &capture,
            size_t firstPass,
            size_t index,
            const ipr::rendering::SurfaceRef &accumulated,
            const ipr::rendering::PixelEdges &held
        ) override;
        bool tracesGroups() const override { return renderer_.traceGroups_; }
        void traceGroup(
            const DeferredGroup &group,
            bool accumulates,
            uint64_t encodersBefore,
            uint64_t filtersBefore,
            bool directComposition
        ) override;

    private:
        LayerRenderer &renderer_;
        id<MTLTexture> target_;
        std::shared_ptr<RenderContext> context_;
        id<MTLRenderPipelineState> pipeline_ = nil;
    };
    /// Execution of one raster, filter chain, or output copy in one Metal context
    /// (`rendering::RasterExecution`).
    class OffscreenExecution final : public ipr::rendering::RasterExecution {
    public:
        OffscreenExecution(LayerRenderer &renderer, std::shared_ptr<RenderContext> context)
            : renderer_(renderer), context_(std::move(context)) {}
        const ipr::RenderContext &context() const override { return *context_; }
        std::optional<FilterOutput> applyFilter(const std::shared_ptr<ipr::Filter> &filter, const FilterInputs &inputs) override;
        std::optional<FilterOutput> drawColorMatrix(const ipr::rendering::FilterChainNode &node, const RenderContent &input, bool inPlace) override;
        void releaseSurface(const ipr::rendering::SurfaceRef &surface) override;
        bool isPlaceholderSurface(const ipr::rendering::SurfaceRef &surface) const override;
        bool supportsProgrammableBlending() const override;
        ipr::rendering::SurfaceRef acquireRasterSurface() override;
        void drawList(const ipr::rendering::ContentList &contents, const ipr::rendering::SurfaceRef &target, const CaptureTarget *capture) override;
        ipr::rendering::SurfaceRef copyOutput(const ipr::rendering::OutputCopy &copy) override;
        ipr::rendering::SurfaceRef acquireFieldSurface(size_t width, size_t height) override;
        ipr::rendering::SurfaceRef allocateRetainedFieldSurface(const ipr::rendering::PixelBounds &allocation) override;
        bool drawSDFField(const ipr::rendering::SDFFieldDraw &draw, const ipr::rendering::SurfaceRef &target) override;
        ipr::DestinationPrecision destinationPrecision() const override;
        ipr::rendering::BlurCapabilities blurCapabilities() const override;
        ipr::rendering::SurfaceRef prepareBlurSource(const RenderContent &input, const ipr::rendering::PixelBounds &bounds) override;
        ipr::rendering::SurfaceRef drawBlur(const ipr::rendering::BlurDraw &blur) override;
        ipr::rendering::SurfaceRef drawVariableBlur(const ipr::rendering::VariableBlurDraw &draw) override;
        ipr::rendering::SurfaceRef drawPointwiseFilter(const ipr::rendering::PointwiseFilterDraw &draw) override;
        ipr::rendering::SurfaceRef colorMapSurface(const std::shared_ptr<const ipr::ImageSource> &source) override;
        const ipr::rendering::BackdropChain *backdropChainFor(const ipr::rendering::SurfaceRef &surface) const override {
            return context_->backdropChainFor(surface);
        }
        ipr::rendering::SurfaceRef drawGlassBackground(const ipr::rendering::GlassBackgroundFilterDraw &draw) override;
        ipr::rendering::SurfaceRef drawGlassForeground(const ipr::rendering::GlassForegroundFilterDraw &draw) override;
        ipr::rendering::SurfaceRef drawSDFEffect(
            const ipr::rendering::SDFEffectDraws &draws,
            const RenderContent &field,
            const std::array<uint32_t, 4> &scissor,
            const ipr::RenderContext &effectContext
        ) override;

    private:
        LayerRenderer &renderer_;
        std::shared_ptr<RenderContext> context_;
    };
    /// The execution state the frame's node contexts carry: the root context's when the builder
    /// derived them (`FrameBuilder::prepareCompositionContexts`).
    RenderContext traversalRoot_;
    /// `layout` executed with the frame root's execution state.
    std::shared_ptr<RenderContext> executionContext(const ipr::RenderContext &layout) const {
        return std::make_shared<RenderContext>(traversalRoot_.withLayout(layout));
    }
    /// The last committed submission seen when a frame ended: the resource budget retires what the
    /// frames committed since then released.
    uint64_t endedFrameSubmission_ = 0;
    /// One total over every resident resource; the raster and backdrop caches admit through it.
    /// Declared before them: their eviction callbacks refer to themselves, not to the budget.
    ipr::rendering::ResourceBudget resourceBudget_;
    BOOL rasterCacheEnabled_{};

    bool traceGroups_ = false;
    /// `IPR_FRAME_DIGEST=1`: the copied pixels of each submitted frame, by submission.
    std::deque<std::pair<uint64_t, id<MTLBuffer>>> digestBuffers_;
    struct LumaBufferPair {
        id<MTLBuffer> partial = nil;
        id<MTLBuffer> result = nil;
    };
    struct FrameLumaMeasurement {
        LumaBufferPair buffers;
        std::function<void(float)> completion;
    };
    struct PendingLumaMeasurement {
        uint64_t submission = 0;
        LumaBufferPair buffers;
        std::function<void(float)> completion;
    };
    std::vector<LumaBufferPair> lumaBufferPool_;
    std::vector<FrameLumaMeasurement> frameLumaMeasurements_;
    std::deque<PendingLumaMeasurement> pendingLumaMeasurements_;
    std::vector<std::function<void()>> completedLumaNotifications_;
};
} // namespace ipr::metal
