//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Vulkan/LayerRenderer.h"
#include "Rendering/CompositeBatcher.h"
#include "Rendering/ContextMapping.h"
#include "Rendering/GaussianBlurRender.h"
#include "Rendering/RasterGeometry.h"
#include "Rendering/RectGeometry.h"
#include "Rendering/RenderContentRegion.h"
#include "Rendering/Shadow/ShadowGaussianLevels.h"
#include "Scene/LayerContent.h"
#include "Scene/LayerOutput.h"
#include "Scene/SDFLayer.h"
#include "Vulkan/Contents/ContentRegistry.h"
#include "Vulkan/Contents/EncodedContent.h"
#include "Vulkan/Filters/FilterRegistry.h"
#include "Vulkan/MappedBuffer.h"
#include "Vulkan/PixelFormat.h"
#include "Vulkan/Readback.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

namespace ipr::vulkan {

using namespace ipr::rendering;

namespace {

constexpr const char *kCategory = "Vulkan";

bool isUnorm8Format(VkFormat format) {
    return format == VK_FORMAT_R8G8B8A8_UNORM || format == VK_FORMAT_B8G8R8A8_UNORM;
}

double monotonicSeconds() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

ContentRasterizer &rasterizer(const ContentHandle &content) {
    return *static_cast<ContentRasterizer *>(content.get());
}

bool uploadStaticImageLevels(
    Device &device,
    Image &destination,
    const uint8_t *bytes,
    size_t totalBytes,
    uint32_t mipCount
) {
    MappedBuffer staging(device.device());
    if (staging.create(device.physicalDevice(), totalBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT) != VK_SUCCESS ||
        !staging.contents()) {
        return false;
    }
    std::memcpy(staging.contents(), bytes, totalBytes);

    const uint32_t texelBytes = bytesPerPixel(destination.format());
    if (texelBytes == 0) {
        return false;
    }

    const VkBuffer bufferHandle = staging.handle();
    const bool ok = device.submitImmediate([&](VkCommandBuffer cmd) {
        FrameEncoder::transitionImageLevels(
            cmd,
            destination,
            0,
            mipCount,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_ACCESS_TRANSFER_WRITE_BIT,
            false
        );

        VkDeviceSize bufferOffset = 0;
        uint32_t width = destination.width();
        uint32_t height = destination.height();
        for (uint32_t level = 0; level < mipCount; ++level) {
            VkBufferImageCopy region{};
            region.bufferOffset = bufferOffset;
            region.bufferRowLength = 0;
            region.bufferImageHeight = 0;
            region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            region.imageSubresource.mipLevel = level;
            region.imageSubresource.baseArrayLayer = 0;
            region.imageSubresource.layerCount = 1;
            region.imageExtent = {width, height, 1};
            vkCmdCopyBufferToImage(
                cmd,
                bufferHandle,
                destination.image(),
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                1,
                &region
            );
            bufferOffset += VkDeviceSize(width) * height * texelBytes;
            width = std::max(1u, width >> 1);
            height = std::max(1u, height >> 1);
        }

        FrameEncoder::transitionImageLevels(
            cmd,
            destination,
            0,
            mipCount,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_SHADER_READ_BIT,
            true
        );
    });
    return ok;
}

} // namespace

// MARK: - Draw lists

class DrawListExecution final : public DrawListBackend {
public:
    DrawListExecution(LayerRenderer &renderer, SurfaceRef target, RenderContext layout)
        : renderer_(renderer),
          target_(std::move(target)),
          layout_(std::move(layout)) {}

    ~DrawListExecution() override {
        if (open_) {
            IPR_REPORT_MISUSE(kCategory, "a draw list left its pass open");
            endPass();
        }
    }

    const RenderContext &context() const override {
        return layout_;
    }

    bool canDrawComposites() override {
        const Image *target = image(target_);
        return target && renderer_.composites_.pipeline(
            target->format(),
            CompositingMode::SourceOver,
            CompositeVariant::Plain,
            true,
            false
        ) != VK_NULL_HANDLE;
    }

    bool hasOpenPass() const override {
        return open_.has_value();
    }

    void drawCompositeRun(CompositeBatcher &batcher, CompositeRun &run, LoadAction load) override {
        openPassIfNeeded(load == LoadAction::load ? LoadAction::load : LoadAction::clear);
        FrameEncoder &encoder = renderer_.encoder_;
        std::vector<CompositeBatch> &storage = encoder.frameRecorder().compositeBatches();
        batcher.takeRun(run, storage);
        const std::span<const CompositeBatch> batches = compositeRunBatches(storage, run);
        if (FrameMetrics *metrics = layout_.frameMetrics.get()) {
            metrics->compositeSplitEntries += run.splitEntries;
            metrics->solidFillEntries += run.solidEntries;
            for (const CompositeBatch &batch : batches) {
                const size_t operations = (batch.key.sdfEffectDraw && batch.key.sdfEffectDraw->draws)
                    ? batch.key.sdfEffectDraw->draws->operations.size()
                    : 1;
                metrics->compositeDrawCalls += operations;
                metrics->compositeInstances += operations * batch.items.size();
                if (batch.key.sdfEffectDraw) {
                    metrics->sdfEffectDraws += operations;
                }
                double pixels = 0;
                for (const CompositeDrawItem &item : batch.items) {
                    const auto &piece = item.instance.piece;
                    pixels += std::fabs(item->frame.size.width * (piece[2] - piece[0]) * run.renderScale) *
                        std::fabs(item->frame.size.height * (piece[3] - piece[1]) * run.renderScale);
                }
                if (batch.key.opaque) {
                    metrics->opaqueInstances += operations * batch.items.size();
                    metrics->opaqueShadedPixels += static_cast<uint64_t>(std::llround(pixels)) * operations;
                } else {
                    metrics->blendedInstances += operations * batch.items.size();
                    metrics->blendedShadedPixels += static_cast<uint64_t>(std::llround(pixels)) * operations;
                }
            }
        }
        PreparedCompositeRun prepared = prepareCompositeRun(
            run,
            batches,
            image(target_)->format(),
            renderer_.composites_,
            renderer_.descriptors_,
            renderer_.uploads_,
            renderer_.device_->capabilities().minStorageBufferOffsetAlignment
        );
        if (prepared.unsupportedBatches) {
            renderer_.reportEffectFailure("a composite run", "unsupported batch configuration");
        }
        encoder.addCompositeRun(*open_, run, prepared.reads, std::move(prepared.draw));
    }

    void endPass() override {
        if (open_) {
            renderer_.encoder_.endDraw(*open_);
            open_.reset();
        }
    }

    void releaseSurface(const SurfaceRef &surface) override {
        renderer_.releaseSurface(surface);
    }

    uint64_t allocatedBytes(const SurfaceRef &surface) const override {
        const Image *object = image(surface);
        return object ? object->allocatedBytes() : 0;
    }

    SurfaceRef acquireDrawableSurface(size_t width, size_t height) override {
        return renderer_.acquireSurface(width, height);
    }

    SurfaceRef acquireTargetSurface(size_t width, size_t height) override {
        const Image *target = image(target_);
        if (!target) {
            return nullptr;
        }
        return renderer_.acquireSurface(
            width,
            height,
            target->format(),
            TextureUsage::RenderTarget | TextureUsage::ShaderRead
        );
    }

    void drawNestedList(
        const DrawListRequest &request,
        const std::optional<GroupSurfaceLayout> &layout
    ) override {
        RenderContext nested = layout_;
        if (layout) {
            nested.groupSurface = layout->surface;
            nested.groupSurfaceOrigin = layout->origin;
            nested.groupSurfaceDestinationSize = layout->destinationSize;
        }
        renderer_.drawContents(request, nested);
    }

    bool copySurfaceRegion(const BlitStep &step) override {
        if (step.kind != BlitStepKind::copy || !isValidBlitStep(step)) {
            return false;
        }
        const Image *source = image(step.source);
        const Image *destination = image(step.destination);
        if (!source || !destination || source->format() != destination->format()) {
            return false;
        }
        if ((source->usage() & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) == 0 ||
            (destination->usage() & VK_IMAGE_USAGE_TRANSFER_DST_BIT) == 0) {
            return false;
        }
        endPass();
        renderer_.encoder_.appendBlit({step});
        return true;
    }

    SurfaceRef errorSurface() override {
        return renderer_.errorSurface();
    }

    // MARK: Corner masks

    bool isTargetSampleable() override {
        const Image *target = image(target_);
        return target && (target->usage() & VK_IMAGE_USAGE_SAMPLED_BIT) != 0;
    }

    bool supportsProgrammableBlending() const override {
        return targetSupportsProgrammableBlend();
    }

    bool supportsCornerMaskAttachment() override {
        return targetSupportsProgrammableBlend() &&
            renderer_.device_->capabilities().supportsIndependentBlend;
    }

    bool hasAliasedCornerMaskPipelines() override {
        const Image *target = image(target_);
        return supportsCornerMaskAttachment() && target &&
            renderer_.cornerMasks_.hasAliasedPipelines(target->format());
    }

    bool hasPackedCornerMaskPipelines(CornerMaskRestore restore) override {
        const Image *target = image(target_);
        return target && renderer_.cornerMasks_.hasPackedPipelines(target->format(), restore);
    }

    OpenPassIdentity openPass() const override {
        if (!open_) {
            return {};
        }
        return {
            &renderer_.encoder_,
            static_cast<uint64_t>(*open_),
            renderer_.encoder_.frame().generation(),
            nullptr,
        };
    }

    bool openLoadingPass() override {
        openPassIfNeeded(LoadAction::load);
        return true;
    }

    SurfaceRef saveCornerRegions(
        size_t width,
        size_t height,
        const std::vector<CornerMaskSave> &saves,
        uint64_t savedPixels
    ) override {
        (void)savedPixels;
        const Image *target = image(target_);
        if (!target) {
            return nullptr;
        }
        endPass();
        const SurfaceRef saved = renderer_.acquireSurface(
            width,
            height,
            target->format(),
            TextureUsage::RenderTarget | TextureUsage::ShaderRead
        );
        if (!saved) {
            return nullptr;
        }
        if (!renderer_.cornerMasks_.recordSave(
                renderer_.encoder_,
                renderer_.descriptors_,
                renderer_.uploads_,
                renderer_.device_->capabilities().minStorageBufferOffsetAlignment,
                target_,
                saved,
                saves
            )) {
            renderer_.releaseSurface(saved);
            return nullptr;
        }
        return saved;
    }

    bool encodeCornerMaskIndices(const CornerMaskIndices &indices) override {
        return !indices.indices.empty();
    }

    void drawCornerMaskCopy(const CornerMaskDraw &draw) override {
        const Image *target = image(target_);
        openPassIfNeeded(LoadAction::load);
        if (!target) {
            IPR_REPORT_ERROR(kCategory, "a corner mask could not be copied");
            return;
        }
        const CornerMaskDraw placed = placeCornerMaskDraw(draw, *target);
        if (!renderer_.cornerMasks_.recordCopy(
                renderer_.encoder_,
                *open_,
                renderer_.uploads_,
                renderer_.device_->capabilities().minStorageBufferOffsetAlignment,
                placed,
                target->format()
            )) {
            IPR_REPORT_ERROR(kCategory, "a corner mask could not be copied");
        }
    }

    void drawCornerMaskRestore(const CornerMaskDraw &draw, const SurfaceRef &saved) override {
        const Image *target = image(target_);
        openPassIfNeeded(LoadAction::load);
        if (!target) {
            IPR_REPORT_ERROR(kCategory, "a corner mask could not be restored");
            return;
        }
        const CornerMaskDraw placed = placeCornerMaskDraw(draw, *target);
        if (!renderer_.cornerMasks_.recordRestore(
                renderer_.encoder_,
                *open_,
                renderer_.descriptors_,
                renderer_.uploads_,
                renderer_.device_->capabilities().minStorageBufferOffsetAlignment,
                placed,
                saved,
                target->format()
            )) {
            IPR_REPORT_ERROR(kCategory, "a corner mask could not be restored");
            return;
        }
        ++renderer_.cornerMaskRestores_;
    }

    // MARK: Groups and backdrops

    std::unique_ptr<RasterExecution> groupExecution(
        const RenderContext &layout,
        const BackdropChain *chain,
        const SurfaceRef &chainSource
    ) override;

    void drawGroupList(
        const DrawListRequest &request,
        const RenderContext &layout,
        const BackdropChain *,
        const SurfaceRef &
    ) override {
        renderer_.drawContents(request, layout);
    }

