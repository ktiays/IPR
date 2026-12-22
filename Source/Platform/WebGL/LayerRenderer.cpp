//
//  Created by ktiays on 2026/11/24.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGL/LayerRenderer.h"
#include "Rendering/CompositeBatcher.h"
#include "Rendering/ContextMapping.h"
#include "Rendering/RasterGeometry.h"
#include "Rendering/RenderContentRegion.h"
#include "Rendering/Shadow/ShadowGaussianLevels.h"
#include "Scene/LayerContent.h"
#include "WebGL/Contents/EncodedContent.h"
#include "WebGL/PixelFormat.h"
#include <algorithm>
#include <chrono>
#include <cmath>

namespace ipr::webgl {

using namespace ipr::rendering;

namespace {

constexpr const char *kCategory = "WebGL";

double monotonicSeconds() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::shared_ptr<Texture> sharedTexture(const SurfaceRef &surface) {
    return std::shared_ptr<Texture>(surface, texture(surface));
}

ContentRasterizer &rasterizer(const ContentHandle &content) {
    return *static_cast<ContentRasterizer *>(content.get());
}

Device &makeDeviceCurrent(Device &device) {
    device.makeCurrent();
    return device;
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
        const Texture *target = texture(target_);
        return target &&
            isRenderable(target->format(), renderer_.device_->capabilities()) &&
            renderer_.composites_.program(CompositeVariant::Plain, true);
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
            }
        }
        PreparedCompositeRun prepared = prepareCompositeRun(
            run,
            batches,
            texture(target_)->format(),
            renderer_.composites_,
            renderer_.uploads_,
            renderer_.indices_,
            renderer_.clips_
        );
        if (prepared.unsupportedBatches) {
            renderer_.reportUnsupported("composite batches it could not prepare");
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
        const Texture *object = texture(surface);
        return object ? object->allocatedBytes() : 0;
    }

    SurfaceRef acquireDrawableSurface(size_t width, size_t height) override {
        return renderer_.acquireSurface(width, height);
    }

