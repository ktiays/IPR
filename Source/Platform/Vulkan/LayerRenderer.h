//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/FrameBuilder.h"
#include "Rendering/FrameMetrics.h"
#include "Rendering/LayerRenderer.h"
#include "Rendering/SceneSnapshot.h"
#include "Vulkan/BackdropCopy.h"
#include "Vulkan/BackdropLuma.h"
#include "Vulkan/Composite.h"
#include "Vulkan/Contents/ContentRasterizer.h"
#include "Vulkan/CornerMask.h"
#include "Vulkan/DescriptorArena.h"
#include "Vulkan/Device.h"
#include "Vulkan/Filters/BlurPassEncoder.h"
#include "Vulkan/Filters/FilterPass.h"
#include "Vulkan/Filters/Glass.h"
#include "Vulkan/Filters/VariableBlur.h"
#include "Vulkan/FrameEncoder.h"
#include "Vulkan/MeshDraw.h"
#include "Vulkan/PathField.h"
#include "Vulkan/Projection.h"
#include "Vulkan/RenderOutput.h"
#include "Vulkan/SDF/SDFFieldPass.h"
#include "Vulkan/StagingUploads.h"
#include "Vulkan/SurfaceTable.h"
#include "Vulkan/TexturePool.h"
#include "Vulkan/UploadArena.h"
#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace ipr::vulkan {

class FrameExecution;
class TraversalExecution;
class DrawListExecution;
class OffscreenExecution;
class ProjectionExecution;
class ContentExecution;
class ShadowExecution;

/// Executes frames built by `rendering::FrameBuilder` against Vulkan.
class LayerRenderer final : public ipr::LayerRenderer {
public:
    explicit LayerRenderer(std::shared_ptr<Device> device);
    ~LayerRenderer() override;

    LayerRenderer(const LayerRenderer &) = delete;
    LayerRenderer &operator=(const LayerRenderer &) = delete;

    bool isValid() const { return device_ != nullptr; }
    Device &device() const { return *device_; }
    const std::shared_ptr<Device> &sharedDevice() const { return device_; }

    const std::shared_ptr<RenderOutput> &output() const { return output_; }
    void setOutput(std::shared_ptr<RenderOutput> output);
    Size pixelSize() const;

    /// Pre-creates composite pipelines for `format` and its intermediate format before the first frame.
    bool prepare(VkFormat format);

    /// Releases pooled and transient resources between frames.
    void releaseTransientResources();

    /// Synchronously reads back the most recently rendered logical output into `outRGBA` as RGBA8.
    bool readbackOutputRGBA8(std::vector<uint8_t> &outRGBA, uint32_t &outWidth, uint32_t &outHeight);

    uint64_t validationIssueCount() const { return device_ ? device_->validationIssueCount() : 0; }
    uint64_t submittedFrameCount() const { return submittedFrames_; }
    uint64_t cornerMaskCount() const { return cornerMaskRestores_; }
    bool hasPendingWork() const { return backdropLuma_.hasPendingMeasurements(); }
    void pollCompletedWork() {
        if (device_) {
            device_->pollCompletedSubmissions();
        }
    }

    const FrameEncoder &frameEncoder() const { return encoder_; }
    FrameEncoder &frameEncoder() { return encoder_; }

    const FrameMetrics &frameMetrics() const { return lastFrameMetrics_; }
    void setRecordsFrameMetrics(bool records) { recordsFrameMetrics_ = records; }
    bool recordsFrameMetrics() const { return recordsFrameMetrics_; }
    void setRecordsGPUTimestamps(bool records) { recordsGPUTimestamps_ = records; }
    bool recordsGPUTimestamps() const { return recordsGPUTimestamps_; }
    void setCompletedFrameMetricsHandler(std::function<void(const FrameMetrics &)> handler) {
        completedFrameMetricsHandler_ = std::move(handler);
    }
    double lastAcquireMS() const { return lastAcquireMS_; }
    double lastSubmitMS() const { return lastSubmitMS_; }
    double lastPresentMS() const { return lastPresentMS_; }