    bool compositeVibrantColorMatrix(
        const PointwiseFilterDraw &draw,
        const DeferredGroup &group,
        const RenderContext &groupLayout
    ) override {
        if (!targetSupportsProgrammableBlend() ||
            !draw.input ||
            !draw.input->surface ||
            draw.input->surface->backendObject() != target_->backendObject()) {
            return false;
        }
        const auto *values = std::get_if<VibrantColorMatrixDraw>(&draw.values);
        const Image *target = image(target_);
        if (!values || !target || !(groupLayout.renderScale > 0.0)) {
            return false;
        }

        const bool groupSurface = groupLayout.groupSurface &&
            groupLayout.groupSurface->backendObject() == target_->backendObject();
        const double extentWidth = groupSurface
            ? groupLayout.groupSurfaceDestinationSize[0]
            : static_cast<double>(target->width());
        const double extentHeight = groupSurface
            ? groupLayout.groupSurfaceDestinationSize[1]
            : static_cast<double>(target->height());
        const double surfaceX = groupSurface ? groupLayout.groupSurfaceOrigin[0] : 0.0;
        const double surfaceY = groupSurface ? groupLayout.groupSurfaceOrigin[1] : 0.0;

        Rect visible = intersectRects(group.rasterRect, rectForProjectionBounds(group.clipRect));
        visible = intersectRects(
            visible,
            Rect{0, 0, extentWidth / groupLayout.renderScale, extentHeight / groupLayout.renderScale}
        );
        if (isEmptyRect(visible)) {
            return false;
        }
        const double x = std::ceil(rectMinX(visible) * groupLayout.renderScale - 0.5);
        const double y = std::ceil(rectMinY(visible) * groupLayout.renderScale - 0.5);
        const double width = std::ceil(rectMaxX(visible) * groupLayout.renderScale - 0.5) - x;
        const double height = std::ceil(rectMaxY(visible) * groupLayout.renderScale - 0.5) - y;
        const double originX = group.rasterRect.origin.x * groupLayout.renderScale;
        const double originY = group.rasterRect.origin.y * groupLayout.renderScale;
        for (const double value : {x, y, width, height, originX, originY}) {
            if (!std::isfinite(value)) {
                return false;
            }
        }
        if (width < 1.0 || height < 1.0 || x < surfaceX || y < surfaceY ||
            x + width - surfaceX > static_cast<double>(target->width()) ||
            y + height - surfaceY > static_cast<double>(target->height())) {
            return false;
        }

        std::vector<RoundedClipData> clips;
        clips.reserve(groupLayout.compositeClips.size());
        for (const RoundedClip &clip : groupLayout.compositeClips) {
            clips.push_back(roundedClipData(clip, groupLayout.compositeClipScale, groupLayout.compositeClipScale));
        }

        VibrantCompositeParameters parameters{};
        parameters.coverageAtlasRect = draw.secondaryRegion.atlasRect;
        parameters.coverageSampleRect = draw.secondaryRegion.sampleRect;
        parameters.coverageFrameMin = draw.secondaryRegion.frameMinPx;
        parameters.coverageFrameMax = draw.secondaryRegion.frameMaxPx;
        parameters.red = values->rows[0];
        parameters.green = values->rows[1];
        parameters.blue = values->rows[2];
        parameters.alpha = values->rows[3];
        parameters.bias = values->bias;
        parameters.placement = {
            static_cast<float>(originX - surfaceX),
            static_cast<float>(originY - surfaceY),
            static_cast<float>(group.opacity),
            0.0f,
        };
        parameters.clampLimit = values->clampLimit;
        parameters.preservesHue = values->preservesHue ? 1 : 0;
        parameters.hasCoverage = values->hasCoverage ? 1 : 0;
        parameters.clipCount = static_cast<uint32_t>(clips.size());

        openPassIfNeeded(LoadAction::load);
        const SurfaceRef coverage = draw.secondary ? draw.secondary->surface : nullptr;
        const std::array<uint32_t, 4> scissorRect{
            static_cast<uint32_t>(x - surfaceX),
            static_cast<uint32_t>(y - surfaceY),
            static_cast<uint32_t>(width),
            static_cast<uint32_t>(height),
        };
        if (!renderer_.filters_.recordVibrantComposite(
                renderer_.encoder_,
                *open_,
                renderer_.uploads_,
                renderer_.device_->capabilities().minStorageBufferOffsetAlignment,
                target->format(),
                parameters,
                clips,
                coverage,
                renderer_.composites_.transparentView(),
                scissorRect
            )) {
            return false;
        }
        if (FrameMetrics *metrics = groupLayout.frameMetrics.get()) {
            metrics->compositeDrawCalls += 1;
            metrics->compositeInstances += 1;
        }
        return true;
    }

    bool supportsVibrantBatching() const override {
        return renderer_.filters_.hasPipeline(
            FilterPipelines::Kind::vibrantColorMatrix,
            renderer_.intermediateFormat()
        );
    }

    SurfaceRef drawVibrantBatch(
        size_t width,
        size_t height,
        const std::vector<BatchedPointwiseDraw> &draws
    ) override {
        if (width == 0 || height == 0 || draws.empty()) {
            return nullptr;
        }
        endPass();
        const SurfaceRef atlas = renderer_.acquireSurface(width, height);
        if (!atlas) {
            return nullptr;
        }
        FilterContext context = renderer_.filterContext(layout_);
        if (!vulkan::drawVibrantBatch(atlas, draws, context)) {
            renderer_.releaseSurface(atlas);
            return nullptr;
        }
        return atlas;
    }

    bool supportsMaterialBlurBatching() const override {
        const VkFormat format = renderer_.intermediateFormat();
        return isUnorm8Format(format) &&
            renderer_.filters_.hasPipeline(FilterPipelines::Kind::luminanceCurveColorMatrix, format) &&
            renderer_.filters_.hasPipeline(FilterPipelines::Kind::luminanceCurveMap, format);
    }

    std::optional<BatchedMaterialBlurResult> drawMaterialBlurBatch(
        const std::vector<BatchedMaterialBlurItem> &items
    ) override {
        if (items.size() < 2) {
            return std::nullopt;
        }
        const size_t stageCount = items.front().blurSequence.passes.size() > items.front().firstBlurPass
            ? items.front().blurSequence.passes.size() - items.front().firstBlurPass
            : 0;
        if (stageCount == 0) {
            return std::nullopt;
        }
        for (const auto &item : items) {
            if (item.blurSequence.passes.size() <= item.firstBlurPass ||
                item.blurSequence.passes.size() - item.firstBlurPass != stageCount) {
                return std::nullopt;
            }
        }
        const size_t atlasLimit = std::min<size_t>(
            std::max<size_t>(renderer_.device_->capabilities().maxTextureDimension2D, 256),
            2048
        );
        const auto bucketWidth = [atlasLimit](size_t extent) -> size_t {
            if (extent <= 256) {
                return (std::max<size_t>(extent, 1) + 63) & ~size_t{63};
            }
            if (extent <= 512) {
                return std::min<size_t>(512, atlasLimit);
            }
            if (extent <= 1024) {
                return std::min<size_t>(1024, atlasLimit);
            }
            return atlasLimit;
        };
        const auto bucketHeight = [atlasLimit](size_t extent) -> size_t {
            if (extent <= 128) {
                return (std::max<size_t>(extent, 1) + 63) & ~size_t{63};
            }
            return std::min<size_t>((extent + 127) & ~size_t{127}, atlasLimit);
        };

        struct StageLayout {
            std::vector<std::array<uint32_t, 4>> slots;
            size_t allocW = 0;
            size_t allocH = 0;
        };
        const auto packStage = [&](const std::vector<std::array<uint32_t, 2>> &sizes,
                                   uint32_t gutterX,
                                   uint32_t gutterY) -> std::optional<StageLayout> {
            std::vector<size_t> order(sizes.size());
            for (size_t i = 0; i < sizes.size(); ++i) {
                order[i] = i;
            }
            std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
                if (sizes[a][1] != sizes[b][1]) {
                    return sizes[a][1] > sizes[b][1];
                }
                return sizes[a][0] > sizes[b][0];
            });
            StageLayout layout;
            layout.slots.resize(sizes.size());
            constexpr size_t kEdgeBorder = 1;
            size_t cursorX = kEdgeBorder;
            size_t cursorY = kEdgeBorder;
            size_t shelfH = 0;
            size_t maxW = 0;
            size_t maxH = 0;
            for (const size_t i : order) {
                const size_t w = sizes[i][0];
                const size_t h = sizes[i][1];
                if (w == 0 ||
                    h == 0 ||
                    kEdgeBorder + w + kEdgeBorder > atlasLimit ||
                    kEdgeBorder + h + kEdgeBorder > atlasLimit) {
                    return std::nullopt;
                }
                const bool newRow = cursorX > kEdgeBorder && cursorX + gutterX + w + kEdgeBorder > atlasLimit;
                const size_t placeX = newRow ? kEdgeBorder : (cursorX > kEdgeBorder ? cursorX + gutterX : kEdgeBorder);
                const size_t placeY = newRow ? cursorY + shelfH + gutterY : cursorY;
                if (placeX + w + kEdgeBorder > atlasLimit || placeY + h + kEdgeBorder > atlasLimit) {
                    return std::nullopt;
                }
                layout.slots[i] = {
                    static_cast<uint32_t>(placeX),
                    static_cast<uint32_t>(placeY),
                    static_cast<uint32_t>(w),
                    static_cast<uint32_t>(h),
                };
                maxW = std::max(maxW, placeX + w + kEdgeBorder);
                maxH = std::max(maxH, placeY + h + kEdgeBorder);
                cursorX = placeX + w;
                cursorY = placeY;
                shelfH = newRow ? h : std::max(shelfH, h);
            }
            layout.allocW = bucketWidth(maxW);
            layout.allocH = bucketHeight(maxH);
            if (layout.allocW < maxW || layout.allocH < maxH) {
                return std::nullopt;
            }
            return layout;
        };

        std::vector<StageLayout> layouts(stageCount + 1);
        for (size_t s = 0; s <= stageCount; ++s) {
            std::vector<std::array<uint32_t, 2>> sizes;
            sizes.reserve(items.size());
            uint32_t gutterX = 1;
            uint32_t gutterY = 1;
            for (const auto &item : items) {
                if (s == 0) {
                    sizes.push_back({item.curveWidth, item.curveHeight});
                } else {
                    const BlurPass &written = item.blurSequence.passes[item.firstBlurPass + s - 1];
                    const PixelBounds bounds = written.target == BlurPassTarget::destination
                        ? written.destinationBounds
                        : written.levelSurfaceBounds;
                    if (bounds.width <= 0 || bounds.height <= 0) {
                        return std::nullopt;
                    }
                    sizes.push_back({static_cast<uint32_t>(bounds.width), static_cast<uint32_t>(bounds.height)});
                }
                if (s < stageCount) {
                    const BlurPass &reader = item.blurSequence.passes[item.firstBlurPass + s];
                    int32_t maxOffX = 0;
                    int32_t maxOffY = 0;
                    const int pairs = std::min(reader.offsetCount, rendering::kBlurPassOffsetCapacity / 2);
                    for (int t = 0; t < pairs; ++t) {
                        maxOffX = std::max(maxOffX, static_cast<int32_t>(std::ceil(std::fabs(reader.offsets[2 * t]))));
                        maxOffY = std::max(
                            maxOffY,
                            static_cast<int32_t>(std::ceil(std::fabs(reader.offsets[2 * t + 1])))
                        );
                    }
                    int32_t overLeft = 0;
                    int32_t overRight = 0;
                    int32_t overTop = 0;
                    int32_t overBottom = 0;
                    const int32_t readW = static_cast<int32_t>(sizes.back()[0]);
                    const int32_t readH = static_cast<int32_t>(sizes.back()[1]);
                    for (const auto &quad : rendering::blurPassQuads(reader)) {
                        const float minTx = std::min(quad.texcoords[0], quad.texcoords[2]);
                        const float maxTx = std::max(quad.texcoords[0], quad.texcoords[2]);
                        const float minTy = std::min(quad.texcoords[1], quad.texcoords[3]);
                        const float maxTy = std::max(quad.texcoords[1], quad.texcoords[3]);
                        overLeft = std::max(overLeft, static_cast<int32_t>(std::ceil(std::max(0.0f, -minTx))));
                        overRight = std::max(
                            overRight,
                            static_cast<int32_t>(std::ceil(std::max(0.0f, maxTx - static_cast<float>(readW))))
                        );
                        overTop = std::max(overTop, static_cast<int32_t>(std::ceil(std::max(0.0f, -minTy))));
                        overBottom = std::max(
                            overBottom,
                            static_cast<int32_t>(std::ceil(std::max(0.0f, maxTy - static_cast<float>(readH))))
                        );
                    }
                    gutterX = std::max<uint32_t>(gutterX, static_cast<uint32_t>(maxOffX + overLeft + overRight + 2));
                    gutterY = std::max<uint32_t>(gutterY, static_cast<uint32_t>(maxOffY + overTop + overBottom + 2));
                }
            }
            auto packed = packStage(sizes, gutterX, gutterY);
            if (!packed) {
                return std::nullopt;
            }
            layouts[s] = std::move(*packed);
        }

        endPass();
        const VkFormat format = renderer_.intermediateFormat();
        SurfaceRef currentAtlas = renderer_.acquireSurface(
            layouts[0].allocW,
            layouts[0].allocH,
            format,
            TextureUsage::RenderTarget | TextureUsage::ShaderRead
        );
        if (!currentAtlas) {
            return std::nullopt;
        }
        std::vector<BatchedPointwiseDraw> curveDraws;
        curveDraws.reserve(items.size());
        for (size_t i = 0; i < items.size(); ++i) {
            BatchedPointwiseDraw placed;
            placed.draw = items[i].curveDraw;
            const auto &slot = layouts[0].slots[i];
            placed.draw.inputRegion.frameMinPx[0] += static_cast<float>(slot[0]);
            placed.draw.inputRegion.frameMaxPx[0] += static_cast<float>(slot[0]);
            placed.draw.inputRegion.frameMinPx[1] += static_cast<float>(slot[1]);
            placed.draw.inputRegion.frameMaxPx[1] += static_cast<float>(slot[1]);
            placed.viewport = slot;
            curveDraws.push_back(std::move(placed));
        }
        FilterContext filterCtx = renderer_.filterContext(layout_);
        if (!vulkan::drawLuminanceCurveColorMatrixBatch(currentAtlas, curveDraws, filterCtx)) {
            renderer_.releaseSurface(currentAtlas);
            return std::nullopt;
        }