    SurfaceRef acquireTargetSurface(size_t width, size_t height) override {
        const Texture *target = texture(target_);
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
        const Texture *source = texture(step.source);
        const Texture *destination = texture(step.destination);
        if (!source || !destination || source->format() != destination->format()) {
            return false;
        }
        if ((source->usage() & kTextureUsageCopySource) == 0 ||
            (destination->usage() & kTextureUsageCopyDestination) == 0) {
            return false;
        }
        if (source->texture() == destination->texture() && !source->isDefaultFramebuffer()) {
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
        const Texture *target = texture(target_);
        return target && (target->usage() & kTextureUsageSampled) != 0;
    }

    bool supportsProgrammableBlending() const override {
        return false;
    }

    bool supportsCornerMaskAttachment() override {
        return false;
    }

    bool hasAliasedCornerMaskPipelines() override {
        return false;
    }

    bool hasPackedCornerMaskPipelines(CornerMaskRestore restore) override {
        const Texture *target = texture(target_);
        return restore == CornerMaskRestore::twoDraw &&
            target &&
            renderer_.cornerMasks_.hasPrograms(target->format());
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
        uint64_t
    ) override {
        const Texture *target = texture(target_);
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
        if (!renderer_.cornerMasks_.recordSave(renderer_.encoder_, renderer_.uploads_, target_, saved, saves)) {
            renderer_.releaseSurface(saved);
            return nullptr;
        }
        return saved;
    }

    bool encodeCornerMaskIndices(const CornerMaskIndices &indices) override {
        return !indices.indices.empty();
    }

    void drawCornerMaskCopy(const CornerMaskDraw &) override {}

    void drawCornerMaskRestore(const CornerMaskDraw &draw, const SurfaceRef &saved) override {
        const Texture *target = texture(target_);
        openPassIfNeeded(LoadAction::load);
        if (!target) {
            IPR_REPORT_ERROR(kCategory, "a corner mask could not be restored");
            return;
        }
        CornerMaskDraw placed = draw;
        if (layout_.groupSurface && target_ && layout_.groupSurface->backendObject() == target_->backendObject()) {
            const float width = static_cast<float>(target->width());
            const float height = static_cast<float>(target->height());
            const float originX = static_cast<float>(layout_.groupSurfaceOrigin[0]);
            const float originY = static_cast<float>(layout_.groupSurfaceOrigin[1]);
            placed.projection = {
                2.0f / width,
                -2.0f / height,
                -1.0f - 2.0f * originX / width,
                1.0f + 2.0f * originY / height,
            };
        }
        if (!renderer_.cornerMasks_.recordRestore(
                renderer_.encoder_,
                *open_,
                renderer_.uploads_,
                renderer_.indices_,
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
        const BackdropChain *,
        const SurfaceRef &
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
        const PointwiseFilterDraw &,
        const DeferredGroup &,
        const RenderContext &
    ) override {
        return false;
    }

    bool supportsVibrantBatching() const override {
        return renderer_.filters_.hasProgram(
            FilterPrograms::Kind::vibrantColorMatrix,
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
        if (!webgl::drawVibrantBatch(atlas, draws, context)) {
            renderer_.releaseSurface(atlas);
            return nullptr;
        }
        return atlas;
    }

    bool supportsMaterialBlurBatching() const override {
        const TextureFormat format = renderer_.intermediateFormat();
        return format == TextureFormat::RGBA8 &&
            renderer_.filters_.hasProgram(FilterPrograms::Kind::luminanceCurveColorMatrix, format) &&
            renderer_.filters_.hasProgram(FilterPrograms::Kind::luminanceCurveMap, format);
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
        const auto packStage = [&](
            const std::vector<std::array<uint32_t, 2>> &sizes,
            uint32_t gutterX,
            uint32_t gutterY
        ) -> std::optional<StageLayout> {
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
                if (w == 0 || h == 0 || kEdgeBorder + w + kEdgeBorder > atlasLimit ||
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
                        maxOffY = std::max(maxOffY, static_cast<int32_t>(std::ceil(std::fabs(reader.offsets[2 * t + 1]))));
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
        const TextureFormat format = renderer_.intermediateFormat();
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
        if (!webgl::drawLuminanceCurveColorMatrixBatch(currentAtlas, curveDraws, filterCtx)) {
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
            if (!webgl::encodeBlurBatchStage(renderer_.blurs_, blurCtx, currentAtlas, nextAtlas, stageItems, failure)) {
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
        if (!renderer_.backdropCopies_.record(renderer_.encoder_, renderer_.uploads_, copy)) {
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
        BackdropLumaSurfaces surfaces{
            [this](size_t width, size_t height) {
                return renderer_.acquireSurface(
                    width,
                    height,
                    TextureFormat::RGBA32Float,
                    TextureUsage::RenderTarget | TextureUsage::ShaderRead
                );
            },
            [this](const SurfaceRef &level) {
                renderer_.releaseSurface(level);
            },
        };
        renderer_.backdropLuma_.record(
            renderer_.encoder_,
            renderer_.uploads_,
            surfaces,
            surface,
            region,
            std::move(completion)
        );
    }

    std::optional<BackdropChain> prepareGlassChain(
        const SurfaceRef &output,
        const PixelBounds &rect,
        const VariableBlurChain &chain
    ) override {
        const Texture *outputTexture = texture(output);
        if (!outputTexture || rect.width <= 0 || rect.height <= 0) {
            return std::nullopt;
        }
        const float width = static_cast<float>(rect.width);
        const float height = static_cast<float>(rect.height);
        const float textureWidth = static_cast<float>(outputTexture->width());
        const float textureHeight = static_cast<float>(outputTexture->height());
        VariableBlurChainSource source;
        source.input = output;
        source.region.frameMin = {0, 0};
        source.region.frameMax = {width, height};
        source.region.atlasRect = source.region.sampleRect = {0, 0, width / textureWidth, height / textureHeight};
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
        if (renderer_.pool_.removeTextureForPersistentUse(sharedTexture(surface))) {
            renderer_.surfaces_.setLifetime(texture(surface), SurfaceLifetime::persistent);
        }
    }

    void returnFromPersistentUse(const SurfaceRef &surface) override {
        if (surface && renderer_.pool_.returnTextureFromPersistentUse(sharedTexture(surface))) {
            renderer_.surfaces_.setLifetime(texture(surface), SurfaceLifetime::frame);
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
    ) : renderer_(renderer),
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
        for (const auto &[format, placeholder] : renderer_.transparentSurfaces_) {
            if (placeholder && placeholder->backendObject() == surface->backendObject()) {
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

    void drawList(const ContentList &contents, const SurfaceRef &target, const CaptureTarget *capture) override {
        DrawListRequest request;
        request.contents = &contents;
        request.target = target;
        request.capture = capture;
        renderer_.drawContents(request, layout_);
    }

    SurfaceRef copyOutput(const OutputCopy &copy) override {
        const RenderContent &result = *copy.result;
        const Texture *source = texture(result.surface);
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
        SurfaceRef target = copy.previous;
        const Texture *previous = texture(target);
        if (!previous || previous->width() != width || previous->height() != height ||
            previous->format() != source->format()) {
            Texture::Descriptor descriptor;
            descriptor.width = static_cast<uint32_t>(width);
            descriptor.height = static_cast<uint32_t>(height);
            descriptor.format = source->format();
            descriptor.usage = creationUsage(
                source->format(),
                TextureUsage::RenderTarget | TextureUsage::ShaderRead,
                renderer_.device_->capabilities()
            );
            auto created = Texture::create(descriptor);
            if (!created) {
                return nullptr;
            }
            target = renderer_.surfaces_.surface(created);
        }
        const AttributionScope attribution(
            &renderer_.encoder_.frameRecorder(),
            RenderPassReason::outputConsumer,
            copy.layer
        );
        renderer_.encoder_.appendBlit({BlitStep::copy(
            result.surface,
            static_cast<uint32_t>(x),
            static_cast<uint32_t>(y),
            static_cast<uint32_t>(width),
            static_cast<uint32_t>(height),
            target,
            0,
            0
        )});
        return target;
    }

    SurfaceRef acquireFieldSurface(size_t width, size_t height) override {
        return renderer_.acquireSurface(
            width,
            height,
            TextureFormat::RGBA16Float,
            TextureUsage::RenderTarget | TextureUsage::ShaderRead
        );
    }

    SurfaceRef allocateRetainedFieldSurface(const PixelBounds &allocation) override {
        if (allocation.width <= 0 || allocation.height <= 0 || !renderer_.device_->capabilities().renderableFloat16()) {
            return nullptr;
        }
        const size_t width = static_cast<size_t>(allocation.width);
        const size_t height = static_cast<size_t>(allocation.height);
        auto pooled = renderer_.pool_.acquireTexture(
            width,
            height,
            TextureFormat::RGBA16Float,
            TextureUsage::RenderTarget | TextureUsage::ShaderRead,
            {.exactSize = true, .exactDimensions = true}
        );
        if (!pooled) {
            return nullptr;
        }
        const SurfaceRef surface = renderer_.surfaces_.checkOut(pooled, width, height);
        if (!surface || !renderer_.pool_.removeTextureForPersistentUse(pooled)) {
            renderer_.releaseSurface(surface);
            return nullptr;
        }
        renderer_.surfaces_.setLifetime(pooled.get(), SurfaceLifetime::persistent);
        return surface;
    }

    bool drawSDFField(const SDFFieldDraw &draw, const SurfaceRef &target) override {
        const AttributionScope attribution(&renderer_.encoder_.frameRecorder(), RenderPassReason::field, draw.layer);
        BlurContext context = renderer_.blurContext();
        std::string failure;
        if (!renderer_.sdfFields_.drawField(context, draw, target, failure)) {
            renderer_.reportEffectFailure("an SDF field", failure);
            return false;
        }
        return true;
    }

    DestinationPrecision destinationPrecision() const override {
        return webgl::destinationPrecision(renderer_.destinationFormat_);
    }

    SurfaceRef prepareBlurSource(const RenderContent &input, const PixelBounds &bounds) override {
        BlurContext context = renderer_.blurContext();
        return webgl::prepareBlurSource(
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
        return renderer_.intermediateFormat() == TextureFormat::RGBA8;
    }

    SurfaceRef drawPointwiseFilter(const PointwiseFilterDraw &draw) override {
        FilterContext context = renderer_.filterContext(layout_);
        return webgl::drawPointwiseFilter(draw, context);
    }

    SurfaceRef colorMapSurface(const std::shared_ptr<const ImageSource> &source) override {
        return renderer_.frameBuilder_.colorMapSurface(
            source,
            [&](uint32_t width, uint32_t height, std::span<const uint8_t> pixels) -> SurfaceRef {
                Texture::Descriptor descriptor;
                descriptor.width = width;
                descriptor.height = height;
                descriptor.format = TextureFormat::RGBA8;
                descriptor.usage = kTextureUsageSampled | kTextureUsageCopyDestination;
                auto created = Texture::create(descriptor);
                if (!created) {
                    return nullptr;
                }
                created->uploadBGRA8(0, 0, width, height, pixels.data());
                return renderer_.surfaces_.surface(created);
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
        SurfaceRef output = webgl::drawBlur(renderer_.blurs_, context, blur, failure);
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
        const AttributionScope attribution(&renderer_.encoder_.frameRecorder(), RenderPassReason::field, draws.layer);
        BlurContext context = renderer_.blurContext();
        std::string failure;
        SurfaceRef output = renderer_.sdfFields_.drawEffect(
            context,
            draws,
            field,
            scissor,
            static_cast<size_t>(effectContext.drawablePixelSize.width),
            static_cast<size_t>(effectContext.drawablePixelSize.height),
            renderer_.composites_.transparentTexture(),
            failure
        );
        if (!output) {
            renderer_.reportEffectFailure("an SDF effect", failure);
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
    explicit ProjectionExecution(LayerRenderer &renderer) : renderer_(renderer) {}

    SurfaceRef acquireSurface(size_t width, size_t height, const RenderContext &) override {
        return renderer_.acquireSurface(width, height);
    }

    SurfaceRef acquireMipmappedSurface(
        size_t width,
        size_t height,
        const SurfaceRef &source,
        const RenderContext &
    ) override {
        const Texture *object = texture(source);
        if (!object) {
            return nullptr;
        }
        return renderer_.surfaces_.checkOut(
            renderer_.pool_.acquireTexture(
                width,
                height,
                object->format(),
                TextureUsage::RenderTarget | TextureUsage::ShaderRead,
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
        return renderer_.projections_.canDraw(renderer_.intermediateFormat());
    }

    void drawProjection(
        const SurfaceRef &target,
        const ProjectionDraw &draw,
        const RenderContext &
    ) override {
        if (!renderer_.projections_.record(
                renderer_.encoder_,
                renderer_.uploads_,
                renderer_.clips_,
                renderer_.composites_,
                target,
                draw
            )) {
            IPR_REPORT_ERROR(kCategory, "a projection could not be drawn");
        }
    }

    bool canDrawMesh(const RenderContext &) override {
        return renderer_.meshes_.canDraw(renderer_.intermediateFormat());
    }

    void drawMesh(
        const SurfaceRef &target,
        const MeshDraw &draw,
        const RenderContext &
    ) override {
        if (!renderer_.meshes_.record(
                renderer_.encoder_,
                renderer_.uploads_,
                renderer_.composites_,
                target,
                draw
            )) {
            IPR_REPORT_ERROR(kCategory, "a mesh could not be drawn");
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
        renderer_.encoder_.endDraw(renderer_.encoder_.beginDraw(
            {surface, LoadAction::clear, StoreAction::store, {color[0], color[1], color[2], color[3]}}
        ));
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
        return renderer_.traversalRoot_.frameMetrics.get();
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
    explicit ContentExecution(LayerRenderer &renderer) : renderer_(renderer) {}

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

    bool providesStandaloneSurfaces() const override {
        return false;
    }

    SurfaceRef standaloneSurface(const ContentHandle &, Size, const RenderContext &) override {
        return nullptr;
    }

    SurfaceRef acquireContentSurface(size_t width, size_t height, PixelFormat format) override {
        const TextureFormat native = textureFormat(format, renderer_.device_->capabilities());
        if (native == TextureFormat::Undefined) {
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
        return encoded->encode(
            draw,
            renderer_.encoder_,
            renderer_.parameterUploads_,
            renderer_.device_->capabilities().uniformBufferOffsetAlignment,
            *renderer_.device_
        );
    }

    SurfaceRef allocateContentSurface(AtlasKind kind, size_t width, size_t height) override {
        const DeviceCapabilities &capabilities = renderer_.device_->capabilities();
        const PixelFormat format = kind == AtlasKind::ColorLow ? PixelFormat::BGRA8Unorm : PixelFormat::RGBA16Float;
        const TextureFormat native = textureFormat(format, capabilities);
        if (native == TextureFormat::Undefined) {
            return nullptr;
        }
        Texture::Descriptor descriptor;
        descriptor.width = static_cast<uint32_t>(width);
        descriptor.height = static_cast<uint32_t>(height);
        descriptor.format = native;
        descriptor.usage = creationUsage(native, TextureUsage::ShaderRead, capabilities);
        return renderer_.surfaces_.surface(Texture::create(descriptor));
    }

    bool overwritesFullAtlasSlot(const ContentHandle &) const override {
        return true;
    }

    void clearRects(const SurfaceRef &surface, const std::vector<Rect> &rects) override {
        const Texture *target = texture(surface);
        if (!target || rects.empty()) {
            return;
        }
        const SurfaceRef tile = renderer_.zeroTile(target->format());
        if (!tile) {
            return;
        }
        const uint32_t tileSize = texture(tile)->width();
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
        const Texture *source = texture(from);
        const Texture *destination = texture(to);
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
        const Texture *object = texture(to);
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
        attribution_.emplace(&renderer_.encoder_.frameRecorder(), RenderPassReason::atlasUpdate, nullptr);
    }

    void endAtlasUpdate() override {
        if (!pending_.empty()) {
            FrameRecorder &recorder = renderer_.encoder_.frameRecorder();
            const size_t group = recorder.beginGroup(OperationGroupKind::contentRasterization, nullptr);
            for (Rasterization &item : pending_) {
                const bool rasterized = stage(item);
                if (group != FrameRecorder::kNoGroup) {
                    ContentRasterization entry;
                    entry.content = item.content.get();
                    entry.destination = item.target;
                    entry.destinationX = static_cast<uint32_t>(item.rect.origin.x);
                    entry.destinationY = static_cast<uint32_t>(item.rect.origin.y);
                    entry.width = static_cast<uint32_t>(item.rect.size.width);
                    entry.height = static_cast<uint32_t>(item.rect.size.height);
                    entry.regionOnly = item.region.has_value();
                    if (item.region) {
                        entry.region = *item.region;
                    }
                    entry.rasterized = rasterized;
                    recorder.group(group).rasterizations.push_back(std::move(entry));
                }
                item.completion(rasterized);
            }
            recorder.endGroup(group);
            pending_.clear();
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

    void retireSurface(const SurfaceRef &) override {}
    void traceAtlasRefresh(const ContentHandle &, const AtlasSlot &, const AtlasSlotRequest &, bool, bool) override {}

private:
    struct Rasterization {
        ContentHandle content;
        SurfaceRef target;
        Rect rect;
        std::optional<Rect> region;
        std::function<void(bool)> completion;
    };

    bool stage(const Rasterization &item) {
        const Texture *target = texture(item.target);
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
                path.segments->segments.segments,
                parameters,
                item.target,
                x,
                y
            );
        }
        if (target->format() != TextureFormat::RGBA8) {
            return false;
        }
        std::vector<uint8_t> pixels;
        if (!content.rasterizePixels(width, height, item.region, pixels)) {
            return false;
        }
        const SurfaceRef targetSurface = item.target;
        renderer_.encoder_.appendNativeBlit(
            {},
            {item.target},
            [targetSurface, x, y, width, height, pixels = std::move(pixels)](StateCache &) {
                if (Texture *slot = texture(targetSurface)) {
                    slot->uploadBGRA8(x, y, width, height, pixels.data());
                }
            }
        );
        return true;
    }

    LayerRenderer &renderer_;
    std::vector<Rasterization> pending_;
    std::optional<AttributionScope> attribution_;
};

// MARK: - Shadows

class ShadowExecution final : public ShadowBackend {
public:
    explicit ShadowExecution(LayerRenderer &renderer) : renderer_(renderer) {}

    double clock() override {
        return monotonicSeconds();
    }

    SurfaceRef createMaskSurface(
        const std::vector<uint8_t> &pixels,
        int width,
        int height,
        FrameMetrics *
    ) override {
        if (width <= 0 || height <= 0 || pixels.size() != size_t(width) * size_t(height)) {
            return nullptr;
        }
        Texture::Descriptor descriptor;
        descriptor.width = uint32_t(width);
        descriptor.height = uint32_t(height);
        descriptor.format = TextureFormat::R8;
        descriptor.usage = kTextureUsageSampled | kTextureUsageCopyDestination;
        auto created = Texture::create(descriptor);
        if (!created) {
            return nullptr;
        }
        created->upload(0, 0, 0, uint32_t(width), uint32_t(height), pixels.data());
        return renderer_.surfaces_.surface(created);
    }

    SurfaceRef createShadowLookupSurface(FrameMetrics *) override {
        if (lookup_) {
            return lookup_;
        }
        Texture::Descriptor descriptor;
        descriptor.width = kShadowGaussianSize;
        descriptor.height = kShadowGaussianSize;
        descriptor.format = TextureFormat::R8;
        descriptor.usage = kTextureUsageSampled | kTextureUsageCopyDestination;
        descriptor.mipLevelCount = kShadowGaussianLevelCount;
        auto created = Texture::create(descriptor);
        if (!created) {
            IPR_REPORT_ERROR(kCategory, "could not create the shadow Gaussian lookup texture");
            return nullptr;
        }
        const auto &levels = shadowGaussianLevels();
        size_t offset = 0;
        for (uint32_t level = 0, side = kShadowGaussianSize; level < kShadowGaussianLevelCount; ++level, side >>= 1) {
            created->upload(level, 0, 0, side, side, levels.data() + offset);
            offset += size_t(side) * side;
        }
        lookup_ = renderer_.surfaces_.surface(created);
        return lookup_;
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
    SurfaceRef lookup_;
};

// MARK: - Traversal

class TraversalExecution final : public FrameTraversalBackend {
public:
    explicit TraversalExecution(LayerRenderer &renderer) : renderer_(renderer) {}

    std::unique_ptr<RasterExecution> rasterExecution(const RenderContext &context) override {
        return std::make_unique<OffscreenExecution>(renderer_, context);
    }

    SurfaceRef transparentSurface() override {
        return renderer_.transparentSurface();
    }

    uint64_t allocatedBytes(const SurfaceRef &surface) const override {
        const Texture *object = texture(surface);
        return object ? object->allocatedBytes() : 0;
    }

    bool retainSurfaceForCache(const SurfaceRef &surface) override {
        if (!surface || !renderer_.pool_.removeTextureForPersistentUse(sharedTexture(surface))) {
            return false;
        }
        renderer_.surfaces_.setLifetime(texture(surface), SurfaceLifetime::persistent);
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
        return false;
    }

    SurfaceRef createGradientColorMapSurface(const GradientColorMap &map, FrameMetrics *) override {
        Texture::Descriptor descriptor;
        descriptor.width = kGradientColorMapWidth;
        descriptor.height = 1;
        descriptor.format = TextureFormat::RGBA16Float;
        descriptor.usage = kTextureUsageSampled | kTextureUsageCopyDestination;
        auto created = Texture::create(descriptor);
        if (!created) {
            return nullptr;
        }
        created->upload(0, 0, 0, kGradientColorMapWidth, 1, map.texels.data());
        return renderer_.surfaces_.surface(created);
    }

    bool updateGradientColorMapSurface(const SurfaceRef &surface, const GradientColorMap &map) override {
        Texture *object = texture(surface);
        if (!object || object->width() != kGradientColorMapWidth || object->height() != 1 ||
            object->format() != TextureFormat::RGBA16Float) {
            return false;
        }
        object->upload(0, 0, 0, kGradientColorMapWidth, 1, map.texels.data());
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
        const Texture *object = texture(surface);
        return object && (object->usage() & kTextureUsageSampled) != 0;
    }

    SurfaceRef frameTarget() override {
        const Texture *drawable = texture(renderer_.drawable_);
        if (!drawable) {
            return nullptr;
        }
        const Texture *current = renderer_.frameTargetTexture_.get();
        if (!current || current->width() != drawable->width() || current->height() != drawable->height() ||
            current->format() != drawable->format()) {
            Texture::Descriptor descriptor;
            descriptor.width = drawable->width();
            descriptor.height = drawable->height();
            descriptor.format = drawable->format();
            descriptor.usage = kTextureUsageAll;
            renderer_.frameTargetTexture_ = Texture::create(descriptor);
            renderer_.frameTarget_ = renderer_.surfaces_.surface(renderer_.frameTargetTexture_);
            ++renderer_.frameTargetGeneration_;
            if (renderer_.frameTarget_) {
                renderer_.surfaces_.setLifetime(renderer_.frameTargetTexture_.get(), SurfaceLifetime::persistent);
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

    bool retainsFrameTarget() override {
        return true;
    }

    uint64_t frameTargetGeneration() override {
        return renderer_.frameTargetGeneration_;
    }

    SurfaceRef acquireFrameSurface(size_t width, size_t height) override {
        const Texture *frame = renderer_.frameTargetTexture_.get();
        if (!frame || width == 0 || height == 0) {
            return nullptr;
        }
        return renderer_.acquireSurface(
            width,
            height,
            frame->format(),
            TextureUsage::RenderTarget | TextureUsage::ShaderRead
        );
    }

    void releaseFrameSurface(const SurfaceRef &surface) override {
        renderer_.releaseSurface(surface);
    }

    void copyFrameRegion(
        const SurfaceRef &from,
        std::array<int32_t, 2> sourceOrigin,
        const SurfaceRef &to,
        PixelBounds destination
    ) override {
        const AttributionScope attribution(
            &renderer_.encoder_.frameRecorder(),
            RenderPassReason::copy,
            renderer_.renderLayer().get()
        );
        renderer_.encoder_.appendBlit({BlitStep::copy(
            from,
            static_cast<uint32_t>(sourceOrigin[0]),
            static_cast<uint32_t>(sourceOrigin[1]),
            static_cast<uint32_t>(destination.width),
            static_cast<uint32_t>(destination.height),
            to,
            static_cast<uint32_t>(destination.x),
            static_cast<uint32_t>(destination.y)
        )});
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

// MARK: - Renderer

LayerRenderer::LayerRenderer(std::shared_ptr<Device> device)
    : ipr::LayerRenderer(ThreadingMode::Synchronous),
      device_(std::move(device)),
      pool_(makeDeviceCurrent(*device_).capabilities()),
      encoder_(*device_, surfaces_),
      composites_(*device_),
      projections_(*device_),
      meshes_(*device_),
      cornerMasks_(*device_),
      filters_(*device_),
      blurs_(*device_),
      backdropCopies_(*device_),
      backdropLuma_(*device_),
      variableBlurs_(*device_),
      glass_(*device_),
      sdfFields_(*device_),
      traversal_(std::make_unique<TraversalExecution>(*this)),
      contents_(std::make_unique<ContentExecution>(*this)),
      shadows_(std::make_unique<ShadowExecution>(*this)) {
    frameBuilder_.setMaximumTextureDimension(static_cast<double>(device_->capabilities().maxTextureDimension2D));
    frameBuilder_.setRendererIdentity(outputIdentity());
    frameBuilder_.setFrameRecorder(&encoder_.frameRecorder());
    frameBuilder_.rasterCache().setReleaseCallback([this](const std::shared_ptr<RenderContent> &entry) {
        if (entry) {
            returnPersistentSurface(entry->surface);
        }
    });
    frameBuilder_.sdfSurfaceCache().setReleaseCallback([this](const SurfaceRef &surface) {
        returnPersistentSurface(surface);
    });
}

LayerRenderer::~LayerRenderer() {
    device_->makeCurrent();
    frameBuilder_.rasterCache().setReleaseCallback({});
    frameBuilder_.sdfSurfaceCache().setReleaseCallback({});
    *alive_ = false;
}

void LayerRenderer::setOutput(std::shared_ptr<RenderOutput> output) {
    output_ = std::move(output);
    setNeedsRedraw();
}

bool LayerRenderer::prepare(TextureFormat format) {
    device_->makeCurrent();
    if (format == TextureFormat::Undefined || !isRenderable(format, device_->capabilities())) {
        return false;
    }
    clips_.prepare();
    return composites_.prepare();
}

void LayerRenderer::prepareAsync(TextureFormat format, std::function<void(bool)> completion) {
    device_->makeCurrent();
    ProgramPreparation preparation(*device_, alive_);
    if (format == TextureFormat::Undefined || !isRenderable(format, device_->capabilities())) {
        preparation.noteFailure();
        preparation.finish(std::move(completion));
        return;
    }
    composites_.prepareAsync(preparation);
    cornerMasks_.prepareAsync(preparation);
    encoder_.mipmaps().prepareAsync(preparation);
    projections_.prepareAsync(preparation);
    meshes_.prepareAsync(preparation);
    backdropCopies_.prepareAsync(preparation);
    filters_.prepareAsync(preparation);
    blurs_.prepareAsync(preparation);
    variableBlurs_.prepareAsync(preparation);
    glass_.prepareAsync(preparation);
    sdfFields_.prepareAsync(preparation);
    backdropLuma_.prepareAsync(preparation);

    clips_.prepare();
    errorSurface();
    zeroTile(TextureFormat::RGBA8);
    if (device_->capabilities().renderableFloat16()) {
        zeroTile(TextureFormat::RGBA16Float);
    }
    shadows_->createShadowLookupSurface(nullptr);

    preparation.finish(std::move(completion));
}

void LayerRenderer::rootLayerDidChange() {
    device_->makeCurrent();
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

std::shared_ptr<ContentRasterizer> LayerRenderer::rasterizerForContent(const std::shared_ptr<LayerContent> &content) {
    if (!content) {
        return nullptr;
    }
    const auto found = rasterizers_.find(content);
    if (found != rasterizers_.end()) {
        return found->second;
    }
    auto created = webgl::rasterizerForContent(content);
    rasterizers_.emplace(content, created);
    return created;
}

std::shared_ptr<ContentRasterizer> LayerRenderer::rasterizerForLayer(const std::shared_ptr<Layer> &layer) {
    return rasterizerForContent(ipr::contentForLayer(layer));
}

void LayerRenderer::drawContents(const DrawListRequest &request, const RenderContext &layout) {
    DrawListExecution execution(*this, request.target, layout);
    frameBuilder_.drawList(request, execution);
}

TextureFormat LayerRenderer::intermediateFormat() const {
    return textureFormat(intermediatePixelFormat(destinationPrecision(destinationFormat_)), device_->capabilities());
}

SurfaceRef LayerRenderer::acquireSurface(size_t width, size_t height) {
    return acquireSurface(width, height, intermediateFormat(), TextureUsage::RenderTarget | TextureUsage::ShaderRead);
}

SurfaceRef LayerRenderer::acquireSurface(
    size_t width,
    size_t height,
    TextureFormat format,
    TextureUsage usage
) {
    if (format == TextureFormat::Undefined) {
        return nullptr;
    }
    return surfaces_.checkOut(pool_.acquireTexture(width, height, format, usage), width, height);
}

void LayerRenderer::releaseSurface(const SurfaceRef &surface) {
    if (!surface || surface->description().lifetime != SurfaceLifetime::frame) {
        return;
    }
    if (pool_.releaseTexture(sharedTexture(surface))) {
        surfaces_.checkIn(texture(surface));
    }
}

void LayerRenderer::returnPersistentSurface(const SurfaceRef &surface) {
    if (!surface || surface->description().lifetime != SurfaceLifetime::persistent) {
        return;
    }
    if (pool_.returnTextureFromPersistentUse(sharedTexture(surface))) {
        surfaces_.setLifetime(texture(surface), SurfaceLifetime::frame);
    }
}

uint64_t LayerRenderer::ownedSurfaceBytes() {
    uint64_t bytes = frameTargetTexture_ ? frameTargetTexture_->allocatedBytes() : 0;
    bytes += frameBuilder_.rasterCache().bytes();
    bytes += frameBuilder_.sdfSurfaceCache().bytes();
    return bytes;
}

SurfaceRef LayerRenderer::errorSurface() {
    if (!errorSurface_) {
        Texture::Descriptor descriptor;
        descriptor.width = 8;
        descriptor.height = 8;
        descriptor.format = TextureFormat::RGBA8;
        descriptor.usage = kTextureUsageSampled | kTextureUsageCopyDestination;
        auto object = Texture::create(descriptor);
        if (!object) {
            return nullptr;
        }
        uint32_t pixels[64];
        for (size_t y = 0; y < 8; ++y) {
            for (size_t x = 0; x < 8; ++x) {
                pixels[y * 8 + x] = ((x / 2 + y / 2) % 2) ? 0xffff00ffu : 0xff000000u;
            }
        }
        object->upload(0, 0, 0, 8, 8, pixels);
        errorSurface_ = surfaces_.surface(object);
    }
    return errorSurface_;
}

SurfaceRef LayerRenderer::transparentSurface() {
    const TextureFormat format = intermediateFormat();
    if (format == TextureFormat::Undefined) {
        return nullptr;
    }
    SurfaceRef &surface = transparentSurfaces_[static_cast<uint32_t>(format)];
    if (!surface) {
        Texture::Descriptor descriptor;
        descriptor.width = 1;
        descriptor.height = 1;
        descriptor.format = format;
        descriptor.usage = kTextureUsageSampled | kTextureUsageCopyDestination;
        auto object = Texture::create(descriptor);
        if (!object) {
            return nullptr;
        }
        const uint8_t zeroes[16] = {};
        object->upload(0, 0, 0, 1, 1, zeroes);
        surface = surfaces_.surface(object);
        if (surface) {
            surfaces_.setLifetime(object.get(), SurfaceLifetime::persistent);
        }
    }
    return surface;
}

SurfaceRef LayerRenderer::zeroTile(TextureFormat format) {
    SurfaceRef &tile = zeroTiles_[static_cast<uint32_t>(format)];
    if (!tile) {
        if (!isRenderable(format, device_->capabilities())) {
            return nullptr;
        }
        Texture::Descriptor descriptor;
        descriptor.width = 256;
        descriptor.height = 256;
        descriptor.format = format;
        descriptor.usage = kTextureUsageCopySource | kTextureUsageCopyDestination | kTextureUsageRenderAttachment;
        auto object = Texture::create(descriptor);
        if (!object) {
            return nullptr;
        }
        const std::vector<uint8_t> zeroes(size_t{256} * 256 * bytesPerTexel(format), 0);
        object->upload(0, 0, 0, 256, 256, zeroes.data());
        tile = surfaces_.surface(object);
    }
    return tile;
}

FilterContext LayerRenderer::filterContext(const RenderContext &layout) {
    FilterContext context{filters_, encoder_, uploads_};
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
        found = filterPasses_.emplace(filter, filterPassForFilter(filter)).first;
    }
    if (!found->second) {
        reportUnsupported("external filters");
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
        uploads_,
        *device_,
        device_->capabilities(),
        [this](size_t width, size_t height, TextureFormat format, TextureUsage usage) {
            return acquireSurface(width, height, format, usage);
        },
        [this](size_t width, size_t height, TextureFormat format, TextureUsage usage) {
            return surfaces_.checkOut(
                pool_.acquireTexture(width, height, format, usage, {.mipmapped = true}),
                width,
                height
            );
        },
        [this](const SurfaceRef &surface) {
            releaseSurface(surface);
        },
        [this](const std::shared_ptr<Texture> &object) {
            return surfaces_.surface(object);
        },
    };
}

void LayerRenderer::reportEffectFailure(const char *effect, const std::string &failure) {
    if (effectFailures_.insert(std::string(effect) + ": " + failure).second) {
        IPR_REPORT_ERROR(kCategory, effect, " could not be drawn: ", failure);
    }
}

void LayerRenderer::reportUnsupported(const char *feature) {
    if (unsupportedFeatures_.insert(feature).second) {
        IPR_REPORT_ERROR(kCategory, feature, " not supported on WebGL yet; drawn as a failure");
    }
}

void LayerRenderer::populateFrameMetrics(
    FrameMetrics &metrics,
    const FrameBuildResult &built,
    double frameStartSeconds,
    double encodedSeconds
) {
    metrics.analysisMS = (built.analyzed - built.start) * 1000.0;
    metrics.resourcesMS = (built.prepared - built.analyzed) * 1000.0;
    metrics.atlasMS = (built.atlased - built.prepared) * 1000.0;
    metrics.composeMS = (built.composited - built.atlased) * 1000.0;
    metrics.finalEncodeMS = (encodedSeconds - built.composited) * 1000.0;
    metrics.encodeMS = (encodedSeconds - frameStartSeconds) * 1000.0;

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
                const Texture *out = texture(op.output);
                if (out && reasonIndex < renderPassReasonCount) {
                    metrics.reasons[reasonIndex].allocatedPixels += uint64_t(out->width()) * out->height();
                    const SurfaceDescription &desc = op.output->description();
                    const uint32_t validW = desc.requestedWidth ? static_cast<uint32_t>(desc.requestedWidth) : out->width();
                    const uint32_t validH = desc.requestedHeight ? static_cast<uint32_t>(desc.requestedHeight) : out->height();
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

    metrics.frameTargetSegments = schedule.segments.size();
    metrics.poolResidentBytes = pool_.residentBytes();
    metrics.poolTextures = pool_.totalCachedTextures();
    metrics.poolPeakInUseBytes = pool_.peakInUseBytes();
    metrics.poolPeakResidentBytes = pool_.peakResidentBytes();
    metrics.poolBudgetBytes = pool_.byteBudget();
    metrics.poolBudgetOverrunBytes = pool_.budgetOverrunBytes();
    metrics.poolWorkingSetBytes = pool_.workingSetBytes();
    metrics.rasterCacheBytes = frameBuilder_.rasterCache().bytes();
    metrics.sdfCacheBytes = frameBuilder_.sdfSurfaceCache().bytes();
    metrics.totalMS = (monotonicSeconds() - frameStartSeconds) * 1000.0;
}

bool LayerRenderer::renderFrame() {
    device_->makeCurrent();
    const std::shared_ptr<Layer> root = renderLayer();
    if (!output_ || !root) {
        return false;
    }
    const double frameStart = monotonicSeconds();
    std::erase_if(rasterizers_, [](const auto &entry) {
        return entry.first.expired();
    });
    std::erase_if(filterPasses_, [](const auto &entry) {
        return entry.first.expired();
    });
    const std::shared_ptr<Texture> drawableTexture = output_->acquireTexture();
    if (!drawableTexture) {
        frameGate_.report(DiagnosticLevel::Error, kCategory, "the output provided no texture; frame not drawn");
        return false;
    }
    frameGate_.reset();
    drawable_ = surfaces_.surface(drawableTexture);
    destinationFormat_ = drawableTexture->format();
    {
        const uint64_t pixels = static_cast<uint64_t>(drawableTexture->width()) * drawableTexture->height();
        const uint64_t texelBytes = bytesPerTexel(intermediateFormat());
        const uint64_t envelope =
            std::clamp<uint64_t>(6 * pixels * (texelBytes ? texelBytes : 4), 50000000, 400000000);
        const uint64_t owned = ownedSurfaceBytes();
        pool_.setByteBudget(envelope > owned ? envelope - owned : 0);
    }

    std::shared_ptr<FrameMetrics> metrics;
    if (recordsFrameMetrics_) {
        metrics = std::make_shared<FrameMetrics>();
        metrics->sequence = ++frameSequence_;
        pool_.setFrameMetrics(metrics);
        activeMetrics_ = metrics.get();
    } else {
        activeMetrics_ = nullptr;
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
    uploads_.reset();
    parameterUploads_.reset();
    indices_.reset();
    clips_.reset();
    frameBuilder_.contentAtlases().beginFrameDirty();
    FrameExecution execution(*this, context);
    const FrameBuildResult built = frameBuilder_.buildFrame(context, drawable_, execution);
    if (built.target && built.target != drawable_) {
        const AttributionScope attribution(&encoder_.frameRecorder(), RenderPassReason::copy, root.get());
        const Texture *target = texture(built.target);
        const uint32_t width = std::min(target->width(), drawableTexture->width());
        const uint32_t height = std::min(target->height(), drawableTexture->height());
        encoder_.appendBlit({BlitStep::copy(built.target, 0, 0, width, height, drawable_, 0, 0)});
    }
    const bool encodedAll = encoder_.encodeAll("at the frame's end");
    if (!encodedAll) {
        frameBuilder_.invalidateRetainedFrame();
        frameBuilder_.discardBackdropBuffers();
        frameBuilder_.rasterCache().clear();
        frameBuilder_.sdfSurfaceCache().clear();
    }
    if (encodedAll) {
        encoder_.finishFrame();
        CommandList commands = encoder_.finishCommands();
        uploads_.flush();
        parameterUploads_.flush();
        indices_.flush();
        clips_.flush();
        const double encodedSeconds = monotonicSeconds();
        if (commands) {
            commands.execute();
            backdropLuma_.submitPending();
        }
        output_->present();
        ++submittedFrames_;
        damageRedrawFrames_ += built.redrewDamage ? 1 : 0;
        if (metrics) {
            metrics->submitted = true;
            metrics->submission = submittedFrames_;
            metrics->status = FrameStatus::submitted;
            populateFrameMetrics(*metrics, built, frameStart, encodedSeconds);
        }
    }
    finishFrame();
    if (metrics) {
        lastFrameMetrics_ = *metrics;
    }
    return true;
}

void LayerRenderer::finishFrame() {
    backdropLuma_.discardPending();
    encoder_.discard();
    frameBuilder_.contentAtlases().endFrame();
    frameBuilder_.filterBindings().clear();
    frameBuilder_.clearTraversal();
    frameBuilder_.releaseBackdropBuffers();
    scene_.finishBackdropUpdate();
    scene_.releaseFrame();
    pool_.setFrameMetrics(nullptr);
    const uint64_t frameBytes = frameTargetTexture_ ? frameTargetTexture_->allocatedBytes() : 0;
    const TexturePool::EndFrameStatistics cleanup =
        pool_.endFrame(std::min<uint64_t>(4 * frameBytes, 48 * 1024 * 1024));
    if (activeMetrics_) {
        activeMetrics_->poolIdleBytes = cleanup.idleBytes;
        activeMetrics_->poolEvictions = cleanup.evictedTextures;
        activeMetrics_->poolEvictedBytes = cleanup.evictedBytes;
    }
    activeMetrics_ = nullptr;
    surfaces_.endFrame();
    drawable_.reset();
}

} // namespace ipr::webgl
