//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/FrameBuilder.h"
#include "Rendering/FrameMetrics.h"
#include "Rendering/LayerRenderer.h"
#include "Rendering/SceneSnapshot.h"
#include "WebGPU/BackdropCopy.h"
#include "WebGPU/BackdropLuma.h"
#include "WebGPU/Composite.h"
#include "WebGPU/Contents/ContentRasterizer.h"
#include "WebGPU/CornerMask.h"
#include "WebGPU/Device.h"
#include "WebGPU/FrameEncoder.h"
#include "WebGPU/MeshDraw.h"
#include "WebGPU/Filters/BlurPassEncoder.h"
#include "WebGPU/Filters/FilterPass.h"
#include "WebGPU/Filters/Glass.h"
#include "WebGPU/Filters/VariableBlur.h"
#include "WebGPU/PathField.h"
#include "WebGPU/Projection.h"
#include "WebGPU/RenderOutput.h"
#include "WebGPU/SDF/SDFFieldPass.h"
#include "WebGPU/StagingUploads.h"
#include "WebGPU/SurfaceTable.h"
#include "WebGPU/TexturePool.h"
#include "WebGPU/UploadArena.h"
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>

namespace ipr::webgpu {

class FrameExecution;
class TraversalExecution;
class DrawListExecution;
class OffscreenExecution;
class ProjectionExecution;
class ContentExecution;
class ShadowExecution;

/// The WebGPU renderer: executes the frames Core builds (`rendering::FrameBuilder`) as
/// `metal::LayerRenderer` does. It renders on its owning thread (`ThreadingMode::Synchronous`): in the browser,
/// the backend's main target, WebGPU objects belong to the page's thread.
///
/// The interfaces Core calls are all implemented. Executed today: the frame's facts, the root, nested
/// and offscreen draw lists with their composite runs (solid fills, textured entries, opacity, rounded
/// clips, edge antialiasing), contents (solid fills, images and shape paths in atlases), projection, layer
/// and path shadows, corner masks, backdrop captures, blurs, variable blurs and their chains, the glass
/// background and foreground, SDF fields and effects, the raster cache, and the frame target. Not supported yet,
/// each failing through its result so Core shows the failure (reported once per feature): output copies and
/// external filters. Corner masks take the packed route, the general form; color-matrix nodes and the
/// pointwise filters are drawn into surfaces of their own.
class LayerRenderer final : public ipr::LayerRenderer {
public:
    explicit LayerRenderer(std::shared_ptr<Device> device);
    ~LayerRenderer() override;
    LayerRenderer(const LayerRenderer &) = delete;
    LayerRenderer &operator=(const LayerRenderer &) = delete;

    Device &device() const { return *device_; }
    const std::shared_ptr<RenderOutput> &output() const { return output_; }
    /// The output frames draw into; null leaves redraws pending.
    void setOutput(std::shared_ptr<RenderOutput> output);
    /// Creates the common composite pipelines of `format` synchronously before the first frame.
    bool prepare(WGPUTextureFormat format);
    /// Queues asynchronous creation of every pipeline the renderer uses for `format` and its
    /// intermediate surfaces, calling `completion` on the owning thread (`Device::processEvents`) once
    /// every pipeline has settled.
    void prepareAsync(WGPUTextureFormat format, std::function<void(bool)> completion);

    /// Features a frame needed that are not supported yet, by name (each reported once).
    const std::set<std::string> &unsupportedFeatures() const { return unsupportedFeatures_; }
    /// The frame encoder's checks (usage defects and conflicts, failed operations).
    const FrameEncoder &frameEncoder() const { return encoder_; }
    /// Frames submitted since the renderer was created.
    uint64_t submittedFrameCount() const { return submittedFrames_; }
    /// The submitted frames that redrew only their damage into the retained frame target.
    uint64_t damageRedrawFrameCount() const { return damageRedrawFrames_; }
    /// Corner masks restored on the packed route since the renderer was created.
    uint64_t cornerMaskCount() const { return cornerMaskRestores_; }
    /// Whether an asynchronous GPU readback (`tracksLuma`) is still awaiting `Device::processEvents`.
    bool hasPendingWork() const { return backdropLuma_.hasPendingMeasurements(); }
    /// Frame metrics of the last frame submitted while `recordsFrameMetrics()` was enabled.
    const FrameMetrics &frameMetrics() const { return lastFrameMetrics_; }
    void setRecordsFrameMetrics(bool records) { recordsFrameMetrics_ = records; }
    bool recordsFrameMetrics() const { return recordsFrameMetrics_; }

private:
    friend class FrameExecution;
    friend class TraversalExecution;
    friend class DrawListExecution;
    friend class OffscreenExecution;
    friend class ProjectionExecution;
    friend class ContentExecution;
    friend class ShadowExecution;

    void rootLayerDidChange() override;
    void layerDidChange(Layer &layer, LayerChange change) override;
    bool renderFrame() override;
    /// Releases per-frame state however the frame ended.
    void finishFrame();
    void populateFrameMetrics(
        FrameMetrics &metrics,
        const rendering::FrameBuildResult &built,
        double frameStartSeconds,
        double encodedSeconds
    );