        BlurContext blurCtx = renderer_.blurContext();
        for (size_t stage = 0; stage < stageCount; ++stage) {
            const SurfaceRef nextAtlas = renderer_.acquireSurface(
                layouts[stage + 1].allocW,
                layouts[stage + 1].allocH,
                format,
                TextureUsage::RenderTarget | TextureUsage::ShaderRead
            );
            if (!nextAtlas) {
                renderer_.releaseSurface(currentAtlas);
                return std::nullopt;
            }
            std::vector<BatchedBlurStageItem> stageItems;
            stageItems.reserve(items.size());
            for (size_t i = 0; i < items.size(); ++i) {
                const auto &readSlot = layouts[stage].slots[i];
                const auto &writeSlot = layouts[stage + 1].slots[i];
                stageItems.push_back({
                    &items[i].blurSequence.passes[items[i].firstBlurPass + stage],
                    {readSlot[0], readSlot[1]},
                    writeSlot,
                });
            }
            std::string failure;
            if (!vulkan::encodeBlurBatchStage(
                    renderer_.blurs_,
                    blurCtx,
                    currentAtlas,
                    nextAtlas,
                    stageItems,
                    failure
                )) {
                renderer_.releaseSurface(currentAtlas);
                renderer_.releaseSurface(nextAtlas);
                return std::nullopt;
            }
            renderer_.releaseSurface(currentAtlas);
            currentAtlas = nextAtlas;
        }
        return BatchedMaterialBlurResult{std::move(currentAtlas), std::move(layouts.back().slots)};
    }

    std::unique_ptr<ProjectionBackend> projection() override;

    bool supportsImageBlocks() override {
        return false;
    }

    SurfaceRef acquireCaptureSurface(size_t width, size_t height, BackdropCopyForm) override {
        return renderer_.acquireSurface(width, height);
    }

    bool encodeBackdropCopy(const BackdropCopy &copy) override {
        endPass();
        if (!renderer_.backdropCopies_.record(
                renderer_.encoder_,
                renderer_.descriptors_,
                renderer_.uploads_,
                renderer_.device_->capabilities().minStorageBufferOffsetAlignment,
                copy
            )) {
            IPR_REPORT_ERROR(kCategory, "a backdrop capture could not be copied");
            return false;
        }
        return true;
    }

    void encodeBackdropLumaMeasurement(
        const SurfaceRef &surface,
        const PixelBounds &region,
        std::function<void(float)> completion
    ) override {
        endPass();
        renderer_.backdropLuma_.record(
            renderer_.encoder_,
            renderer_.descriptors_,
            renderer_.uploads_,
            renderer_.scratch_,
            renderer_.device_->capabilities().minStorageBufferOffsetAlignment,
            surface,
            region,
            std::move(completion),
            renderer_.frameLumaMeasurements_
        );
    }

    std::optional<BackdropChain> prepareGlassChain(
        const SurfaceRef &output,
        const PixelBounds &rect,
        const VariableBlurChain &chain
    ) override {
        const Image *outputImage = image(output);
        if (!outputImage || rect.width <= 0 || rect.height <= 0) {
            return std::nullopt;
        }
        const float width = static_cast<float>(rect.width);
        const float height = static_cast<float>(rect.height);
        const float imageWidth = static_cast<float>(outputImage->width());
        const float imageHeight = static_cast<float>(outputImage->height());
        VariableBlurChainSource source;
        source.input = output;
        source.region.frameMin = {0, 0};
        source.region.frameMax = {width, height};
        source.region.atlasRect = source.region.sampleRect = {
            0,
            0,
            width / imageWidth,
            height / imageHeight,
        };
        source.mirrored = true;
        source.clampMin = {0, 0};
        source.clampMax = {width - 1, height - 1};
        BlurContext context = renderer_.blurContext();
        std::string failure;
        auto result = renderer_.variableBlurs_.buildChain(
            context,
            source,
            chain,
            renderer_.intermediateFormat(),
            failure
        );
        if (!result) {
            renderer_.reportEffectFailure("a glass chain", failure);
        }
        return result;
    }

    void retainForPersistentUse(const SurfaceRef &surface) override {
        if (renderer_.pool_.removeTextureForPersistentUse(sharedImage(surface))) {
            renderer_.surfaces_.setLifetime(image(surface), SurfaceLifetime::persistent);
        }
    }

    void returnFromPersistentUse(const SurfaceRef &surface) override {
        if (surface && renderer_.pool_.returnTextureFromPersistentUse(sharedImage(surface))) {
            renderer_.surfaces_.setLifetime(image(surface), SurfaceLifetime::frame);
        }
    }

    void traceAccumulatedCapture(
        const DeferredGroup &,
        const CaptureTarget &,
        size_t,
        size_t,
        const SurfaceRef &,
        const PixelEdges &
    ) override {}

    bool tracesGroups() const override {
        return false;
    }

    void traceGroup(const DeferredGroup &, bool, uint64_t, uint64_t, bool) override {}

private:
    bool targetSupportsProgrammableBlend() const {
        if (!renderer_.device_->capabilities().supportsRasterizationOrderColorAttachmentAccess) {
            return false;
        }
        const Image *target = image(target_);
        if (!target || (target->usage() & VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT) == 0) {
            return false;
        }
        switch (target->format()) {
            case VK_FORMAT_R8G8B8A8_UNORM:
            case VK_FORMAT_B8G8R8A8_UNORM:
            case VK_FORMAT_R16G16B16A16_UNORM:
            case VK_FORMAT_R16G16B16A16_SFLOAT:
                return true;
            default:
                return false;
        }
    }

    CornerMaskDraw placeCornerMaskDraw(const CornerMaskDraw &draw, const Image &target) const {
        CornerMaskDraw placed = draw;
        if (layout_.groupSurface && target_ &&
            layout_.groupSurface->backendObject() == target_->backendObject()) {
            const float width = static_cast<float>(target.width());
            const float height = static_cast<float>(target.height());
            const float originX = static_cast<float>(layout_.groupSurfaceOrigin[0]);
            const float originY = static_cast<float>(layout_.groupSurfaceOrigin[1]);
            placed.projection = {
                2.0f / width,
                -2.0f / height,
                -1.0f - 2.0f * originX / width,
                1.0f + 2.0f * originY / height,
            };
        }
        return placed;
    }

    void openPassIfNeeded(LoadAction load) {
        if (!open_) {
            open_ = renderer_.encoder_.beginDraw({target_, load, StoreAction::store, {0, 0, 0, 0}});
            if (FrameMetrics *metrics = layout_.frameMetrics.get()) {
                ++metrics->compositePasses;
            }
        }
    }

    LayerRenderer &renderer_;
    SurfaceRef target_;
    RenderContext layout_;
    std::optional<size_t> open_;
};

// MARK: - Offscreen rasters

class OffscreenExecution final : public RasterExecution {
public:
    OffscreenExecution(
        LayerRenderer &renderer,
        RenderContext layout,
        const BackdropChain *chain = nullptr,
        SurfaceRef chainSource = nullptr
    )
        : renderer_(renderer),
          layout_(std::move(layout)),
          chain_(chain),
          chainSource_(std::move(chainSource)) {}

    const RenderContext &context() const override {
        return layout_;
    }

    std::optional<FilterOutput> applyFilter(
        const std::shared_ptr<Filter> &filter,
        const FilterInputs &inputs
    ) override {
        return renderer_.applyFilter(filter, inputs, layout_);
    }

    std::optional<FilterOutput> drawColorMatrix(
        const FilterChainNode &node,
        const RenderContent &input,
        bool
    ) override {
        FilterContext context = renderer_.filterContext(layout_);
        return drawColorMatrixNode(node, input, context);
    }

    void releaseSurface(const SurfaceRef &surface) override {
        renderer_.releaseSurface(surface);
    }

    bool isPlaceholderSurface(const SurfaceRef &surface) const override {
        if (!surface) {
            return false;
        }
        if (surface == renderer_.errorSurface_) {
            return true;
        }
        for (const auto &[format, entry] : renderer_.transparentSurfaces_) {
            if (surface == entry.second) {
                return true;
            }
        }
        return false;
    }

    bool supportsProgrammableBlending() const override {
        return false;
    }

    SurfaceRef acquireRasterSurface() override {
        return renderer_.acquireSurface(
            static_cast<size_t>(layout_.drawablePixelSize.width),
            static_cast<size_t>(layout_.drawablePixelSize.height)
        );
    }

    void drawList(
        const ContentList &contents,
        const SurfaceRef &target,
        const CaptureTarget *capture
    ) override {
        DrawListRequest request;
        request.contents = &contents;
        request.target = target;
        request.capture = capture;
        renderer_.drawContents(request, layout_);
    }

    SurfaceRef copyOutput(const OutputCopy &copy) override {
        const RenderContent &result = *copy.result;
        const Image *source = image(result.surface);
        if (!source) {
            return nullptr;
        }
        const auto region = rendering::renderContentRegion(result, layout_.renderScale);
        size_t x = static_cast<size_t>(region.atlasRectPx[0]);
        size_t y = static_cast<size_t>(region.atlasRectPx[1]);
        size_t width = static_cast<size_t>(region.sourcePixelWidth);
        size_t height = static_cast<size_t>(region.sourcePixelHeight);
        if (const auto &layerPixels = copy.layerPixels) {
            x = static_cast<size_t>(layerPixels->origin.x);
            y = static_cast<size_t>(layerPixels->origin.y);
            width = static_cast<size_t>(layerPixels->size.width);
            height = static_cast<size_t>(layerPixels->size.height);
        }
        if (width == 0 || height == 0) {
            return nullptr;
        }
        const bool pooledColor = result.encoding.kind == RenderContentKind::Color;
        SurfaceRef target = copy.previous;
        Image *previous = image(target);
        if (pooledColor) {
            const size_t bucketW = pooledTextureDimension(width);
            const size_t bucketH = pooledTextureDimension(height);
            const bool fitsPrevious = previous &&
                previous->format() == source->format() &&
                previous->width() >= width &&
                previous->height() >= height &&
                static_cast<uint64_t>(previous->width()) * previous->height() * 4 <=
                    static_cast<uint64_t>(bucketW) * bucketH * 9;
            if (fitsPrevious) {
                const auto &prevDesc = target->description();
                if (prevDesc.requestedWidth != width || prevDesc.requestedHeight != height) {
                    target = renderer_.surfaces_.checkOut(sharedImage(target), width, height);
                    if (!target) {
                        return nullptr;
                    }
                    renderer_.surfaces_.setLifetime(previous, SurfaceLifetime::persistent);
                }
            } else {
                auto acquired = renderer_.pool_.acquireTexture(
                    width,
                    height,
                    source->format(),
                    TextureUsage::ShaderRead | TextureUsage::RenderTarget
                );
                if (!acquired) {
                    return nullptr;
                }
                renderer_.pool_.removeTextureForPersistentUse(acquired);
                target = renderer_.surfaces_.checkOut(acquired, width, height);
                if (!target) {
                    renderer_.pool_.returnTextureFromPersistentUse(acquired);
                    return nullptr;
                }
                renderer_.surfaces_.setLifetime(acquired.get(), SurfaceLifetime::persistent);
                if (copy.previous &&
                    previous &&
                    pooledTextureDimension(previous->width()) == previous->width() &&
                    pooledTextureDimension(previous->height()) == previous->height()) {
                    renderer_.retiredPersistentSurfaces_.push_back(copy.previous);
                }
            }
        } else if (!previous || previous->width() != width || previous->height() != height ||
                   previous->format() != source->format()) {
            const VkImageUsageFlags usage = imageUsageFlags(
                TextureUsage::ShaderRead | TextureUsage::RenderTarget,
                source->format(),
                renderer_.device_->capabilities()
            );
            Image::Descriptor descriptor;
            descriptor.width = static_cast<uint32_t>(width);
            descriptor.height = static_cast<uint32_t>(height);
            descriptor.format = source->format();
            descriptor.usage = usage;
            auto created = Image::create(*renderer_.device_, descriptor);
            if (!created) {
                return nullptr;
            }
            if (renderer_.activeMetrics_) {
                ++renderer_.activeMetrics_->textureAllocations;
            }
            target = renderer_.surfaces_.surface(created);
        }
        const AttributionScope attribution(
            &renderer_.encoder_.frameRecorder(),
            RenderPassReason::outputConsumer,
            copy.layer
        );
        renderer_.encoder_.appendBlit({
            BlitStep::copy(
                result.surface,
                static_cast<uint32_t>(x),
                static_cast<uint32_t>(y),
                static_cast<uint32_t>(width),
                static_cast<uint32_t>(height),
                target,
                0,
                0
            ),
        });
        return target;
    }

    SurfaceRef acquireFieldSurface(size_t width, size_t height) override {
        const VkFormat format = imageFormat(PixelFormat::RGBA16Float, renderer_.device_->capabilities());
        return renderer_.acquireSurface(
            width,
            height,
            format,
            TextureUsage::RenderTarget | TextureUsage::ShaderRead
        );
    }

    SurfaceRef allocateRetainedFieldSurface(const PixelBounds &allocation) override {
        if (allocation.width <= 0 || allocation.height <= 0) {
            return nullptr;
        }
        const VkFormat format = imageFormat(PixelFormat::RGBA16Float, renderer_.device_->capabilities());
        if (format == VK_FORMAT_UNDEFINED) {
            return nullptr;
        }
        const size_t width = static_cast<size_t>(allocation.width);
        const size_t height = static_cast<size_t>(allocation.height);
        auto acquired = renderer_.pool_.acquireTexture(
            width,
            height,
            format,
            TextureUsage::RenderTarget | TextureUsage::ShaderRead,
            {.exactSize = true, .exactDimensions = true}
        );
        if (!acquired) {
            return nullptr;
        }
        renderer_.pool_.removeTextureForPersistentUse(acquired);
        SurfaceRef surface = renderer_.surfaces_.checkOut(acquired, width, height);
        if (!surface) {
            renderer_.pool_.returnTextureFromPersistentUse(acquired);
            return nullptr;
        }
        renderer_.surfaces_.setLifetime(acquired.get(), SurfaceLifetime::persistent);
        return surface;
    }

    bool drawSDFField(const SDFFieldDraw &draw, const SurfaceRef &target) override {
        const AttributionScope attribution(
            &renderer_.encoder_.frameRecorder(),
            RenderPassReason::field,
            draw.layer
        );
        BlurContext context = renderer_.blurContext();
        std::string failure;
        if (!renderer_.sdfFields_.drawField(context, draw, target, failure)) {
            renderer_.reportEffectFailure("an SDF field", failure);
            return false;
        }
        if (renderer_.activeMetrics_) {
            renderer_.activeMetrics_->sdfFieldSurfaces += 1;
            renderer_.activeMetrics_->sdfFieldPixels +=
                static_cast<uint64_t>(draw.pixelWidth) * draw.pixelHeight;
            renderer_.activeMetrics_->sdfElementDraws += draw.elements.size();
        }
        return true;
    }

    DestinationPrecision destinationPrecision() const override {
        return vulkan::destinationPrecision(renderer_.destinationFormat_);
    }