    #if defined(IPR_DEBUG)
    void setCapturesFrames(bool captures) { capturesFrames_ = captures; }
    bool capturesFrames() const { return capturesFrames_; }
    const std::vector<uint8_t> &capturedFrameRGBA8() const { return capturedFrameRGBA8_; }
    uint32_t capturedFrameWidth() const { return capturedFrameWidth_; }
    uint32_t capturedFrameHeight() const { return capturedFrameHeight_; }
    #endif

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
    void restoreUnsubmittedFrame();

    std::shared_ptr<ContentRasterizer> rasterizerForContent(const std::shared_ptr<LayerContent> &content);
    std::shared_ptr<ContentRasterizer> rasterizerForLayer(const std::shared_ptr<Layer> &layer);
    void drawContents(const rendering::DrawListRequest &request, const RenderContext &layout);

    rendering::SurfaceRef acquireSurface(size_t width, size_t height);
    rendering::SurfaceRef acquireSurface(size_t width, size_t height, VkFormat format, TextureUsage usage);
    void releaseSurface(const rendering::SurfaceRef &surface);
    rendering::SurfaceRef errorSurface();
    rendering::SurfaceRef transparentSurface();
    rendering::SurfaceRef zeroTile(VkFormat format);
    VkFormat intermediateFormat() const;

    std::optional<rendering::FilterOutput> applyFilter(
        const std::shared_ptr<Filter> &filter,
        const rendering::FilterInputs &inputs,
        const RenderContext &layout
    );
    FilterContext filterContext(const RenderContext &layout);
    BlurContext blurContext();
    ContentContext contentContext();
    void populateFrameMetrics(FrameMetrics &metrics, double frameStartSeconds);
    uint64_t ownedSurfaceBytes();
    void reportEffectFailure(const char *effect, const std::string &failure);

    std::shared_ptr<Device> device_;
    std::shared_ptr<RenderOutput> output_;
    TexturePool pool_;
    SurfaceTable surfaces_;
    DescriptorArena descriptors_;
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
    std::vector<PendingBackdropLumaMeasurement> frameLumaMeasurements_;

    std::map<std::weak_ptr<Filter>, std::unique_ptr<FilterPass>, std::owner_less<std::weak_ptr<Filter>>> filterPasses_;
    UploadArena uploads_;
    StagingUploads staging_;
    UploadArena scratch_;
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
    FrameMetrics *activeMetrics_ = nullptr;
    rendering::SurfaceRef drawable_;
    VkFormat destinationFormat_ = VK_FORMAT_UNDEFINED;

    std::shared_ptr<Image> logicalTargetImage_;
    rendering::SurfaceRef logicalTargetSurface_;
    std::shared_ptr<Image> lastLogicalOutputImage_;

    std::shared_ptr<Image> frameTargetImage_;
    rendering::SurfaceRef frameTarget_;
    std::shared_ptr<Image> errorImage_;
    rendering::SurfaceRef errorSurface_;
    std::map<uint32_t, std::pair<std::shared_ptr<Image>, rendering::SurfaceRef>> transparentSurfaces_;
    std::vector<rendering::SurfaceRef> retiredPersistentSurfaces_;

    std::set<std::string> effectFailures_;
    DiagnosticGate frameGate_;
    uint64_t frameSequence_ = 0;
    uint64_t submittedFrames_ = 0;
    uint64_t cornerMaskRestores_ = 0;
    bool recordsFrameMetrics_ = true;
    bool recordsGPUTimestamps_ = false;
    std::function<void(const FrameMetrics &)> completedFrameMetricsHandler_;
    double lastAcquireMS_ = 0.0;
    double lastSubmitMS_ = 0.0;
    double lastPresentMS_ = 0.0;
    FrameMetrics lastFrameMetrics_{};

    #if defined(IPR_DEBUG)
    bool capturesFrames_ = false;
    std::vector<uint8_t> capturedFrameRGBA8_;
    uint32_t capturedFrameWidth_ = 0;
    uint32_t capturedFrameHeight_ = 0;
    #endif
};

} // namespace ipr::vulkan
