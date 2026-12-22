//
//  Created by ktiays on 2026/11/24.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/FrameBuilder.h"
#include "Rendering/FrameMetrics.h"
#include "Rendering/LayerRenderer.h"
#include "Rendering/SceneSnapshot.h"
#include "WebGL/BackdropCopy.h"
#include "WebGL/BackdropLuma.h"
#include "WebGL/Composite.h"
#include "WebGL/Contents/ContentRasterizer.h"
#include "WebGL/CornerMask.h"
#include "WebGL/Device.h"
#include "WebGL/Filters/BlurPassEncoder.h"
#include "WebGL/Filters/FilterPass.h"
#include "WebGL/Filters/Glass.h"
#include "WebGL/Filters/VariableBlur.h"
#include "WebGL/FrameEncoder.h"
#include "WebGL/MeshDraw.h"
#include "WebGL/PathField.h"
#include "WebGL/Projection.h"
#include "WebGL/RenderOutput.h"
#include "WebGL/SDF/SDFFieldPass.h"
#include "WebGL/SurfaceTable.h"
#include "WebGL/TexturePool.h"
#include "WebGL/UploadArena.h"
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>

namespace ipr::webgl {

class FrameExecution;
class TraversalExecution;
class DrawListExecution;
class OffscreenExecution;
class ProjectionExecution;
class ContentExecution;
class ShadowExecution;

/// The WebGL 2 renderer: executes the frames Core builds (`rendering::FrameBuilder`) on a WebGL 2.0 context
///. It renders on its
/// owning thread (`ThreadingMode::Synchronous`).
class LayerRenderer final : public ipr::LayerRenderer {
public:
    explicit LayerRenderer(std::shared_ptr<Device> device);
    ~LayerRenderer() override;
    LayerRenderer(const LayerRenderer &) = delete;
    LayerRenderer &operator=(const LayerRenderer &) = delete;

    Device &device() const {
        return *device_;
    }

    const std::shared_ptr<RenderOutput> &output() const {
        return output_;
    }

    /// The output frames draw into; null leaves redraws pending.
    void setOutput(std::shared_ptr<RenderOutput> output);
    /// Links the common composite programs synchronously ahead of the first frame.
    bool prepare(TextureFormat format = TextureFormat::RGBA8);
    /// Starts asynchronous program compilation for `format` and its intermediate surfaces, calling `completion`
    /// on the owning thread (`Device::processEvents`) once every program has settled.
    void prepareAsync(TextureFormat format, std::function<void(bool)> completion);

    /// Features a frame needed that are not supported yet, by name (each reported once).
    const std::set<std::string> &unsupportedFeatures() const {
        return unsupportedFeatures_;
    }

    /// The frame encoder's checks and declaration/transition audit statistics.
    FrameEncoder &frameEncoder() {
        return encoder_;
    }

    const FrameEncoder &frameEncoder() const {
        return encoder_;
    }

    /// Frames submitted since the renderer was created.
    uint64_t submittedFrameCount() const {
        return submittedFrames_;
    }

    /// Submitted frames that redrew only their damage into the retained frame target.
    uint64_t damageRedrawFrameCount() const {
        return damageRedrawFrames_;
    }

    /// Corner masks restored on the packed route since the renderer was created.
    uint64_t cornerMaskCount() const {
        return cornerMaskRestores_;
    }

    /// Whether an asynchronous GPU readback (`tracksLuma`) is still awaiting `Device::processEvents`.
    bool hasPendingWork() const {
        return backdropLuma_.hasPendingMeasurements();
    }

    /// Frame metrics of the last frame submitted while `recordsFrameMetrics()` was enabled.
    const FrameMetrics &frameMetrics() const {
        return lastFrameMetrics_;
    }

    void setRecordsFrameMetrics(bool records) {
        recordsFrameMetrics_ = records;
    }

    bool recordsFrameMetrics() const {
        return recordsFrameMetrics_;
    }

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
    void finishFrame();
    void populateFrameMetrics(
        FrameMetrics &metrics,
        const rendering::FrameBuildResult &built,
        double frameStartSeconds,
        double encodedSeconds
    );

    std::shared_ptr<ContentRasterizer> rasterizerForContent(const std::shared_ptr<LayerContent> &content);
    std::shared_ptr<ContentRasterizer> rasterizerForLayer(const std::shared_ptr<Layer> &layer);
    void drawContents(const rendering::DrawListRequest &request, const RenderContext &layout);
    rendering::SurfaceRef acquireSurface(size_t width, size_t height);
    rendering::SurfaceRef acquireSurface(
        size_t width,
        size_t height,
        TextureFormat format,
        TextureUsage usage
    );
    void releaseSurface(const rendering::SurfaceRef &surface);
    void returnPersistentSurface(const rendering::SurfaceRef &surface);
    uint64_t ownedSurfaceBytes();
    rendering::SurfaceRef errorSurface();
    rendering::SurfaceRef transparentSurface();
    TextureFormat intermediateFormat() const;
    rendering::SurfaceRef zeroTile(TextureFormat format);
    std::optional<rendering::FilterOutput> applyFilter(
        const std::shared_ptr<Filter> &filter,
        const rendering::FilterInputs &inputs,
        const RenderContext &layout
    );
    FilterContext filterContext(const RenderContext &layout);
    BlurContext blurContext();
    void reportEffectFailure(const char *effect, const std::string &failure);
    void reportUnsupported(const char *feature);

    std::shared_ptr<Device> device_;
    std::shared_ptr<RenderOutput> output_;
    TexturePool pool_;
    SurfaceTable surfaces_;
    FrameEncoder encoder_;
    CompositePrograms composites_;
    ProjectionPrograms projections_;
    MeshPrograms meshes_;
    CornerMaskPrograms cornerMasks_;
    FilterPrograms filters_;
    BlurPrograms blurs_;
    BackdropCopyPrograms backdropCopies_;
    BackdropLumaPrograms backdropLuma_;
    VariableBlurPrograms variableBlurs_;
    GlassPrograms glass_;
    SDFFieldPrograms sdfFields_;
    std::map<std::weak_ptr<Filter>, std::unique_ptr<FilterPass>, std::owner_less<std::weak_ptr<Filter>>> filterPasses_;
    UploadArena uploads_{UploadArena::Kind::data};
    UploadArena parameterUploads_{UploadArena::Kind::data, 64 * 1024};
    UploadArena indices_{UploadArena::Kind::index, 64 * 1024};
    ClipTable clips_;
    PathFieldRasterizer pathFields_;
    std::map<uint32_t, rendering::SurfaceRef> zeroTiles_;
    rendering::SceneSnapshot scene_;
    rendering::FrameBuilder frameBuilder_{scene_};
    std::unique_ptr<TraversalExecution> traversal_;
    std::unique_ptr<ContentExecution> contents_;
    std::unique_ptr<ShadowExecution> shadows_;
    std::map<
        std::weak_ptr<LayerContent>,
        std::shared_ptr<ContentRasterizer>,
        std::owner_less<std::weak_ptr<LayerContent>>
    > rasterizers_;
    RenderContext traversalRoot_;
    rendering::SurfaceRef drawable_;
    TextureFormat destinationFormat_ = TextureFormat::Undefined;
    std::shared_ptr<Texture> frameTargetTexture_;
    rendering::SurfaceRef frameTarget_;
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
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

} // namespace ipr::webgl