    SurfaceRef prepareBlurSource(const RenderContent &input, const PixelBounds &bounds) override {
        BlurContext context = renderer_.blurContext();
        return vulkan::prepareBlurSource(
            renderer_.blurs_,
            context,
            input,
            bounds,
            layout_.renderScale,
            layout_.targetPixelGridAnchor(),
            renderer_.intermediateFormat()
        );
    }

    BlurCapabilities blurCapabilities() const override {
        return {};
    }

    SurfaceRef drawVariableBlur(const VariableBlurDraw &draw) override {
        BlurContext context = renderer_.blurContext();
        std::string failure;
        SurfaceRef output = renderer_.variableBlurs_.draw(
            context,
            draw,
            static_cast<size_t>(layout_.drawablePixelSize.width),
            static_cast<size_t>(layout_.drawablePixelSize.height),
            layout_.renderScale,
            failure
        );
        if (!output && !failure.empty()) {
            renderer_.reportEffectFailure("a variable blur", failure);
        }
        return output;
    }

    bool supportsLuminanceCurveColorMatrix() const override {
        return isUnorm8Format(renderer_.intermediateFormat());
    }

    SurfaceRef drawPointwiseFilter(const PointwiseFilterDraw &draw) override {
        FilterContext context = renderer_.filterContext(layout_);
        return vulkan::drawPointwiseFilter(draw, context);
    }

    SurfaceRef colorMapSurface(const std::shared_ptr<const ImageSource> &source) override {
        return renderer_.frameBuilder_.colorMapSurface(
            source,
            [&](uint32_t width, uint32_t height, std::span<const uint8_t> pixels) -> SurfaceRef {
                const VkImageUsageFlags usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
                VkFormat format = VK_FORMAT_B8G8R8A8_UNORM;
                bool swapsBGRA = false;
                if (!renderer_.device_->capabilities().supportsFormat(format, usage)) {
                    format = VK_FORMAT_R8G8B8A8_UNORM;
                    swapsBGRA = true;
                    if (!renderer_.device_->capabilities().supportsFormat(format, usage)) {
                        return nullptr;
                    }
                }
                Image::Descriptor descriptor;
                descriptor.width = width;
                descriptor.height = height;
                descriptor.format = format;
                descriptor.usage = usage;
                auto created = Image::create(*renderer_.device_, descriptor);
                if (!created) {
                    return nullptr;
                }
                if (renderer_.activeMetrics_) {
                    ++renderer_.activeMetrics_->textureAllocations;
                }
                SurfaceRef surface = renderer_.surfaces_.surface(created);
                const void *uploadBytes = pixels.data();
                std::vector<uint8_t> converted;
                if (swapsBGRA) {
                    converted.assign(pixels.begin(), pixels.end());
                    swapBGRA8AndRGBA8(converted);
                    uploadBytes = converted.data();
                }
                auto staged = renderer_.staging_.stage(
                    uploadBytes,
                    width,
                    height,
                    4,
                    surface,
                    0,
                    0,
                    0
                );
                if (!staged) {
                    return nullptr;
                }
                const AttributionScope attribution(
                    &renderer_.encoder_.frameRecorder(),
                    RenderPassReason::filter,
                    nullptr
                );
                StagingUploads::recordCopies(renderer_.encoder_, {std::move(*staged)});
                return surface;
            }
        );
    }

    const BackdropChain *backdropChainFor(const SurfaceRef &surface) const override {
        if (!chain_ || !surface || !chainSource_) {
            return nullptr;
        }
        return surface->backendObject() == chainSource_->backendObject() ? chain_ : nullptr;
    }

    SurfaceRef drawGlassBackground(const GlassBackgroundFilterDraw &draw) override {
        BlurContext context = renderer_.blurContext();
        std::string failure;
        SurfaceRef output = renderer_.glass_.drawBackground(
            context,
            renderer_.variableBlurs_,
            draw,
            static_cast<size_t>(layout_.drawablePixelSize.width),
            static_cast<size_t>(layout_.drawablePixelSize.height),
            renderer_.intermediateFormat(),
            failure
        );
        if (!output) {
            renderer_.reportEffectFailure("a glass background", failure);
        }
        return output;
    }

    SurfaceRef drawGlassForeground(const GlassForegroundFilterDraw &draw) override {
        BlurContext context = renderer_.blurContext();
        std::string failure;
        SurfaceRef output = renderer_.glass_.drawForeground(
            context,
            draw,
            static_cast<size_t>(layout_.drawablePixelSize.width),
            static_cast<size_t>(layout_.drawablePixelSize.height),
            renderer_.intermediateFormat(),
            failure
        );
        if (!output) {
            renderer_.reportEffectFailure("a glass foreground", failure);
        }
        return output;
    }

    SurfaceRef drawBlur(const BlurDraw &blur) override {
        BlurContext context = renderer_.blurContext();
        std::string failure;
        SurfaceRef output = vulkan::drawBlur(renderer_.blurs_, context, blur, failure);
        if (!output) {
            renderer_.reportEffectFailure("a blur", failure);
        }
        return output;
    }

    SurfaceRef drawSDFEffect(
        const SDFEffectDraws &draws,
        const RenderContent &field,
        const std::array<uint32_t, 4> &scissor,
        const RenderContext &effectContext
    ) override {
        const AttributionScope attribution(
            &renderer_.encoder_.frameRecorder(),
            RenderPassReason::field,
            draws.layer
        );
        BlurContext context = renderer_.blurContext();
        std::string failure;
        SurfaceRef output = renderer_.sdfFields_.drawEffect(
            context,
            draws,
            field,
            scissor,
            static_cast<size_t>(effectContext.drawablePixelSize.width),
            static_cast<size_t>(effectContext.drawablePixelSize.height),
            renderer_.composites_.transparentView(),
            failure
        );
        if (!output) {
            renderer_.reportEffectFailure("an SDF effect", failure);
        } else if (renderer_.activeMetrics_) {
            renderer_.activeMetrics_->sdfEffectDraws += draws.operations.size();
        }
        return output;
    }

private:
    LayerRenderer &renderer_;
    RenderContext layout_;
    const BackdropChain *chain_ = nullptr;
    SurfaceRef chainSource_;
};

std::unique_ptr<RasterExecution> DrawListExecution::groupExecution(
    const RenderContext &layout,
    const BackdropChain *chain,
    const SurfaceRef &chainSource
) {
    return std::make_unique<OffscreenExecution>(renderer_, layout, chain, chainSource);
}

// MARK: - Projection

class ProjectionExecution final : public ProjectionBackend {
public:
    explicit ProjectionExecution(LayerRenderer &renderer)
        : renderer_(renderer) {}

    SurfaceRef acquireSurface(size_t width, size_t height, const RenderContext &) override {
        return renderer_.acquireSurface(width, height);
    }

    SurfaceRef acquireMipmappedSurface(
        size_t width,
        size_t height,
        const SurfaceRef &source,
        const RenderContext &
    ) override {
        const Image *object = image(source);
        if (!object) {
            return nullptr;
        }
        if (renderer_.activeMetrics_) {
            const RenderPassReason reason = renderer_.encoder_.frameRecorder().attribution().reason;
            ++renderer_.activeMetrics_->reasons[static_cast<size_t>(reason)].surfaces;
        }
        return renderer_.surfaces_.checkOut(
            renderer_.pool_.acquireTexture(
                width,
                height,
                object->format(),
                TextureUsage::ShaderRead | TextureUsage::RenderTarget,
                {.mipmapped = true}
            ),
            width,
            height
        );
    }

    void encodeMipmapChain(
        std::vector<BlitStep> steps,
        size_t,
        size_t,
        const SurfaceRef &,
        const RenderContext &
    ) override {
        renderer_.encoder_.appendBlit(std::move(steps));
    }

    void releaseSurface(const SurfaceRef &surface, const RenderContext &) override {
        renderer_.releaseSurface(surface);
    }

    bool canDrawProjection(const RenderContext &) override {
        return renderer_.projections_.pipeline(renderer_.intermediateFormat()) != VK_NULL_HANDLE;
    }

    void drawProjection(
        const SurfaceRef &target,
        const ProjectionDraw &draw,
        const RenderContext &
    ) override {
        if (!renderer_.projections_.record(
                renderer_.encoder_,
                renderer_.descriptors_,
                renderer_.uploads_,
                renderer_.device_->capabilities().minStorageBufferOffsetAlignment,
                renderer_.composites_,
                target,
                draw
            )) {
            IPR_REPORT_ERROR(kCategory, "a projection could not be drawn");
        } else if (renderer_.activeMetrics_) {
            renderer_.activeMetrics_->projectionPasses += 1;
            renderer_.activeMetrics_->projectionPixels += draw.pixels;
        }
    }

    bool canDrawMesh(const RenderContext &) override {
        return renderer_.meshes_.pipeline(renderer_.intermediateFormat()) != VK_NULL_HANDLE;
    }

    void drawMesh(const SurfaceRef &target, const MeshDraw &draw, const RenderContext &) override {
        if (!renderer_.meshes_.record(
                renderer_.encoder_,
                renderer_.descriptors_,
                renderer_.uploads_,
                renderer_.device_->capabilities().minStorageBufferOffsetAlignment,
                renderer_.composites_,
                target,
                draw
            )) {
            IPR_REPORT_ERROR(kCategory, "a mesh could not be drawn");
        } else if (renderer_.activeMetrics_) {
            renderer_.activeMetrics_->projectionPasses += 1;
            renderer_.activeMetrics_->projectionPixels += draw.pixels;
        }
    }

    void drawList(
        const ContentList &contents,
        const SurfaceRef &target,
        const CaptureTarget *capture,
        const RenderContext &context
    ) override {
        DrawListRequest request;
        request.contents = &contents;
        request.target = target;
        request.capture = capture;
        renderer_.drawContents(request, context);
    }

    std::unique_ptr<DrawListBackend> groupLists(const RenderContext &context) override {
        return std::make_unique<DrawListExecution>(renderer_, nullptr, context);
    }

    std::shared_ptr<RenderContent> materializeSolidFill(
        const std::shared_ptr<RenderContent> &content,
        const RenderContext &
    ) override {
        if (!content || !content->solidColor) {
            return content;
        }
        const auto size = static_cast<size_t>(uniformFillRasterSize);
        const SurfaceRef surface = renderer_.acquireSurface(size, size);
        if (!surface) {
            return renderStateEntry(content->layer.lock(), RenderState::Failed, colorEncoding());
        }
        const auto &color = *content->solidColor;
        const auto layer = content->layer.lock();
        const AttributionScope attribution(
            &renderer_.encoder_.frameRecorder(),
            RenderPassReason::content,
            layer.get()
        );
        renderer_.encoder_.endDraw(
            renderer_.encoder_.beginDraw({
                surface,
                LoadAction::clear,
                StoreAction::store,
                {color[0], color[1], color[2], color[3]},
            })
        );
        auto result = std::make_shared<RenderContent>(*content);
        result->solidColor.reset();
        result->surface = surface;
        result->pooled = true;
        result->mipmapped = false;
        result->atlasRect = result->sampleRect = Rect(0, 0, 1, 1);
        return result;
    }

    SurfaceRef errorSurface() override {
        return renderer_.errorSurface();
    }

    FrameMetrics *frameMetrics() override {
        return renderer_.activeMetrics_;
    }

    void traceCaptureMap(
        const DeferredGroup &,
        const CaptureTarget &,
        size_t,
        const Rect &,
        const std::shared_ptr<RenderContent> &,
        double
    ) override {}

private:
    LayerRenderer &renderer_;
};

std::unique_ptr<ProjectionBackend> DrawListExecution::projection() {
    return std::make_unique<ProjectionExecution>(renderer_);
}

// MARK: - Contents

class ContentExecution final : public ContentBackend {
public:
    explicit ContentExecution(LayerRenderer &renderer)
        : renderer_(renderer) {}

    ContentHandle contentForLayer(const std::shared_ptr<Layer> &layer) override {
        return renderer_.rasterizerForLayer(layer);
    }

    Size preparedSize(const ContentHandle &content, double scale) override {
        return rasterizer(content).preparedSize(scale);
    }

    Size preparedRasterSize(const ContentHandle &content, double scale) override {
        return rasterizer(content).preparedRasterSize(scale);
    }

    std::optional<Color> prepareSolidFill(const ContentHandle &content) override {
        return rasterizer(content).prepareSolidFill();
    }

    bool isImageContent(const ContentHandle &content) override {
        return rasterizer(content).isImageContent();
    }

    bool requiresHighPrecisionTexture(const ContentHandle &content) override {
        return rasterizer(content).requiresHighPrecisionTexture();
    }

    bool rendersRegions(const ContentHandle &content) override {
        return rasterizer(content).rendersRegions();
    }

    RenderState preparationState(const ContentHandle &content) override {
        return rasterizer(content).preparationState();
    }

    bool rendersOpaque(const ContentHandle &content) override {
        return rasterizer(content).rendersOpaque();
    }

    SurfaceRef standaloneSurface(
        const ContentHandle &content,
        Size targetPixelSize,
        const RenderContext &
    ) override {
        ContentContext context = renderer_.contentContext();
        return rasterizer(content).standaloneSurface(targetPixelSize, context);
    }

    SurfaceRef allocateContentSurface(AtlasKind kind, size_t width, size_t height) override {
        const DeviceCapabilities &capabilities = renderer_.device_->capabilities();
        PixelFormat desired = PixelFormat::BGRA8Unorm;
        if (kind == AtlasKind::ColorHigh) {
            desired = imageFormat(PixelFormat::RGBA16Unorm, capabilities) != VK_FORMAT_UNDEFINED
                ? PixelFormat::RGBA16Unorm
                : PixelFormat::RGBA16Float;
        } else if (kind == AtlasKind::ColorFloat16) {
            desired = PixelFormat::RGBA16Float;
        }
        const VkFormat native = (desired == PixelFormat::BGRA8Unorm)
            ? cpuBGRAImageFormat(capabilities)
            : imageFormat(desired, capabilities);
        if (native == VK_FORMAT_UNDEFINED) {
            return nullptr;
        }
        const VkImageUsageFlags usage = creationUsage(native, TextureUsage::ShaderRead, capabilities);
        if (usage == 0) {
            return nullptr;
        }
        Image::Descriptor descriptor;
        descriptor.width = static_cast<uint32_t>(width);
        descriptor.height = static_cast<uint32_t>(height);
        descriptor.format = native;
        descriptor.usage = usage;
        auto created = Image::create(*renderer_.device_, descriptor);
        if (!created) {
            return nullptr;
        }
        if (renderer_.activeMetrics_) {
            ++renderer_.activeMetrics_->textureAllocations;
        }
        return renderer_.surfaces_.surface(created);
    }