    /// The rasterizer executing `content`, created through the registry on first use and dropped
    /// once its model expires.
    std::shared_ptr<ContentRasterizer> rasterizerForContent(const std::shared_ptr<LayerContent> &content);
    std::shared_ptr<ContentRasterizer> rasterizerForLayer(const std::shared_ptr<Layer> &layer);
    /// Draws `contents` into `target` through Core's draw list (`FrameBuilder::drawList`).
    void drawContents(const rendering::DrawListRequest &request, const RenderContext &layout);
    /// A pooled surface of the frame's intermediate format, or another format.
    rendering::SurfaceRef acquireSurface(size_t width, size_t height);
    rendering::SurfaceRef acquireSurface(size_t width, size_t height, WGPUTextureFormat format, TextureUsage usage);
    /// Returns a pooled surface to the pool; any other surface is left alone.
    void releaseSurface(const rendering::SurfaceRef &surface);
    /// Returns a persistent cache surface back into the pool for reuse.
    void returnPersistentSurface(const rendering::SurfaceRef &surface);
    /// Bytes held by renderer-owned surfaces outside the transient texture pool.
    uint64_t ownedSurfaceBytes();
    rendering::SurfaceRef errorSurface();
    rendering::SurfaceRef transparentSurface();
    /// The format of the frame's offscreen surfaces: Core's rule for the destination's precision.
    WGPUTextureFormat intermediateFormat() const;
    /// The zeroed tile of `format`, created on first use; WebGPU initializes texture contents to zero.
    rendering::SurfaceRef zeroTile(WGPUTextureFormat format);
    /// Applies `filter` to `inputs` in `layout`'s raster, recorded as one filter application of the frame
    /// description (Metal's `applyFilter`); nothing (reported) for a filter not supported yet.
    std::optional<rendering::FilterOutput> applyFilter(const std::shared_ptr<Filter> &filter, const rendering::FilterInputs &inputs, const RenderContext &layout);
    FilterContext filterContext(const RenderContext &layout);
    BlurContext blurContext();
    /// Reports an effect Core built that could not be executed (`effect`, as "a blur"), once per reason.
    void reportEffectFailure(const char *effect, const std::string &failure);
    /// Reports a feature a frame needed that is not supported yet, once per name.
    void reportUnsupported(const char *feature);

    std::shared_ptr<Device> device_;
    std::shared_ptr<RenderOutput> output_;
    TexturePool pool_;
    SurfaceTable surfaces_;
    FrameEncoder encoder_;
    CompositePipelines composites_;
    ProjectionPipelines projections_;
    MeshPipelines meshes_;
    CornerMaskPipelines cornerMasks_;
    FilterPipelines filters_;
    BlurPipelines blurs_;
    BackdropCopyPipelines backdropCopies_;
    BackdropLumaPipelines backdropLuma_;
    VariableBlurPipelines variableBlurs_;
    GlassPipelines glass_;
    SDFFieldPipelines sdfFields_;
    /// The execution of each filter model, created through the registry and dropped once the model expires.
    std::map<std::weak_ptr<Filter>, std::unique_ptr<FilterPass>, std::owner_less<std::weak_ptr<Filter>>> filterPasses_;
    UploadArena uploads_;
    /// Encoded contents' parameter blocks, bound by their encoders as uniform or storage buffers
    /// (`ContentEncoderArguments::parameterBuffer`); reset and flushed with `uploads_`.
    UploadArena parameterUploads_;
    StagingUploads staging_;
    /// GPU-only frame memory: the path field kernel's rows on their way into atlas slots.
    UploadArena scratch_;
    PathFieldRasterizer pathFields_;
    /// A zeroed tile per texture format, the source that clears atlas slots (Metal's `atlasClearTiles_`).
    std::map<uint32_t, rendering::SurfaceRef> zeroTiles_;
    rendering::SceneSnapshot scene_;
    rendering::FrameBuilder frameBuilder_{scene_};
    std::unique_ptr<TraversalExecution> traversal_;
    std::unique_ptr<ContentExecution> contents_;
    std::unique_ptr<ShadowExecution> shadows_;
    std::map<std::weak_ptr<LayerContent>, std::shared_ptr<ContentRasterizer>, std::owner_less<std::weak_ptr<LayerContent>>>
        rasterizers_;
    /// The execution state of the frame's node contexts: the frame root's (`beginComposition`).
    RenderContext traversalRoot_;
    /// The frame's drawable and its format, while a frame is built.
    rendering::SurfaceRef drawable_;
    WGPUTextureFormat destinationFormat_ = WGPUTextureFormat_Undefined;
    /// Drawn into when the drawable cannot be sampled and the frame reads its target, then copied to
    /// the drawable; kept across frames while the drawable's size and format stay.
    std::shared_ptr<Texture> frameTargetTexture_;
    rendering::SurfaceRef frameTarget_;
    /// Counts the frame targets made: Core redraws a frame's damage only into the target it drew last.
    uint64_t frameTargetGeneration_ = 0;
    uint64_t damageRedrawFrames_ = 0;
    rendering::SurfaceRef errorSurface_;
    std::map<uint32_t, rendering::SurfaceRef> transparentSurfaces_;
    std::set<std::string> unsupportedFeatures_;
    std::set<std::string> effectFailures_;
    DiagnosticGate frameGate_;
    uint64_t submittedFrames_ = 0;
    uint64_t cornerMaskRestores_ = 0;
    bool recordsFrameMetrics_ = false;
    uint64_t frameSequence_ = 0;
    FrameMetrics *activeMetrics_ = nullptr;
    FrameMetrics lastFrameMetrics_{};
    std::vector<PendingBackdropLumaMeasurement> frameLumaMeasurements_;
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

} // namespace ipr::webgpu