    bool overwritesFullAtlasSlot(const ContentHandle &content) const override {
        return content && rasterizer(content).overwritesFullAtlasSlot();
    }

    void clearRects(const SurfaceRef &surface, const std::vector<Rect> &rects) override {
        const Image *target = image(surface);
        if (!target || rects.empty()) {
            return;
        }
        const SurfaceRef tile = renderer_.zeroTile(target->format());
        if (!tile) {
            return;
        }
        const uint32_t tileSize = image(tile)->width();
        std::vector<BlitStep> steps;
        for (const Rect &rect : rects) {
            const uint32_t minX = static_cast<uint32_t>(
                std::clamp(std::floor(rect.origin.x), 0.0, double(target->width()))
            );
            const uint32_t minY = static_cast<uint32_t>(
                std::clamp(std::floor(rect.origin.y), 0.0, double(target->height()))
            );
            const uint32_t maxX = static_cast<uint32_t>(
                std::clamp(std::ceil(rect.origin.x + rect.size.width), 0.0, double(target->width()))
            );
            const uint32_t maxY = static_cast<uint32_t>(
                std::clamp(std::ceil(rect.origin.y + rect.size.height), 0.0, double(target->height()))
            );
            for (uint32_t y = minY; y < maxY; y += tileSize) {
                for (uint32_t x = minX; x < maxX; x += tileSize) {
                    steps.push_back(BlitStep::copy(
                        tile,
                        0,
                        0,
                        std::min(tileSize, maxX - x),
                        std::min(tileSize, maxY - y),
                        surface,
                        x,
                        y
                    ));
                }
            }
        }
        if (!steps.empty()) {
            renderer_.encoder_.appendBlit(std::move(steps));
        }
    }

    void copyContentSurface(const SurfaceRef &from, const SurfaceRef &to) override {
        const Image *source = image(from);
        const Image *destination = image(to);
        if (!source || !destination) {
            return;
        }
        const uint32_t width = std::min(source->width(), destination->width());
        const uint32_t height = std::min(source->height(), destination->height());
        renderer_.encoder_.appendBlit({BlitStep::copy(from, 0, 0, width, height, to, 0, 0)});
    }

    bool moveWindowPixels(
        const SurfaceRef &from,
        const SurfaceRef &to,
        const Rect &fromWindow,
        const Rect &toWindow,
        const Rect &kept
    ) override {
        const uint32_t width = static_cast<uint32_t>(kept.size.width);
        const uint32_t height = static_cast<uint32_t>(kept.size.height);
        const uint32_t sourceX = static_cast<uint32_t>(kept.origin.x - fromWindow.origin.x);
        const uint32_t sourceY = static_cast<uint32_t>(kept.origin.y - fromWindow.origin.y);
        const uint32_t destinationX = static_cast<uint32_t>(kept.origin.x - toWindow.origin.x);
        const uint32_t destinationY = static_cast<uint32_t>(kept.origin.y - toWindow.origin.y);
        if (width == 0 || height == 0) {
            return true;
        }
        if (from != to) {
            renderer_.encoder_.appendBlit({
                BlitStep::copy(from, sourceX, sourceY, width, height, to, destinationX, destinationY),
            });
            return true;
        }
        const Image *object = image(to);
        const SurfaceRef staging = object
            ? renderer_.acquireSurface(width, height, object->format(), TextureUsage::ShaderRead)
            : nullptr;
        if (!staging) {
            return false;
        }
        renderer_.encoder_.appendBlit({
            BlitStep::copy(from, sourceX, sourceY, width, height, staging, 0, 0),
            BlitStep::copy(staging, 0, 0, width, height, to, destinationX, destinationY),
        });
        renderer_.releaseSurface(staging);
        return true;
    }

    void beginAtlasUpdate() override {
        attribution_.emplace(
            &renderer_.encoder_.frameRecorder(),
            RenderPassReason::atlasUpdate,
            nullptr
        );
    }

    void endAtlasUpdate() override {
        std::vector<StagingUploads::StagedCopy> copies;
        std::vector<uint8_t> pixels;
        for (Rasterization &item : pending_) {
            FrameRecorder &recorder = renderer_.encoder_.frameRecorder();
            const size_t group = recorder.beginGroup(
                OperationGroupKind::contentRasterization,
                &rasterizer(item.content).model()
            );
            const bool rasterized = stage(item, pixels, copies);
            if (group != FrameRecorder::kNoGroup) {
                if (rasterized) {
                    recorder.group(group).output = item.target;
                }
                recorder.endGroup(group);
            }
            item.completion(rasterized);
        }
        pending_.clear();
        if (!copies.empty()) {
            StagingUploads::recordCopies(renderer_.encoder_, std::move(copies));
        }
        attribution_.reset();
    }

    void rasterize(
        const ContentHandle &content,
        const SurfaceRef &target,
        const Rect &targetRect,
        const std::optional<Rect> &region,
        std::function<void(bool)> completion
    ) override {
        pending_.push_back({content, target, targetRect, region, std::move(completion)});
    }

    SurfaceRef acquireContentSurface(size_t width, size_t height, PixelFormat format) override {
        const VkFormat native = imageFormat(format, renderer_.device_->capabilities());
        if (native == VK_FORMAT_UNDEFINED) {
            return nullptr;
        }
        return renderer_.acquireSurface(
            width,
            height,
            native,
            TextureUsage::RenderTarget | TextureUsage::ShaderRead
        );
    }

    bool drawEncodedContent(const ContentHandle &content, const EncodedContentDraw &draw) override {
        auto *encoded = dynamic_cast<EncodedContent *>(&rasterizer(content));
        if (!encoded) {
            return false;
        }
        const uint32_t alignment = std::max(
            renderer_.device_->capabilities().minUniformBufferOffsetAlignment,
            renderer_.device_->capabilities().minStorageBufferOffsetAlignment
        );
        return encoded->encode(
            draw,
            renderer_.encoder_,
            renderer_.descriptors_,
            renderer_.uploads_,
            alignment,
            renderer_.device_->device()
        );
    }

    void retireSurface(const SurfaceRef &) override {}

    void traceAtlasRefresh(
        const ContentHandle &,
        const AtlasSlot &,
        const AtlasSlotRequest &,
        bool,
        bool
    ) override {}

private:
    struct Rasterization {
        ContentHandle content;
        SurfaceRef target;
        Rect rect;
        std::optional<Rect> region;
        std::function<void(bool)> completion;
    };

    bool stage(
        const Rasterization &item,
        std::vector<uint8_t> &pixels,
        std::vector<StagingUploads::StagedCopy> &copies
    ) {
        const Image *target = image(item.target);
        const uint32_t width = static_cast<uint32_t>(item.rect.size.width);
        const uint32_t height = static_cast<uint32_t>(item.rect.size.height);
        const uint32_t x = static_cast<uint32_t>(item.rect.origin.x);
        const uint32_t y = static_cast<uint32_t>(item.rect.origin.y);
        if (!target || width == 0 || height == 0) {
            return false;
        }
        ContentRasterizer &content = rasterizer(item.content);
        PathFieldInput path;
        if (content.preparePathField(renderer_.renderScale() > 0 ? renderer_.renderScale() : 1.0, path)) {
            PathFieldParameters parameters;
            parameters.width = width;
            parameters.height = height;
            if (item.region) {
                if (item.region->size.width != width || item.region->size.height != height) {
                    return false;
                }
                parameters.origin = {
                    static_cast<float>(item.region->origin.x),
                    static_cast<float>(item.region->origin.y),
                };
            }
            parameters.fillColor = path.fillColor;
            parameters.strokeColor = path.strokeColor;
            return renderer_.pathFields_.record(
                renderer_.encoder_,
                renderer_.descriptors_,
                renderer_.uploads_,
                renderer_.scratch_,
                renderer_.device_->capabilities().minStorageBufferOffsetAlignment,
                path.segments->segments.segments,
                parameters,
                item.target,
                x,
                y
            );
        }

        if (target->format() == VK_FORMAT_B8G8R8A8_UNORM ||
            target->format() == VK_FORMAT_R8G8B8A8_UNORM) {
            pixels.clear();
            if (content.rasterizePixels(width, height, item.region, pixels)) {
                if (target->format() == VK_FORMAT_R8G8B8A8_UNORM) {
                    swapBGRA8AndRGBA8(pixels);
                }
                auto staged = renderer_.staging_.stage(
                    pixels.data(),
                    width,
                    height,
                    4,
                    item.target,
                    x,
                    y,
                    0
                );
                if (!staged) {
                    return false;
                }
                copies.push_back(std::move(*staged));
                return true;
            }
        }

        // Flush staged copies and recorded passes before invoking custom external Vulkan content callbacks.
        if (!copies.empty()) {
            StagingUploads::recordCopies(renderer_.encoder_, std::move(copies));
            copies.clear();
        }
        FrameEncoder::RecordingSuspension suspension(renderer_.encoder_, "before an external content callback");
        if (!suspension.succeeded()) {
            return false;
        }
        ContentContext context = renderer_.contentContext();
        return content.renderCustom(item.target, item.rect, item.region, context);
    }

    LayerRenderer &renderer_;
    std::vector<Rasterization> pending_;
    std::optional<AttributionScope> attribution_;
};

// MARK: - Shadows

class ShadowExecution final : public ShadowBackend {
public:
    explicit ShadowExecution(LayerRenderer &renderer)
        : renderer_(renderer) {}

    double clock() override {
        return monotonicSeconds();
    }

    SurfaceRef createMaskSurface(
        const std::vector<uint8_t> &pixels,
        int width,
        int height,
        FrameMetrics *metrics
    ) override {
        if (width <= 0 || height <= 0 || pixels.size() != size_t(width) * size_t(height)) {
            return nullptr;
        }
        const VkImageUsageFlags usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        if (!renderer_.device_->capabilities().supportsFormat(VK_FORMAT_R8_UNORM, usage)) {
            return nullptr;
        }
        Image::Descriptor descriptor;
        descriptor.width = static_cast<uint32_t>(width);
        descriptor.height = static_cast<uint32_t>(height);
        descriptor.format = VK_FORMAT_R8_UNORM;
        descriptor.usage = usage;
        auto maskImage = Image::create(*renderer_.device_, descriptor);
        if (!maskImage) {
            return nullptr;
        }
        if (metrics) {
            ++metrics->textureAllocations;
        }
        SurfaceRef surface = renderer_.surfaces_.surface(maskImage);
        auto staged = renderer_.staging_.stage(
            pixels.data(),
            descriptor.width,
            descriptor.height,
            1,
            surface,
            0,
            0,
            0
        );
        if (!staged) {
            return nullptr;
        }
        const AttributionScope attribution(
            &renderer_.encoder_.frameRecorder(),
            RenderPassReason::shadow,
            nullptr
        );
        StagingUploads::recordCopies(renderer_.encoder_, {std::move(*staged)});
        return surface;
    }

    SurfaceRef createShadowLookupSurface(FrameMetrics *) override {
        if (lookupSurface_) {
            return lookupSurface_;
        }
        const VkImageUsageFlags usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        if (!renderer_.device_->capabilities().supportsFormat(VK_FORMAT_R8_UNORM, usage)) {
            IPR_REPORT_ERROR(kCategory, "device does not support R8_UNORM for the shadow Gaussian lookup");
            return nullptr;
        }
        Image::Descriptor descriptor;
        descriptor.width = kShadowGaussianSize;
        descriptor.height = kShadowGaussianSize;
        descriptor.format = VK_FORMAT_R8_UNORM;
        descriptor.usage = usage;
        descriptor.mipLevelCount = kShadowGaussianLevelCount;
        auto created = Image::create(*renderer_.device_, descriptor);
        if (!created) {
            IPR_REPORT_ERROR(kCategory, "could not create the shadow Gaussian lookup image");
            return nullptr;
        }
        const auto &levels = shadowGaussianLevels();
        if (!uploadStaticImageLevels(
                *renderer_.device_,
                *created,
                levels.data(),
                levels.size(),
                kShadowGaussianLevelCount
            )) {
            IPR_REPORT_ERROR(kCategory, "could not upload the shadow Gaussian lookup image");
            return nullptr;
        }
        lookupImage_ = std::move(created);
        lookupSurface_ = renderer_.surfaces_.surface(lookupImage_);
        return lookupSurface_;
    }

    bool prepareShadowMesh(
        const ShadowDraw &draw,
        DiagnosticGate &diagnostics,
        FrameMetrics *
    ) override {
        if (draw.vertices.empty() || draw.indices.empty()) {
            diagnostics.report(DiagnosticLevel::Error, "PathShadow", "empty shadow mesh");
            return false;
        }
        return true;
    }

private:
    LayerRenderer &renderer_;
    std::shared_ptr<Image> lookupImage_;
    SurfaceRef lookupSurface_;
};

// MARK: - Traversal

class TraversalExecution final : public FrameTraversalBackend {
public:
    explicit TraversalExecution(LayerRenderer &renderer)
        : renderer_(renderer) {}

    std::unique_ptr<RasterExecution> rasterExecution(const RenderContext &context) override {
        return std::make_unique<OffscreenExecution>(renderer_, context);
    }

    SurfaceRef transparentSurface() override {
        return renderer_.transparentSurface();
    }

    uint64_t allocatedBytes(const SurfaceRef &surface) const override {
        const Image *object = image(surface);
        return object ? object->allocatedBytes() : 0;
    }

    bool retainSurfaceForCache(const SurfaceRef &surface) override {
        if (!renderer_.pool_.removeTextureForPersistentUse(sharedImage(surface))) {
            return false;
        }
        renderer_.surfaces_.setLifetime(image(surface), SurfaceLifetime::persistent);
        return true;
    }

    std::unique_ptr<ProjectionBackend> projection() override {
        return std::make_unique<ProjectionExecution>(renderer_);
    }

    ShadowBackend &shadows() override {
        return *renderer_.shadows_;
    }

    ContentBackend &contents() override {
        return *renderer_.contents_;
    }

    SurfaceRef errorSurface() override {
        return renderer_.errorSurface();
    }

    bool supportsProgrammableBlending() const override {
        return renderer_.device_->capabilities().supportsRasterizationOrderColorAttachmentAccess;
    }

    SurfaceRef createGradientColorMapSurface(
        const GradientColorMap &map,
        FrameMetrics *metrics
    ) override {
        const VkImageUsageFlags usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        if (!renderer_.device_->capabilities().supportsFormat(VK_FORMAT_R16G16B16A16_SFLOAT, usage)) {
            return nullptr;
        }
        Image::Descriptor descriptor;
        descriptor.width = kGradientColorMapWidth;
        descriptor.height = 1;
        descriptor.format = VK_FORMAT_R16G16B16A16_SFLOAT;
        descriptor.usage = usage;
        auto created = Image::create(*renderer_.device_, descriptor);
        if (!created) {
            return nullptr;
        }
        if (metrics) {
            ++metrics->textureAllocations;
        }
        SurfaceRef surface = renderer_.surfaces_.surface(created);
        auto staged = renderer_.staging_.stage(
            map.texels.data(),
            kGradientColorMapWidth,
            1,
            8,
            surface,
            0,
            0,
            0
        );
        if (!staged) {
            return nullptr;
        }
        const AttributionScope attribution(
            &renderer_.encoder_.frameRecorder(),
            RenderPassReason::content,
            nullptr
        );
        StagingUploads::recordCopies(renderer_.encoder_, {std::move(*staged)});
        return surface;
    }

    bool updateGradientColorMapSurface(
        const SurfaceRef &surface,
        const GradientColorMap &map
    ) override {
        const Image *existing = image(surface);
        if (!existing || existing->width() != kGradientColorMapWidth || existing->height() != 1 ||
            existing->format() != VK_FORMAT_R16G16B16A16_SFLOAT ||
            (existing->usage() & VK_IMAGE_USAGE_TRANSFER_DST_BIT) == 0) {
            return false;
        }
        auto staged = renderer_.staging_.stage(
            map.texels.data(),
            kGradientColorMapWidth,
            1,
            8,
            surface,
            0,
            0,
            0
        );
        if (!staged) {
            return false;
        }
        const AttributionScope attribution(
            &renderer_.encoder_.frameRecorder(),
            RenderPassReason::content,
            nullptr
        );
        StagingUploads::recordCopies(renderer_.encoder_, {std::move(*staged)});
        return true;
    }

private:
    LayerRenderer &renderer_;
};

// MARK: - Frame

class FrameExecution final : public FrameBuildBackend {
public:
    FrameExecution(LayerRenderer &renderer, const RenderContext &root)
        : renderer_(renderer),
          root_(root) {}

    double clock() override {
        return monotonicSeconds();
    }

    double currentTime() override {
        return monotonicSeconds();
    }

    bool takeWholeFrameRedraw() override {
        return renderer_.takeWholeFrameRedraw();
    }

    const void *targetIdentity() override {
        return &renderer_;
    }

    bool isSampleable(const SurfaceRef &surface) override {
        const Image *object = image(surface);
        return object && (object->usage() & VK_IMAGE_USAGE_SAMPLED_BIT) != 0;
    }

    SurfaceRef frameTarget() override {
        const Image *drawable = image(renderer_.drawable_);
        if (!drawable) {
            return nullptr;
        }
        const Image *current = renderer_.frameTargetImage_.get();
        if (!current || current->width() != drawable->width() ||
            current->height() != drawable->height() || current->format() != drawable->format()) {
            const VkImageUsageFlags usage = imageUsageFlags(
                TextureUsage::RenderTarget | TextureUsage::ShaderRead,
                drawable->format(),
                renderer_.device_->capabilities()
            );
            Image::Descriptor descriptor;
            descriptor.width = drawable->width();
            descriptor.height = drawable->height();
            descriptor.format = drawable->format();
            descriptor.usage = usage;
            renderer_.frameTargetImage_ = Image::create(*renderer_.device_, descriptor);
            if (renderer_.frameTargetImage_ && renderer_.activeMetrics_) {
                ++renderer_.activeMetrics_->textureAllocations;
            }
            renderer_.frameTarget_ = renderer_.surfaces_.surface(renderer_.frameTargetImage_);
            if (renderer_.frameTarget_) {
                renderer_.surfaces_.setLifetime(renderer_.frameTargetImage_.get(), SurfaceLifetime::persistent);
            }
        }
        return renderer_.frameTarget_;
    }

    FrameTraversalBackend &traversal() override {
        return *renderer_.traversal_;
    }

    void beginComposition() override {
        renderer_.traversalRoot_ = root_;
    }

    void drawRootList(
        const ContentList &contents,
        const SurfaceRef &target,
        const CaptureTarget *capture
    ) override {
        const AttributionScope attribution(
            &renderer_.encoder_.frameRecorder(),
            RenderPassReason::final,
            renderer_.renderLayer().get()
        );
        RenderContext layout = root_;
        if (capture && capture->groupSurface && capture->surface && target &&
            capture->surface->backendObject() == target->backendObject()) {
            layout.groupSurface = target;
            layout.groupSurfaceOrigin = {capture->surfaceRect.minX, capture->surfaceRect.minY};
            layout.groupSurfaceDestinationSize = {
                static_cast<int32_t>(capture->pixelSize.width),
                static_cast<int32_t>(capture->pixelSize.height),
            };
        }
        DrawListRequest request;
        request.contents = &contents;
        request.target = target;
        request.capture = capture;
        renderer_.drawContents(request, layout);
    }

    std::shared_ptr<Layer> rootLayer() override {
        return renderer_.renderLayer();
    }

    const RenderTree *renderTree() override {
        return renderer_.renderTree();
    }

    ContentBackend &contents() override {
        return *renderer_.contents_;
    }

    double takeUpdateTime() override {
        return renderer_.takeUpdateTime(monotonicSeconds());
    }

    void verifyScene() override {}

    void sceneDidUpdate() override {}

private:
    LayerRenderer &renderer_;
    const RenderContext &root_;
};

// MARK: - LayerRenderer

LayerRenderer::LayerRenderer(std::shared_ptr<Device> device)
    : ipr::LayerRenderer(ThreadingMode::Synchronous),
      device_(std::move(device)),
      pool_(*device_),
      descriptors_(*device_),
      encoder_(*device_, surfaces_, descriptors_),
      composites_(*device_, encoder_),
      projections_(*device_, encoder_),
      meshes_(*device_, encoder_),
      cornerMasks_(*device_, encoder_),
      filters_(*device_, encoder_),
      blurs_(*device_, encoder_),
      backdropCopies_(*device_, encoder_),
      backdropLuma_(*device_),
      variableBlurs_(*device_, encoder_),
      glass_(*device_, encoder_),
      sdfFields_(*device_, encoder_),
      uploads_(
          *device_,
          VK_BUFFER_USAGE_VERTEX_BUFFER_BIT |
              VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
              VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT |
              VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
              VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
          256 * 1024,
          true
      ),
      staging_(*device_, uploads_),
      scratch_(
          *device_,
          VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
          1024 * 1024,
          false
      ),
      pathFields_(*device_),
      traversal_(std::make_unique<TraversalExecution>(*this)),
      contents_(std::make_unique<ContentExecution>(*this)),
      shadows_(std::make_unique<ShadowExecution>(*this)) {
    frameBuilder_.setMaximumTextureDimension(
        static_cast<double>(device_->capabilities().maxTextureDimension2D)
    );
    frameBuilder_.setRendererIdentity(outputIdentity());
    frameBuilder_.setRasterCaching(true);
    frameBuilder_.setFrameRecorder(&encoder_.frameRecorder());
    frameBuilder_.sdfSurfaceCache().setReleaseCallback([this](const SurfaceRef &surface) {
        if (surface && pool_.returnTextureFromPersistentUse(sharedImage(surface))) {
            surfaces_.setLifetime(image(surface), SurfaceLifetime::frame);
        }
    });
    frameBuilder_.rasterCache().setReleaseCallback([this](const std::shared_ptr<RenderContent> &content) {
        if (content && content->surface && pool_.returnTextureFromPersistentUse(sharedImage(content->surface))) {
            surfaces_.setLifetime(image(content->surface), SurfaceLifetime::frame);
        }
    });
}

LayerRenderer::~LayerRenderer() {
    if (device_) {
        device_->waitUntilIdle();
    }
    pool_.purge();
}

void LayerRenderer::setOutput(std::shared_ptr<RenderOutput> output) {
    output_ = std::move(output);
    logicalTargetSurface_.reset();
    logicalTargetImage_.reset();
    lastLogicalOutputImage_.reset();
    setNeedsRedraw();
}

Size LayerRenderer::pixelSize() const {
    if (!output_) {
        return {0, 0};
    }
    const VkExtent2D extent = output_->pixelSize();
    return {static_cast<double>(extent.width), static_cast<double>(extent.height)};
}

bool LayerRenderer::prepare(VkFormat format) {
    auto prepareFormat = [&](VkFormat targetFormat) -> bool {
        const bool prepared = composites_.prepare(targetFormat);
        projections_.pipeline(targetFormat);
        meshes_.pipeline(targetFormat);
        cornerMasks_.hasPipelines(targetFormat);
        if (device_->capabilities().supportsRasterizationOrderColorAttachmentAccess) {
            if (device_->capabilities().supportsIndependentBlend) {
                cornerMasks_.hasAliasedPipelines(targetFormat);
            }
            cornerMasks_.hasPackedPipelines(targetFormat, CornerMaskRestore::texture);
        }
        backdropCopies_.prepare(targetFormat);
        filters_.prepare(targetFormat);
        blurs_.prepare(targetFormat);
        variableBlurs_.prepare(targetFormat);
        glass_.prepare(targetFormat);
        sdfFields_.prepare(targetFormat);
        return prepared;
    };
    backdropLuma_.prepare();
    const bool prepared = prepareFormat(format);
    const VkFormat intermediate = imageFormat(
        intermediatePixelFormat(destinationPrecision(format)),
        device_->capabilities()
    );
    return prepared && (
        intermediate == VK_FORMAT_UNDEFINED ||
        intermediate == format ||
        prepareFormat(intermediate)
    );
}

void LayerRenderer::releaseTransientResources() {
    frameBuilder_.discardBackdropBuffers();
    pool_.purge();
    frameTarget_.reset();
    frameTargetImage_.reset();
    logicalTargetSurface_.reset();
    logicalTargetImage_.reset();
    frameBuilder_.rasterCache().clear();
    frameBuilder_.sdfSurfaceCache().collect(true);
    frameBuilder_.discardShadowResources(true);
    for (auto &[content, entry] : rasterizers_) {
        if (entry) {
            entry->releaseTransientResources();
        }
    }
    setNeedsRedraw();
}

bool LayerRenderer::readbackOutputRGBA8(
    std::vector<uint8_t> &outRGBA,
    uint32_t &outWidth,
    uint32_t &outHeight
) {
    outRGBA.clear();
    outWidth = 0;
    outHeight = 0;
    if (!device_ || !lastLogicalOutputImage_) {
        return false;
    }
    if (!readImageRGBA8(*device_, *lastLogicalOutputImage_, outRGBA)) {
        return false;
    }
    outWidth = lastLogicalOutputImage_->width();
    outHeight = lastLogicalOutputImage_->height();
    return true;
}

void LayerRenderer::rootLayerDidChange() {
    frameBuilder_.contentAtlases().clearDirty();
    frameBuilder_.contentAtlases().clear();
    scene_ = {};
    frameBuilder_.clearTraversal();
    frameBuilder_.rasterCache().clear();
    frameBuilder_.sdfStates().clear();
    frameBuilder_.sdfSurfaceCache().clear();
    pool_.purge();
    rasterizers_.clear();
}

void LayerRenderer::layerDidChange(Layer &changed, LayerChange change) {
    scene_.noteChange(changed, change);
    frameBuilder_.invalidatePreparedFilters(changed, change);
    if (change == LayerChange::Content && changed.content()) {
        frameBuilder_.contentAtlases().noteDirty(rasterizerForContent(changed.content()));
    }
}

std::shared_ptr<ContentRasterizer> LayerRenderer::rasterizerForContent(
    const std::shared_ptr<LayerContent> &content
) {
    if (!content) {
        return nullptr;
    }
    const auto found = rasterizers_.find(content);
    if (found != rasterizers_.end()) {
        return found->second;
    }
    auto created = vulkan::rasterizerForContent(content);
    rasterizers_.emplace(content, created);
    return created;
}

std::shared_ptr<ContentRasterizer> LayerRenderer::rasterizerForLayer(
    const std::shared_ptr<Layer> &layer
) {
    if (dynamic_cast<const SDFLayer *>(layer.get())) {
        return nullptr;
    }
    if (layer && std::dynamic_pointer_cast<LayerOutputContent>(layer->content())) {
        return nullptr;
    }
    return layer ? rasterizerForContent(ipr::contentForLayer(layer)) : nullptr;
}

void LayerRenderer::drawContents(const DrawListRequest &request, const RenderContext &layout) {
    DrawListExecution execution(*this, request.target, layout);
    frameBuilder_.drawList(request, execution);
}

VkFormat LayerRenderer::intermediateFormat() const {
    const VkImageUsageFlags baseUsage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    if (isUnorm8Format(destinationFormat_) &&
        device_->capabilities().supportsFormat(destinationFormat_, baseUsage, true)) {
        return destinationFormat_;
    }
    return imageFormat(
        intermediatePixelFormat(destinationPrecision(destinationFormat_)),
        device_->capabilities()
    );
}

SurfaceRef LayerRenderer::acquireSurface(size_t width, size_t height) {
    return acquireSurface(
        width,
        height,
        intermediateFormat(),
        TextureUsage::RenderTarget | TextureUsage::ShaderRead
    );
}

SurfaceRef LayerRenderer::acquireSurface(
    size_t width,
    size_t height,
    VkFormat format,
    TextureUsage usage
) {
    if (format == VK_FORMAT_UNDEFINED) {
        return nullptr;
    }
    auto acquired = pool_.acquireTexture(width, height, format, usage);
    if (!acquired) {
        return nullptr;
    }
    if (activeMetrics_) {
        const RenderPassReason reason = encoder_.frameRecorder().attribution().reason;
        ++activeMetrics_->reasons[static_cast<size_t>(reason)].surfaces;
    }
    return surfaces_.checkOut(acquired, width, height);
}

void LayerRenderer::releaseSurface(const SurfaceRef &surface) {
    if (!surface || surface->description().lifetime != SurfaceLifetime::frame) {
        return;
    }
    if (pool_.releaseTexture(sharedImage(surface))) {
        surfaces_.checkIn(image(surface));
    }
}

SurfaceRef LayerRenderer::errorSurface() {
    if (!errorSurface_) {
        const VkImageUsageFlags usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        if (!device_->capabilities().supportsFormat(VK_FORMAT_R8G8B8A8_UNORM, usage)) {
            return nullptr;
        }
        Image::Descriptor descriptor;
        descriptor.width = 8;
        descriptor.height = 8;
        descriptor.format = VK_FORMAT_R8G8B8A8_UNORM;
        descriptor.usage = usage;
        auto created = Image::create(*device_, descriptor);
        if (!created) {
            return nullptr;
        }
        uint32_t pixels[64];
        for (size_t y = 0; y < 8; ++y) {
            for (size_t x = 0; x < 8; ++x) {
                pixels[y * 8 + x] = ((x / 2 + y / 2) % 2) ? 0xffff00ffu : 0xff000000u;
            }
        }
        if (!uploadStaticImageLevels(
                *device_,
                *created,
                reinterpret_cast<const uint8_t *>(pixels),
                sizeof(pixels),
                1
            )) {
            return nullptr;
        }
        errorImage_ = std::move(created);
        errorSurface_ = surfaces_.surface(errorImage_);
    }
    return errorSurface_;
}

SurfaceRef LayerRenderer::transparentSurface() {
    const VkFormat format = intermediateFormat();
    if (format == VK_FORMAT_UNDEFINED) {
        return nullptr;
    }
    auto &entry = transparentSurfaces_[static_cast<uint32_t>(format)];
    if (!entry.second) {
        const VkImageUsageFlags usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        if (!device_->capabilities().supportsFormat(format, usage)) {
            return nullptr;
        }
        Image::Descriptor descriptor;
        descriptor.width = 1;
        descriptor.height = 1;
        descriptor.format = format;
        descriptor.usage = usage;
        auto created = Image::create(*device_, descriptor);
        if (!created) {
            return nullptr;
        }
        const bool cleared = device_->submitImmediate([&](VkCommandBuffer cmd) {
            FrameEncoder::transitionImageLevels(
                cmd,
                *created,
                0,
                1,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_ACCESS_TRANSFER_WRITE_BIT,
                false
            );
            VkClearColorValue zero{};
            VkImageSubresourceRange range{};
            range.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            range.baseMipLevel = 0;
            range.levelCount = 1;
            range.baseArrayLayer = 0;
            range.layerCount = 1;
            vkCmdClearColorImage(
                cmd,
                created->image(),
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                &zero,
                1,
                &range
            );
            FrameEncoder::transitionImageLevels(
                cmd,
                *created,
                0,
                1,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_ACCESS_SHADER_READ_BIT,
                true
            );
        });
        if (!cleared) {
            return nullptr;
        }
        SurfaceRef surface = surfaces_.surface(created);
        entry = {std::move(created), std::move(surface)};
    }
    return entry.second;
}

SurfaceRef LayerRenderer::zeroTile(VkFormat format) {
    SurfaceRef &tile = zeroTiles_[static_cast<uint32_t>(format)];
    if (!tile) {
        const VkImageUsageFlags usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        if (!device_->capabilities().supportsFormat(format, usage)) {
            return nullptr;
        }
        Image::Descriptor descriptor;
        descriptor.width = 256;
        descriptor.height = 256;
        descriptor.format = format;
        descriptor.usage = usage;
        auto created = Image::create(*device_, descriptor);
        if (!created) {
            return nullptr;
        }
        const bool cleared = device_->submitImmediate([&](VkCommandBuffer cmd) {
            FrameEncoder::transitionImageLevels(
                cmd,
                *created,
                0,
                1,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_ACCESS_TRANSFER_WRITE_BIT,
                false
            );
            VkClearColorValue zero{};
            VkImageSubresourceRange range{};
            range.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            range.baseMipLevel = 0;
            range.levelCount = 1;
            range.baseArrayLayer = 0;
            range.layerCount = 1;
            vkCmdClearColorImage(
                cmd,
                created->image(),
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                &zero,
                1,
                &range
            );
            FrameEncoder::transitionImageLevels(
                cmd,
                *created,
                0,
                1,
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_ACCESS_TRANSFER_READ_BIT,
                true
            );
        });
        if (!cleared) {
            return nullptr;
        }
        tile = surfaces_.surface(created);
    }
    return tile;
}

FilterContext LayerRenderer::filterContext(const RenderContext &layout) {
    FilterContext context{
        filters_,
        encoder_,
        descriptors_,
        uploads_,
        *device_,
    };
    context.storageOffsetAlignment = device_->capabilities().minStorageBufferOffsetAlignment;
    context.renderScale = layout.renderScale;
    context.scaleX = layout.mapping.scaleX;
    context.scaleY = layout.mapping.scaleY;
    const size_t width = static_cast<size_t>(layout.drawablePixelSize.width);
    const size_t height = static_cast<size_t>(layout.drawablePixelSize.height);
    context.acquireOutput = [this, width, height] {
        return acquireSurface(width, height);
    };
    return context;
}

std::optional<FilterOutput> LayerRenderer::applyFilter(
    const std::shared_ptr<Filter> &filter,
    const FilterInputs &inputs,
    const RenderContext &layout
) {
    if (!filter) {
        return std::nullopt;
    }
    auto found = filterPasses_.find(filter);
    if (found == filterPasses_.end()) {
        found = filterPasses_.emplace(filter, filterPassForFilter(*filter)).first;
    }
    if (!found->second) {
        reportEffectFailure("an external filter", "no registered Vulkan filter pass");
        return std::nullopt;
    }
    FrameEncoder::RecordingSuspension suspension(encoder_, "before an external filter");
    if (!suspension.succeeded()) {
        return std::nullopt;
    }
    FrameRecorder &recorder = encoder_.frameRecorder();
    const size_t group = recorder.beginGroup(OperationGroupKind::filterApplication, filter.get());
    FilterContext context = filterContext(layout);
    auto output = found->second->apply(inputs, context);
    if (group != FrameRecorder::kNoGroup) {
        OperationGroup &application = recorder.group(group);
        if (inputs.result) {
            application.inputs.append(inputs.result->surface);
        }
        for (const auto &source : inputs.sources) {
            if (source.second) {
                application.inputs.append(source.second->surface);
            }
        }
        if (output) {
            application.output = output->surface;
        }
        recorder.endGroup(group);
    }
    return output;
}

BlurContext LayerRenderer::blurContext() {
    return BlurContext{
        encoder_,
        descriptors_,
        uploads_,
        *device_,
        [this](size_t width, size_t height, VkFormat format, TextureUsage usage) {
            return acquireSurface(width, height, format, usage);
        },
        [this](size_t width, size_t height, VkFormat format, TextureUsage usage) {
            if (format == VK_FORMAT_UNDEFINED) {
                return SurfaceRef{};
            }
            auto acquired = pool_.acquireTexture(width, height, format, usage, {.mipmapped = true});
            if (!acquired) {
                return SurfaceRef{};
            }
            if (activeMetrics_) {
                const RenderPassReason reason = encoder_.frameRecorder().attribution().reason;
                ++activeMetrics_->reasons[static_cast<size_t>(reason)].surfaces;
            }
            return surfaces_.checkOut(acquired, width, height);
        },
        [this](const SurfaceRef &surface) {
            releaseSurface(surface);
        },
        [this](const std::shared_ptr<Image> &img) {
            return surfaces_.surface(img);
        },
    };
}

ContentContext LayerRenderer::contentContext() {
    return ContentContext{
        *device_,
        encoder_,
        staging_,
        surfaces_,
        activeMetrics_,
    };
}

void LayerRenderer::reportEffectFailure(const char *effect, const std::string &failure) {
    if (effectFailures_.insert(std::string(effect) + ": " + failure).second) {
        IPR_REPORT_ERROR(kCategory, effect, " could not be drawn: ", failure);
    }
}

void LayerRenderer::restoreUnsubmittedFrame() {
    frameBuilder_.discardBackdropBuffers();
    frameBuilder_.contentAtlases().restoreFrameDirty();
    frameBuilder_.rasterCache().clear();
    frameBuilder_.sdfSurfaceCache().clear();
    frameBuilder_.discardOutputResults();
    frameBuilder_.discardShadowResources(false);
    for (auto &[content, entry] : rasterizers_) {
        if (entry) {
            entry->discardUnrenderedTextures();
        }
    }
}

uint64_t LayerRenderer::ownedSurfaceBytes() {
    uint64_t total = 0;
    if (frameTargetImage_) {
        total += frameTargetImage_->allocatedBytes();
    }
    if (logicalTargetImage_) {
        total += logicalTargetImage_->allocatedBytes();
    }
    for (int kind = 0; kind < kAtlasKindCount; ++kind) {
        const auto &atlas = frameBuilder_.contentAtlases().atlases()[kind];
        if (const Image *atlasImage = image(atlas.surface)) {
            total += atlasImage->allocatedBytes();
        }
        for (const auto &entry : atlas.dedicated) {
            if (const Image *slotImage = image(entry.second.surface)) {
                total += slotImage->allocatedBytes();
            }
        }
    }
    for (const auto &[output, storage] : frameBuilder_.publishedOutputs()) {
        if (storage.result) {
            if (const Image *published = image(storage.result->surface)) {
                total += published->allocatedBytes();
            }
        }
    }
    total += frameBuilder_.rasterCache().bytes();
    total += frameBuilder_.sdfSurfaceCache().bytes();
    for (const auto &[content, entry] : rasterizers_) {
        if (entry) {
            total += entry->retainedTextureBytes();
        }
    }
    return total;
}

void LayerRenderer::populateFrameMetrics(FrameMetrics &metrics, double frameStartSeconds) {
    const rendering::FrameSchedule &schedule = encoder_.frame().schedule();
    for (const ScheduledPass &pass : schedule.passes) {
        if (pass.kind == FrameOperationKind::accessRecord) {
            continue;
        }
        const FrameOperation &op = encoder_.frame().description().operations[pass.firstOperation];
        const size_t reasonIndex = static_cast<size_t>(op.reason);
        if (reasonIndex < renderPassReasonCount) {
            ++metrics.reasons[reasonIndex].passes;
        }
        switch (pass.kind) {
            case FrameOperationKind::draw: {
                ++metrics.renderEncoders;
                const Image *out = image(op.output);
                if (out && reasonIndex < renderPassReasonCount) {
                    metrics.reasons[reasonIndex].allocatedPixels +=
                        uint64_t(out->width()) * out->height();
                    const SurfaceDescription &desc = op.output->description();
                    const uint32_t validW = desc.requestedWidth
                        ? static_cast<uint32_t>(desc.requestedWidth)
                        : out->width();
                    const uint32_t validH = desc.requestedHeight
                        ? static_cast<uint32_t>(desc.requestedHeight)
                        : out->height();
                    metrics.reasons[reasonIndex].validPixels += uint64_t(validW) * validH;
                }
                break;
            }
            case FrameOperationKind::blit:
                ++metrics.blitEncoders;
                break;
            case FrameOperationKind::compute:
                ++metrics.computeEncoders;
                break;
            case FrameOperationKind::accessRecord:
                break;
        }
    }

    metrics.blitPixels = encoder_.blitPixelsAndReset();
    metrics.frameTargetSegments = encoder_.lastSchedule().segments;
    metrics.bufferAllocations += uploads_.bufferAllocationsAndReset() + scratch_.bufferAllocationsAndReset();

    metrics.poolResidentBytes = pool_.residentBytes();
    metrics.poolTextures = pool_.totalCachedTextures();
    metrics.poolPeakInUseBytes = pool_.peakInUseBytes();
    metrics.poolPeakResidentBytes = pool_.peakResidentBytes();
    metrics.poolBudgetBytes = pool_.byteBudget();
    metrics.poolBudgetOverrunBytes = pool_.budgetOverrunBytes();
    metrics.poolWorkingSetBytes = pool_.workingSetBytes();

    metrics.atlasBytes = 0;
    metrics.dedicatedSlots = 0;
    metrics.dedicatedSlotBytes = 0;
    for (int kind = 0; kind < kAtlasKindCount; ++kind) {
        const auto &atlas = frameBuilder_.contentAtlases().atlases()[kind];
        const Image *atlasImage = image(atlas.surface);
        metrics.atlasBytes += atlasImage ? atlasImage->allocatedBytes() : 0;
        metrics.dedicatedSlots += atlas.dedicated.size();
        for (const auto &entry : atlas.dedicated) {
            const Image *slotImage = image(entry.second.surface);
            metrics.dedicatedSlotBytes += slotImage ? slotImage->allocatedBytes() : 0;
        }
    }

    metrics.outputResidentBytes = 0;
    for (const auto &[output, storage] : frameBuilder_.publishedOutputs()) {
        if (storage.result) {
            const Image *published = image(storage.result->surface);
            metrics.outputResidentBytes += published ? published->allocatedBytes() : 0;
        }
    }

    metrics.rasterCacheBytes = frameBuilder_.rasterCache().bytes();
    metrics.sdfCacheBytes = frameBuilder_.sdfSurfaceCache().bytes();
    metrics.imageTextureBytes = 0;
    for (const auto &[content, entry] : rasterizers_) {
        if (entry) {
            metrics.imageTextureBytes += entry->retainedTextureBytes();
        }
    }
    metrics.totalMS = (monotonicSeconds() - frameStartSeconds) * 1000.0;
}

bool LayerRenderer::renderFrame() {
    if (!device_ || !output_) {
        return false;
    }
    const std::shared_ptr<Layer> root = renderLayer();
    if (!root) {
        return false;
    }

    const double frameStart = monotonicSeconds();
    device_->pollCompletedSubmissions();

    std::erase_if(rasterizers_, [](const auto &entry) {
        return entry.first.expired();
    });
    std::erase_if(filterPasses_, [](const auto &entry) {
        return entry.first.expired();
    });

    lastAcquireMS_ = 0.0;
    lastSubmitMS_ = 0.0;
    lastPresentMS_ = 0.0;
    const double acquireStart = monotonicSeconds();
    const std::shared_ptr<Image> physicalDrawable = output_->acquireDrawable();
    lastAcquireMS_ = (monotonicSeconds() - acquireStart) * 1000.0;
    if (!physicalDrawable) {
        frameGate_.report(
            DiagnosticLevel::Error,
            kCategory,
            "the output provided no drawable image; frame not drawn"
        );
        return false;
    }
    const VkExtent2D logicalExtent = output_->pixelSize();
    if (logicalExtent.width == 0 || logicalExtent.height == 0) {
        output_->cancelAcquire();
        return false;
    }
    frameGate_.reset();

    destinationFormat_ = physicalDrawable->format();
    const uint64_t bpp = bytesPerPixel(destinationFormat_) ? bytesPerPixel(destinationFormat_) : 4u;
    const uint64_t drawableBytes = uint64_t(logicalExtent.width) * uint64_t(logicalExtent.height) * bpp;
    const uint64_t totalBudget = std::clamp<uint64_t>(
        drawableBytes * 6u,
        50u * 1024u * 1024u,
        256u * 1024u * 1024u
    );
    const uint64_t owned = ownedSurfaceBytes();
    pool_.setByteBudget(owned < totalBudget ? (totalBudget - owned) : (16u * 1024u * 1024u));
    const bool preRotates = output_->needsPreRotation();
    bool usesLogicalTarget = preRotates;
    #if defined(IPR_DEBUG)
    if (capturesFrames_ && output_->presentsToSwapchain()) {
        usesLogicalTarget = true;
    }
    #endif

    std::shared_ptr<FrameMetrics> metrics;
    if (recordsFrameMetrics_) {
        metrics = std::make_shared<FrameMetrics>();
        metrics->sequence = ++frameSequence_;
        const auto [requests, callbacks] = takeRedrawCounters();
        metrics->redrawRequests = requests;
        metrics->redrawCallbacks = callbacks;
        pool_.setFrameMetrics(metrics);
        activeMetrics_ = metrics.get();
    } else {
        activeMetrics_ = nullptr;
    }

    if (usesLogicalTarget) {
        if (!logicalTargetImage_ ||
            logicalTargetImage_->width() != logicalExtent.width ||
            logicalTargetImage_->height() != logicalExtent.height ||
            logicalTargetImage_->format() != destinationFormat_) {
            const VkImageUsageFlags usage = imageUsageFlags(
                TextureUsage::RenderTarget | TextureUsage::ShaderRead,
                destinationFormat_,
                device_->capabilities()
            );
            Image::Descriptor descriptor;
            descriptor.width = logicalExtent.width;
            descriptor.height = logicalExtent.height;
            descriptor.format = destinationFormat_;
            descriptor.usage = usage;
            logicalTargetImage_ = Image::create(*device_, descriptor);
            if (!logicalTargetImage_) {
                output_->cancelAcquire();
                pool_.setFrameMetrics(nullptr);
                activeMetrics_ = nullptr;
                return false;
            }
            logicalTargetSurface_ = surfaces_.surface(logicalTargetImage_);
            if (logicalTargetSurface_) {
                surfaces_.setLifetime(logicalTargetImage_.get(), SurfaceLifetime::persistent);
            }
        }
        drawable_ = logicalTargetSurface_;
    } else {
        drawable_ = surfaces_.surface(physicalDrawable);
    }

    const double scale = renderScale() > 0 ? renderScale() : 1.0;
    const Rect bounds = root->bounds();
    RenderContext context;
    context.renderScale = scale;
    context.mapping = ContextMapping::translation({-bounds.origin.x, -bounds.origin.y});
    context.targetSize = bounds.size;
    context.drawablePixelSize = {
        pixelCeil(bounds.size.width * scale),
        pixelCeil(bounds.size.height * scale),
    };
    context.clipRect = Rect(0, 0, bounds.size.width, bounds.size.height);
    context.targetBounds = Rect(0, 0, bounds.size.width, bounds.size.height);
    context.opacity = 1;
    context.frameMetrics = metrics;

    encoder_.discard();
    encoder_.frameRecorder().setAttributionBase({});
    uploads_.bufferAllocationsAndReset();
    scratch_.bufferAllocationsAndReset();
    frameBuilder_.contentAtlases().beginFrameDirty();

    VkQueryPool timestampPool = VK_NULL_HANDLE;
    if (metrics && recordsGPUTimestamps_ && device_->capabilities().supportsTimestamps) {
        timestampPool = device_->acquireTimestampQueryPool(2);
        if (timestampPool != VK_NULL_HANDLE) {
            VkCommandBuffer cmd = encoder_.commandBuffer();
            if (cmd != VK_NULL_HANDLE) {
                vkCmdResetQueryPool(cmd, timestampPool, 0, 2);
                vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, timestampPool, 0);
            } else {
                device_->recycleTimestampQueryPool(timestampPool, 2);
                timestampPool = VK_NULL_HANDLE;
            }
        }
    }

    FrameExecution execution(*this, context);
    const FrameBuildResult built = frameBuilder_.buildFrame(context, drawable_, execution);
    if (metrics) {
        metrics->analysisMS = (built.analyzed - built.start) * 1000.0;
        metrics->resourcesMS = (built.prepared - built.analyzed) * 1000.0;
        metrics->atlasMS = (built.atlased - built.prepared) * 1000.0;
        metrics->composeMS = (built.composited - built.atlased) * 1000.0;
    }

    if (built.target && built.target != drawable_) {
        const AttributionScope attribution(
            &encoder_.frameRecorder(),
            RenderPassReason::copy,
            root.get()
        );
        const Image *targetImage = image(built.target);
        const Image *drawableImage = image(drawable_);
        const uint32_t width = std::min(targetImage->width(), drawableImage->width());
        const uint32_t height = std::min(targetImage->height(), drawableImage->height());
        encoder_.appendBlit({BlitStep::copy(built.target, 0, 0, width, height, drawable_, 0, 0)});
    }

    if (usesLogicalTarget && !preRotates) {
        const SurfaceRef swapchainSurface = surfaces_.surface(physicalDrawable);
        encoder_.frameRecorder().setPresentedSurface(swapchainSurface);
        const AttributionScope attribution(
            &encoder_.frameRecorder(),
            RenderPassReason::copy,
            root.get()
        );
        const uint32_t width = std::min(logicalTargetImage_->width(), physicalDrawable->width());
        const uint32_t height = std::min(logicalTargetImage_->height(), physicalDrawable->height());
        encoder_.appendBlit({
            BlitStep::copy(logicalTargetSurface_, 0, 0, width, height, swapchainSurface, 0, 0),
        });
    }

    const double encodeStart = monotonicSeconds();
    const bool encodedAll = encoder_.encodeAll("at the frame's end");
    bool submitted = false;
    if (encodedAll) {
        const bool directSwapchainPresent = output_->presentsToSwapchain() && !preRotates;
        encoder_.finishFrame(directSwapchainPresent);

        VkCommandBuffer cmd = encoder_.commandBuffer();
        bool readyToSubmit = cmd != VK_NULL_HANDLE;
        if (readyToSubmit && preRotates) {
            readyToSubmit = output_->encodePreRotation(
                cmd,
                descriptors_,
                *logicalTargetImage_,
                *physicalDrawable
            );
        }

        if (readyToSubmit) {
            if (timestampPool != VK_NULL_HANDLE) {
                vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, timestampPool, 1);
            }
            const double submitStart = monotonicSeconds();
            VkCommandBuffer taken = encoder_.takeCommandBuffer();
            VkResult submitResult = VK_SUCCESS;
            const uint64_t serial = device_->submitCommands(
                taken,
                output_->submissionOptions(),
                &submitResult
            );
            const double submitEnd = monotonicSeconds();
            lastSubmitMS_ = (submitEnd - submitStart) * 1000.0;
            if (serial != 0 && submitResult == VK_SUCCESS) {
                backdropLuma_.submitPending(*device_, frameLumaMeasurements_);
                const double presentStart = monotonicSeconds();
                submitted = output_->present();
                lastPresentMS_ = (monotonicSeconds() - presentStart) * 1000.0;
                ++submittedFrames_;
                lastLogicalOutputImage_ = usesLogicalTarget
                    ? logicalTargetImage_
                    : (output_->presentsToSwapchain() ? nullptr : physicalDrawable);
                if (metrics) {
                    metrics->finalEncodeMS = (submitStart - encodeStart) * 1000.0;
                    metrics->encodeMS = (submitEnd - frameStart) * 1000.0;
                    metrics->submission = serial;
                    metrics->submitted = true;
                    metrics->status = FrameStatus::submitted;
                    populateFrameMetrics(*metrics, frameStart);
                    if (timestampPool != VK_NULL_HANDLE) {
                        VkQueryPool qp = timestampPool;
                        timestampPool = VK_NULL_HANDLE;
                        std::weak_ptr<Device> weakDevice = device_;
                        const float periodNS = device_->capabilities().timestampPeriodNS;
                        const uint32_t validBits = device_->capabilities().timestampValidBits;
                        auto handler = completedFrameMetricsHandler_;
                        std::shared_ptr<FrameMetrics> completedMetrics = metrics;
                        device_->retire([weakDevice, qp, periodNS, validBits, submitEnd, completedMetrics, handler]() {
                            const auto dev = weakDevice.lock();
                            if (!dev || dev->device() == VK_NULL_HANDLE) {
                                return;
                            }
                            uint64_t timestamps[2] = {};
                            const VkResult res = vkGetQueryPoolResults(
                                dev->device(),
                                qp,
                                0,
                                2,
                                sizeof(timestamps),
                                timestamps,
                                sizeof(uint64_t),
                                VK_QUERY_RESULT_64_BIT
                            );
                            dev->recycleTimestampQueryPool(qp, 2);
                            if (res == VK_SUCCESS) {
                                const uint64_t mask = (validBits >= 64u) ? ~uint64_t{0} : ((uint64_t{1} << validBits) - 1u);
                                const uint64_t startTicks = timestamps[0] & mask;
                                const uint64_t endTicks = timestamps[1] & mask;
                                const uint64_t deltaTicks = (endTicks - startTicks) & mask;
                                completedMetrics->gpuMS =
                                    static_cast<double>(deltaTicks) * static_cast<double>(periodNS) * 1e-6;
                                completedMetrics->gpuTimeAvailable = true;
                            }
                            completedMetrics->completed = true;
                            completedMetrics->status = FrameStatus::completed;
                            completedMetrics->completionLatencyMS = (monotonicSeconds() - submitEnd) * 1000.0;
                            if (handler) {
                                handler(*completedMetrics);
                            }
                        });
                    }
                }
            }
        }
    }

    if (timestampPool != VK_NULL_HANDLE) {
        device_->recycleTimestampQueryPool(timestampPool, 2);
        timestampPool = VK_NULL_HANDLE;
    }

    if (!submitted) {
        output_->cancelAcquire();
        restoreUnsubmittedFrame();
    }
    if (output_->needsSwapchainRecreation()) {
        setNeedsRedraw();
    }

    descriptors_.endFrame();
    uploads_.endFrame();
    scratch_.endFrame();
    finishFrame();

    if (metrics) {
        metrics->poolRetiredInFlightBytes = device_->retiredInFlightBytes();
        lastFrameMetrics_ = *metrics;
    }
    activeMetrics_ = nullptr;

    #if defined(IPR_DEBUG)
    if (submitted && capturesFrames_ && lastLogicalOutputImage_) {
        if (readImageRGBA8(*device_, *lastLogicalOutputImage_, capturedFrameRGBA8_)) {
            capturedFrameWidth_ = lastLogicalOutputImage_->width();
            capturedFrameHeight_ = lastLogicalOutputImage_->height();
        } else {
            capturedFrameRGBA8_.clear();
            capturedFrameWidth_ = 0;
            capturedFrameHeight_ = 0;
        }
    }
    #endif

    return submitted;
}

void LayerRenderer::finishFrame() {
    backdropLuma_.discardPending(frameLumaMeasurements_);
    encoder_.discard();
    frameBuilder_.contentAtlases().endFrame();
    frameBuilder_.filterBindings().clear();
    frameBuilder_.clearTraversal();
    frameBuilder_.releaseBackdropBuffers();
    scene_.finishBackdropUpdate();
    scene_.releaseFrame();
    pool_.setFrameMetrics(nullptr);
    for (const SurfaceRef &retired : retiredPersistentSurfaces_) {
        if (retired && pool_.returnTextureFromPersistentUse(sharedImage(retired))) {
            surfaces_.setLifetime(image(retired), SurfaceLifetime::frame);
        }
    }
    retiredPersistentSurfaces_.clear();
    const uint64_t frameBytes = frameTargetImage_ ? frameTargetImage_->allocatedBytes() : 0;
    const TexturePool::EndFrameStatistics cleanup =
        pool_.endFrame(std::min<uint64_t>(4 * frameBytes, 48 * 1024 * 1024));
    if (activeMetrics_) {
        activeMetrics_->poolIdleBytes = cleanup.idleBytes;
        activeMetrics_->poolEvictions = cleanup.evictedTextures;
        activeMetrics_->poolEvictedBytes = cleanup.evictedBytes;
    }
    surfaces_.endFrame();
    drawable_.reset();
}

} // namespace ipr::vulkan
