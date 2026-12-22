//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Vulkan/Filters/BlurPassEncoder.h"
#include "Rendering/GaussianBlurRender.h"
#include "Rendering/TexturePoolStorage.h"
#include "Vulkan/Filters/FilterPipelines.h"
#include "Vulkan/PixelFormat.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <optional>
#include <vector>

namespace ipr::vulkan {

using rendering::BlurPass;
using rendering::BlurPassKind;
using rendering::BlurPassSequence;
using rendering::BlurPassTarget;
using rendering::PixelBounds;
using rendering::SurfaceRef;

namespace {

const uint32_t kBlurPassVertSpv[] =
    #include "Shaders/BlurPass.vert.inc"
    ;

const uint32_t kBlurPassFragSpv[] =
    #include "Shaders/BlurPass.frag.inc"
    ;

const uint32_t kBlurSourceVertSpv[] =
    #include "Shaders/BlurSource.vert.inc"
    ;

const uint32_t kBlurSourceFragSpv[] =
    #include "Shaders/BlurSource.frag.inc"
    ;

enum BlurFragmentIndex : uint32_t {
    kBlurSample = 0,
    kBlurClearEdge = 1,
    kSinglePassBlur = 2,
    kBlurDownsample4 = 3,
    kBlurDownsample8 = 4,
    kBlurSeparable = 5,
    kBlurUnpremultipliedUpsample = 6,
    kBlurShadowUpsample = 7,
    kBlurKeptSourceUpsample = 8,
    kBlurFieldResolve = 9,
};

struct BlurVertex {
    std::array<float, 2> position{};
    std::array<float, 2> texcoord{};
    std::array<float, 2> sourceTexcoord{};
};
static_assert(sizeof(BlurVertex) == 24, "std430 layout of BlurVertex");

struct BlurVertexUniforms {
    std::array<float, 4> projection{};
    std::array<float, 2> textureScale{};
    std::array<float, 2> sourceTextureScale{};
};
static_assert(sizeof(BlurVertexUniforms) == 32, "std430 layout of BlurVertexUniforms");

struct BlurFragmentUniforms {
    std::array<float, 16> offset{};
    std::array<float, 8> weight{};
    std::array<float, 4> color{};
    float divide = 0;
    float edrScale = 1;
    int32_t pairCount = 0;
    int32_t hasCenter = 0;
};
static_assert(sizeof(BlurFragmentUniforms) == 128, "std430 layout of BlurFragmentUniforms");

struct BlurSourceUniforms {
    InputRegionData input;
    std::array<int32_t, 2> anchor{};
    std::array<int32_t, 2> targetOrigin{};
    std::array<int32_t, 2> targetSize{};
    std::array<int32_t, 2> padding{};
};
static_assert(sizeof(BlurSourceUniforms) == 80, "std430 layout of BlurSourceUniforms");

constexpr int kSourceLevel = -1;

bool isUnorm8Format(VkFormat format) {
    return format == VK_FORMAT_R8G8B8A8_UNORM || format == VK_FORMAT_B8G8R8A8_UNORM;
}

std::optional<uint32_t> blurFragmentIndex(const BlurPass &pass) {
    switch (rendering::blurRenderFragment(pass)) {
        case rendering::BlurRenderFragment::sample:
            return kBlurSample;
        case rendering::BlurRenderFragment::boxDownsampleByFour:
            return kBlurDownsample4;
        case rendering::BlurRenderFragment::boxDownsampleByEight:
            return kBlurDownsample8;
        case rendering::BlurRenderFragment::separableBlur:
            return kBlurSeparable;
        case rendering::BlurRenderFragment::singlePassBlur:
            return kSinglePassBlur;
        case rendering::BlurRenderFragment::unsupported:
            return std::nullopt;
    }
    return std::nullopt;
}

BufferAllocation upload(BlurContext &context, const void *bytes, size_t size) {
    const size_t alignedSize = (size + 15) & ~size_t{15};
    const BufferAllocation allocation = context.uploads.allocate(
        alignedSize,
        context.device.capabilities().minStorageBufferOffsetAlignment
    );
    if (allocation) {
        std::memset(allocation.mapped, 0, allocation.size);
        std::memcpy(allocation.mapped, bytes, size);
    }
    return allocation;
}

struct TrackedSurface {
    SurfaceRef surface;
    PixelBounds bounds;
    bool drawn = false;

    Image *img() const { return image(surface); }
    int32_t allocatedWidth() const { return img() ? static_cast<int32_t>(img()->width()) : 0; }
    int32_t allocatedHeight() const { return img() ? static_cast<int32_t>(img()->height()) : 0; }
};

std::array<float, 4> surfaceProjection(const TrackedSurface &surface) {
    const float bottom = static_cast<float>(surface.bounds.y);
    const float top = static_cast<float>(surface.allocatedHeight() + surface.bounds.y);
    const float left = static_cast<float>(surface.bounds.x);
    const float right = static_cast<float>(surface.allocatedWidth() + surface.bounds.x);
    const float sx = 1.0f / (right - left);
    const float sy = 1.0f / (top - bottom);
    return {2.0f * sx, -2.0f * sy, -(right + left) * sx, (top + bottom) * sy};
}

void appendQuad(
    std::vector<BlurVertex> &vertices,
    const std::array<float, 4> &rect,
    const std::array<float, 4> &texcoords,
    const std::array<float, 4> &sourceTexcoords = {}
) {
    const BlurVertex v0{{rect[0], rect[1]}, {texcoords[0], texcoords[1]}, {sourceTexcoords[0], sourceTexcoords[1]}};
    const BlurVertex v1{{rect[2], rect[1]}, {texcoords[2], texcoords[1]}, {sourceTexcoords[2], sourceTexcoords[1]}};
    const BlurVertex v2{{rect[0], rect[3]}, {texcoords[0], texcoords[3]}, {sourceTexcoords[0], sourceTexcoords[3]}};
    const BlurVertex v3{{rect[2], rect[3]}, {texcoords[2], texcoords[3]}, {sourceTexcoords[2], sourceTexcoords[3]}};
    vertices.push_back(v0);
    vertices.push_back(v1);
    vertices.push_back(v2);
    vertices.push_back(v2);
    vertices.push_back(v1);
    vertices.push_back(v3);
}

using Scissor = std::array<uint32_t, 4>;

struct PassDraw {
    VkPipeline pipeline = VK_NULL_HANDLE;
    std::vector<BlurVertex> vertices;
    std::vector<Scissor> scissors;
    BlurFragmentUniforms uniforms;
};

class BlurSequenceEncoder {
public:
    BlurSequenceEncoder(
        BlurPipelines &pipelines,
        BlurContext &context,
        const BlurPassSequence &sequence,
        TrackedSurface source,
        PixelBounds destinationBounds,
        VkFormat destinationFormat,
        VkFormat levelFormat,
        std::array<float, 4> color
    ) : pipelines_(pipelines),
        context_(context),
        sequence_(sequence),
        source_(std::move(source)),
        destination_{nullptr, destinationBounds, false},
        destinationFormat_(destinationFormat),
        levelFormat_(levelFormat),
        color_(color) {
        source_.drawn = true;
    }

    ~BlurSequenceEncoder() {
        for (const SurfaceRef &surface : acquired_) {
            context_.release(surface);
        }
        if (destination_.surface) {
            context_.release(destination_.surface);
        }
    }

    SurfaceRef takeDestination() {
        return std::move(destination_.surface);
    }

    bool encode(std::string &failure, bool mayReuseSource = false) {
        if (!source_.img() || destinationFormat_ == VK_FORMAT_UNDEFINED ||
            destination_.bounds.width < 1 || destination_.bounds.height < 1) {
            failure = "a resource is missing";
            return false;
        }
        if (!supported(failure)) {
            return false;
        }
        size_t first = 0;
        if (mayReuseSource && !sequence_.passes.empty() && canReadSourceLevel(sequence_.passes.front())) {
            const BlurPass &copy = sequence_.passes.front();
            levels_[static_cast<size_t>(copy.writeLevel)] = source_;
            first = 1;
        }
        for (size_t index = first; index < sequence_.passes.size(); ++index) {
            const BlurPass &pass = sequence_.passes[index];
            if (!encodePass(pass, failure)) {
                return false;
            }
            if ((pass.readLevel == 0 || pass.readLevel == 1) && !levelStillReadAfter(index, pass.readLevel)) {
                TrackedSurface &consumed = levels_[static_cast<size_t>(pass.readLevel)];
                releaseAcquired(consumed.surface);
                consumed = {};
            }
        }
        if (sequence_.outcome == rendering::BlurOutcome::upsample && sequence_.upsample) {
            if (!encodeUpsample(*sequence_.upsample, failure)) {
                return false;
            }
        }
        if (!destination_.drawn) {
            if (!ensureDestination(failure)) {
                return false;
            }
            context_.encoder.endDraw(context_.encoder.beginDraw({
                destination_.surface,
                rendering::LoadAction::clear,
                rendering::StoreAction::store,
                {0, 0, 0, 0},
                0,
                0,
                true,
                static_cast<uint32_t>(std::max(destination_.bounds.width, 1)),
                static_cast<uint32_t>(std::max(destination_.bounds.height, 1)),
                1u,
            }));
        }
        return true;
    }

private:
    BlurPipelines &pipelines_;
    BlurContext &context_;
    const BlurPassSequence &sequence_;
    TrackedSurface source_;
    TrackedSurface destination_;
    std::array<TrackedSurface, 2> levels_;
    VkFormat destinationFormat_ = VK_FORMAT_UNDEFINED;
    VkFormat levelFormat_ = VK_FORMAT_UNDEFINED;
    std::array<float, 4> color_{1, 1, 1, 1};
    std::vector<SurfaceRef> acquired_;

    void releaseAcquired(SurfaceRef &surface) {
        if (!surface) {
            return;
        }
        auto it = std::find(acquired_.begin(), acquired_.end(), surface);
        if (it != acquired_.end()) {
            context_.release(*it);
            acquired_.erase(it);
        }
        surface.reset();
    }

    bool levelStillReadAfter(size_t passIndex, int level) const {
        for (size_t next = passIndex + 1; next < sequence_.passes.size(); ++next) {
            const BlurPass &future = sequence_.passes[next];
            if (future.readLevel == level) {
                return true;
            }
            if (future.target == BlurPassTarget::level && future.writeLevel == level) {
                return false;
            }
        }
        if (sequence_.outcome == rendering::BlurOutcome::upsample &&
            sequence_.upsample &&
            sequence_.upsample->readLevel == level) {
            return true;
        }
        return false;
    }

    bool ensureDestination(std::string &failure) {
        if (destination_.surface) {
            return true;
        }
        destination_.surface = context_.acquire(
            static_cast<size_t>(destination_.bounds.width),
            static_cast<size_t>(destination_.bounds.height),
            destinationFormat_,
            TextureUsage::RenderTarget | TextureUsage::ShaderRead
        );
        if (!destination_.surface) {
            failure = "the destination could not be allocated";
            return false;
        }
        return true;
    }

    TrackedSurface *surfaceAt(int level) {
        if (level == kSourceLevel) {
            return &source_;
        }
        if (level == 0 || level == 1) {
            return &levels_[static_cast<size_t>(level)];
        }
        return &destination_;
    }

    bool supported(std::string &failure) const {
        for (const BlurPass &pass : sequence_.passes) {
            switch (pass.kind) {
                case BlurPassKind::sourceToLinear:
                case BlurPassKind::linearToSRGB:
                case BlurPassKind::colorMatrix:
                    failure = "the blur's color matrix and linear conversions are not supported";
                    return false;
                default:
                    break;
            }
            if (rendering::blurRenderFragment(pass) == rendering::BlurRenderFragment::unsupported) {
                failure = "the blur pass fragment is not supported";
                return false;
            }
            if (pass.reinterpretsDestination) {
                failure = "the render form's reinterpreted destination is not supported";
                return false;
            }
            if (pass.target == BlurPassTarget::inPlace) {
                failure = "in-place blur passes are not supported";
                return false;
            }
        }
        if (sequence_.outcome == rendering::BlurOutcome::upsample && sequence_.upsample) {
            const auto &upsample = *sequence_.upsample;
            using Function = rendering::BlurUpsampleFunction;
            using Composite = rendering::BlurCompositeFunction;
            const bool resolvesField = upsample.function == Function::fieldResolve;
            const bool keptSource = upsample.function == Function::keptSourceMask;
            const bool asGiven = upsample.function == Function::asGiven &&
                (upsample.composite == Composite::source || upsample.composite == Composite::colorTimesSourceAlpha);
            const bool ported = asGiven || resolvesField || keptSource || upsample.function == Function::unpremultipliedSource;
            if (!ported ||
                (keptSource && !upsample.bindsKeptSource) ||
                upsample.drawsSurround ||
                upsample.reinterpretsRead ||
                upsample.blends != resolvesField) {
                failure = "the blur's upsample function is not supported";
                return false;
            }
        }
        return true;
    }

    bool canReadSourceLevel(const BlurPass &copy) const {
        const PixelBounds &bounds = copy.levelSurfaceBounds;
        const PixelBounds &source = source_.bounds;
        if (copy.kind != BlurPassKind::copy ||
            copy.target != BlurPassTarget::level ||
            copy.readLevel != kSourceLevel ||
            copy.edges != rendering::BlurEdgeTreatment::clear ||
            !copy.clearsOnAttach ||
            !copy.shape ||
            copy.shape->size() != 1 ||
            copy.shape->front() != source ||
            copy.readSurfaceBounds != source ||
            bounds != source ||
            copy.samplingScaleX != 1 ||
            copy.samplingScaleY != 1 ||
            !isUnorm8Format(source_.img()->format()) ||
            source_.img()->format() != levelFormat_) {
            return false;
        }
        const auto &size = source_.surface->description();
        if (size.requestedWidth != static_cast<size_t>(bounds.width) ||
            size.requestedHeight != static_cast<size_t>(bounds.height) ||
            size.allocatedWidth != rendering::pooledTextureDimension(size.requestedWidth) ||
            size.allocatedHeight != rendering::pooledTextureDimension(size.requestedHeight)) {
            return false;
        }
        if (sequence_.upsample &&
            (sequence_.upsample->bindsKeptSource || sequence_.upsample->readLevel == kSourceLevel)) {
            return false;
        }
        return std::none_of(sequence_.passes.begin() + 1, sequence_.passes.end(), [](const BlurPass &pass) {
            return pass.readLevel == kSourceLevel;
        });
    }

    bool attachLevel(const BlurPass &pass) {
        TrackedSurface &level = levels_[static_cast<size_t>(pass.writeLevel)];
        const PixelBounds &bounds = pass.levelSurfaceBounds;
        const size_t reqWidth = rendering::pooledTextureDimension(static_cast<size_t>(std::max(bounds.width, 1)));
        const size_t reqHeight = rendering::pooledTextureDimension(static_cast<size_t>(std::max(bounds.height, 1)));
        const int64_t reqArea = static_cast<int64_t>(reqWidth) * static_cast<int64_t>(reqHeight);
        const int64_t curArea =
            static_cast<int64_t>(level.allocatedWidth()) * static_cast<int64_t>(level.allocatedHeight());
        const bool fits = level.img() &&
            bounds.width >= 1 &&
            bounds.height >= 1 &&
            bounds.width <= level.allocatedWidth() &&
            bounds.height <= level.allocatedHeight() &&
            curArea <= reqArea * 2;
        if (!fits) {
            if (pass.readLevel != pass.writeLevel) {
                releaseAcquired(level.surface);
            }
            SurfaceRef surface = context_.acquire(
                reqWidth,
                reqHeight,
                levelFormat_,
                TextureUsage::RenderTarget | TextureUsage::ShaderRead
            );
            if (!surface) {
                return false;
            }
            acquired_.push_back(surface);
            level.surface = std::move(surface);
            level.drawn = false;
        }
        level.bounds = bounds;
        return true;
    }

    bool encodePass(const BlurPass &pass, std::string &failure) {
        TrackedSurface *read = surfaceAt(pass.readLevel);
        if (!read->img()) {
            failure = "a blur pass reads a level that was not written";
            return false;
        }
        TrackedSurface *target = &destination_;
        if (pass.target == BlurPassTarget::level) {
            if (!attachLevel(pass)) {
                failure = "a level could not be allocated";
                return false;
            }
            target = &levels_[static_cast<size_t>(pass.writeLevel)];
        } else {
            if (!ensureDestination(failure)) {
                return false;
            }
            destination_.bounds = pass.destinationBounds;
        }
        return encodeRenderFormPass(pass, *read, *target, failure);
    }

    static std::optional<uint32_t> fragmentIndex(const BlurPass &pass) {
        return blurFragmentIndex(pass);
    }

    bool encodeRenderFormPass(
        const BlurPass &pass,
        const TrackedSurface &read,
        TrackedSurface &target,
        std::string &failure
    ) {
        const std::optional<uint32_t> entry = fragmentIndex(pass);
        VkPipeline main = entry ? pipelines_.pipeline(*entry, target.img()->format()) : VK_NULL_HANDLE;
        if (main == VK_NULL_HANDLE) {
            failure = "a render-form blur pipeline is missing";
            return false;
        }
        std::vector<PassDraw> draws;
        if (pass.edges != rendering::BlurEdgeTreatment::none) {
            const bool replicate = pass.edges == rendering::BlurEdgeTreatment::replicate;
            PassDraw edges;
            edges.pipeline = pipelines_.pipeline(
                replicate ? kBlurSample : kBlurClearEdge,
                target.img()->format()
            );
            if (edges.pipeline == VK_NULL_HANDLE) {
                failure = "the render-form band's pipeline is missing";
                return false;
            }
            for (const auto &quad : rendering::blurEdgeQuads(pass)) {
                appendQuad(edges.vertices, quad.rect, quad.texcoords);
            }
            draws.push_back(std::move(edges));
        }

        PassDraw body;
        body.pipeline = main;
        const bool clampToZero =
            pass.readLevel == kSourceLevel && pass.edges != rendering::BlurEdgeTreatment::replicate;
        if (pass.kind == BlurPassKind::singlePassBlur) {
            const float tx = 1.0f / static_cast<float>(read.allocatedWidth());
            const float ty = 1.0f / static_cast<float>(read.allocatedHeight());
            for (size_t index = 0; index < 4; ++index) {
                body.uniforms.offset[2 * index] = pass.offsets[2 * index] * tx;
                body.uniforms.offset[2 * index + 1] = pass.offsets[2 * index + 1] * ty;
            }
            body.uniforms.weight[0] = pass.weights[0];
            body.uniforms.divide = pass.divides ? 1.0f : 0.0f;
            body.uniforms.hasCenter = clampToZero ? 2 : 0;
        } else {
            const auto arguments = rendering::blurRenderUniforms(pass, read.allocatedWidth(), read.allocatedHeight());
            body.uniforms.offset = arguments.offsets;
            body.uniforms.weight = arguments.weights;
            body.uniforms.divide = arguments.divide;
            body.uniforms.pairCount = arguments.pairCount;
            body.uniforms.hasCenter = arguments.hasCenter | (clampToZero ? 2 : 0);
        }
        for (const auto &quad : rendering::blurPassQuads(pass)) {
            appendQuad(body.vertices, quad.rect, quad.texcoords);
        }
        draws.push_back(std::move(body));
        const bool clears = pass.target == BlurPassTarget::level ? pass.clearsOnAttach : !target.drawn;
        return encodeRenderPass(target, read, nullptr, std::move(draws), clears, failure);
    }

    Scissor destinationScissor(const PixelBounds &rect) const {
        const PixelBounds &bounds = destination_.bounds;
        const int64_t width = destination_.allocatedWidth();
        const int64_t height = destination_.allocatedHeight();
        const int64_t x0 = std::clamp<int64_t>(int64_t(rect.x) - bounds.x, 0, width);
        const int64_t y0 = std::clamp<int64_t>(int64_t(rect.y) - bounds.y, 0, height);
        const int64_t x1 = std::clamp<int64_t>(int64_t(rect.x) + rect.width - bounds.x, 0, width);
        const int64_t y1 = std::clamp<int64_t>(int64_t(rect.y) + rect.height - bounds.y, 0, height);
        return {
            uint32_t(x0),
            uint32_t(y0),
            uint32_t(std::max<int64_t>(x1 - x0, 0)),
            uint32_t(std::max<int64_t>(y1 - y0, 0)),
        };
    }

    bool encodeUpsample(const rendering::BlurUpsample &upsample, std::string &failure) {
        TrackedSurface *read = surfaceAt(upsample.readLevel);
        if (!read->img()) {
            failure = "the upsample reads a level that was not written";
            return false;
        }
        if (!ensureDestination(failure)) {
            return false;
        }
        using Function = rendering::BlurUpsampleFunction;
        const bool keptSource = upsample.function == Function::keptSourceMask;
        uint32_t entry = kBlurSample;
        if (keptSource) {
            entry = kBlurKeptSourceUpsample;
        } else if (upsample.function == Function::asGiven &&
                   upsample.composite == rendering::BlurCompositeFunction::colorTimesSourceAlpha) {
            entry = kBlurShadowUpsample;
        } else if (upsample.function == Function::fieldResolve) {
            entry = kBlurFieldResolve;
        } else if (upsample.function == Function::unpremultipliedSource) {
            entry = kBlurUnpremultipliedUpsample;
        }
        PassDraw draw;
        draw.pipeline = pipelines_.pipeline(entry, destination_.img()->format(), upsample.blends);
        if (draw.pipeline == VK_NULL_HANDLE) {
            failure = "the upsample's pipeline is missing";
            return false;
        }
        for (const PixelBounds &rect : upsample.scissors) {
            draw.scissors.push_back(destinationScissor(rect));
            appendQuad(
                draw.vertices,
                upsample.quad,
                upsample.texcoords,
                keptSource ? upsample.keptSourceTexcoords : std::array<float, 4>{}
            );
        }
        draw.uniforms.color = color_;
        std::vector<PassDraw> draws;
        draws.push_back(std::move(draw));
        return encodeRenderPass(
            destination_,
            *read,
            keptSource ? &source_ : nullptr,
            std::move(draws),
            !destination_.drawn,
            failure
        );
    }

    bool encodeRenderPass(
        TrackedSurface &target,
        const TrackedSurface &read,
        const TrackedSurface *kept,
        std::vector<PassDraw> draws,
        bool clears,
        std::string &failure
    ) {
        const TrackedSurface &second = kept ? *kept : read;
        BlurVertexUniforms vertexUniforms;
        vertexUniforms.projection = surfaceProjection(target);
        vertexUniforms.textureScale = {
            1.0f / static_cast<float>(read.allocatedWidth()),
            1.0f / static_cast<float>(read.allocatedHeight()),
        };
        vertexUniforms.sourceTextureScale = {
            1.0f / static_cast<float>(second.allocatedWidth()),
            1.0f / static_cast<float>(second.allocatedHeight()),
        };
        const BufferAllocation vertexUniformData = upload(context_, &vertexUniforms, sizeof(vertexUniforms));
        if (!vertexUniformData) {
            failure = "upload memory is exhausted";
            return false;
        }

        const VkFilter readFilter = context_.device.capabilities().supportsLinearFiltering(read.img()->format())
            ? VK_FILTER_LINEAR
            : VK_FILTER_NEAREST;
        const VkSampler linearSampler = context_.device.sampler(
            readFilter,
            readFilter,
            VK_SAMPLER_MIPMAP_MODE_NEAREST,
            true
        );
        const VkSampler nearestSampler = context_.device.sampler(
            VK_FILTER_NEAREST,
            VK_FILTER_NEAREST,
            VK_SAMPLER_MIPMAP_MODE_NEAREST,
            true
        );

        struct Encoded {
            VkPipeline pipeline = VK_NULL_HANDLE;
            VkDescriptorSet set = VK_NULL_HANDLE;
            std::vector<Scissor> scissors;
            uint32_t quads = 0;
        };
        std::vector<Encoded> encoded;
        for (const PassDraw &draw : draws) {
            if (draw.vertices.empty()) {
                continue;
            }
            const BufferAllocation vertexData = upload(
                context_,
                draw.vertices.data(),
                draw.vertices.size() * sizeof(BlurVertex)
            );
            const BufferAllocation fragmentData = upload(context_, &draw.uniforms, sizeof(draw.uniforms));
            if (!vertexData || !fragmentData) {
                failure = "upload memory is exhausted";
                return false;
            }
            const VkDescriptorSet set = context_.descriptors.allocate(pipelines_.passLayout(), {
                DescriptorBinding::combinedImageSampler(0, read.img()->view(), linearSampler),
                DescriptorBinding::combinedImageSampler(1, second.img()->view(), nearestSampler),
                DescriptorBinding::storageBuffer(2, vertexData),
                DescriptorBinding::storageBuffer(3, vertexUniformData),
                DescriptorBinding::storageBuffer(4, fragmentData),
            });
            if (set == VK_NULL_HANDLE) {
                failure = "descriptor memory is exhausted";
                return false;
            }
            Encoded item;
            item.pipeline = draw.pipeline;
            item.set = set;
            item.scissors = draw.scissors;
            item.quads = static_cast<uint32_t>(draw.vertices.size() / 6);
            encoded.push_back(std::move(item));
        }

        uint32_t validWidth = static_cast<uint32_t>(std::max(target.bounds.width, 1));
        uint32_t validHeight = static_cast<uint32_t>(std::max(target.bounds.height, 1));
        for (const PassDraw &draw : draws) {
            for (const BlurVertex &vertex : draw.vertices) {
                const float localX = vertex.position[0] - static_cast<float>(target.bounds.x);
                const float localY = vertex.position[1] - static_cast<float>(target.bounds.y);
                if (localX > 0.0f) {
                    validWidth = std::max(validWidth, static_cast<uint32_t>(std::ceil(localX)));
                }
                if (localY > 0.0f) {
                    validHeight = std::max(validHeight, static_cast<uint32_t>(std::ceil(localY)));
                }
            }
        }

        FrameEncoder &encoder = context_.encoder;
        const size_t operation = encoder.beginDraw({
            target.surface,
            clears ? rendering::LoadAction::clear : rendering::LoadAction::load,
            rendering::StoreAction::store,
            {0, 0, 0, 0},
            0,
            0,
            true,
            validWidth,
            validHeight,
            &target == &destination_ ? 1u : 32u,
        });
        const SurfaceRef keptSurface = kept ? kept->surface : nullptr;
        VkPipelineLayout pipeLayout = pipelines_.passPipelineLayout();
        const void *readRoot = read.img()->root();
        const void *keptRoot = kept ? kept->img()->root() : nullptr;
        for (Encoded &item : encoded) {
            encoder.addDraw(operation, {read.surface, keptSurface}, [item, pipeLayout, readRoot, keptRoot](
                VkCommandBuffer cmd,
                const DrawTarget &drawTarget,
                AuditRecord *audit
            ) {
                if (audit) {
                    audit->reads.push_back(readRoot);
                    if (keptRoot) {
                        audit->reads.push_back(keptRoot);
                    }
                }
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, item.pipeline);
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeLayout, 0, 1, &item.set, 0, nullptr);
                if (item.scissors.empty()) {
                    vkCmdDraw(cmd, 6 * item.quads, 1, 0, 0);
                } else {
                    for (uint32_t quad = 0; quad < item.quads; ++quad) {
                        const Scissor &scissor = item.scissors[quad];
                        if (scissor[2] == 0 || scissor[3] == 0) {
                            continue;
                        }
                        VkRect2D vkScissor{};
                        vkScissor.offset = {static_cast<int32_t>(scissor[0]), static_cast<int32_t>(scissor[1])};
                        vkScissor.extent = {scissor[2], scissor[3]};
                        vkCmdSetScissor(cmd, 0, 1, &vkScissor);
                        vkCmdDraw(cmd, 6, 1, 6 * quad, 0);
                    }
                    if (drawTarget.image) {
                        VkRect2D fullScissor{};
                        fullScissor.offset = {0, 0};
                        fullScissor.extent = {drawTarget.image->width(), drawTarget.image->height()};
                        vkCmdSetScissor(cmd, 0, 1, &fullScissor);
                    }
                }
            });
        }
        encoder.endDraw(operation);
        target.drawn = true;
        return true;
    }
};

VkPipeline createBlurGraphicsPipeline(
    VkDevice device,
    VkPipelineCache pipelineCache,
    VkRenderPass renderPass,
    VkPipelineLayout layout,
    VkShaderModule vertModule,
    VkShaderModule fragModule,
    const VkSpecializationInfo *fragSpec,
    bool sourceOver,
    VkPrimitiveTopology topology
) {
    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vertModule;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fragModule;
    stages[1].pName = "main";
    stages[1].pSpecializationInfo = fragSpec;

    VkPipelineVertexInputStateCreateInfo vertexInput{};
    vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;

    VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
    inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    inputAssembly.topology = topology;

    VkPipelineViewportStateCreateInfo viewportState{};
    viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewportState.viewportCount = 1;
    viewportState.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo rasterization{};
    rasterization.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rasterization.polygonMode = VK_POLYGON_MODE_FILL;
    rasterization.cullMode = VK_CULL_MODE_NONE;
    rasterization.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rasterization.lineWidth = 1.0f;

    VkPipelineMultisampleStateCreateInfo multisample{};
    multisample.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineColorBlendAttachmentState colorAttachment{};
    colorAttachment.colorWriteMask =
        VK_COLOR_COMPONENT_R_BIT |
        VK_COLOR_COMPONENT_G_BIT |
        VK_COLOR_COMPONENT_B_BIT |
        VK_COLOR_COMPONENT_A_BIT;
    if (sourceOver) {
        colorAttachment.blendEnable = VK_TRUE;
        colorAttachment.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
        colorAttachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        colorAttachment.colorBlendOp = VK_BLEND_OP_ADD;
        colorAttachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        colorAttachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        colorAttachment.alphaBlendOp = VK_BLEND_OP_ADD;
    } else {
        colorAttachment.blendEnable = VK_FALSE;
    }

    VkPipelineColorBlendStateCreateInfo colorBlend{};
    colorBlend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    colorBlend.attachmentCount = 1;
    colorBlend.pAttachments = &colorAttachment;

    const VkDynamicState dynamicStates[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamicState{};
    dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamicState.dynamicStateCount = 2;
    dynamicState.pDynamicStates = dynamicStates;

    VkGraphicsPipelineCreateInfo pipelineInfo{};
    pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pipelineInfo.stageCount = 2;
    pipelineInfo.pStages = stages;
    pipelineInfo.pVertexInputState = &vertexInput;
    pipelineInfo.pInputAssemblyState = &inputAssembly;
    pipelineInfo.pViewportState = &viewportState;
    pipelineInfo.pRasterizationState = &rasterization;
    pipelineInfo.pMultisampleState = &multisample;
    pipelineInfo.pColorBlendState = &colorBlend;
    pipelineInfo.pDynamicState = &dynamicState;
    pipelineInfo.layout = layout;
    pipelineInfo.renderPass = renderPass;
    pipelineInfo.subpass = 0;

    VkPipeline created = VK_NULL_HANDLE;
    if (vkCreateGraphicsPipelines(device, pipelineCache, 1, &pipelineInfo, nullptr, &created) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    return created;
}

} // namespace

BlurPipelines::BlurPipelines(Device &device, FrameEncoder &encoder)
    : device_(device),
      encoder_(encoder),
      passVert_(device.device()),
      passFrag_(device.device()),
      sourceVert_(device.device()),
      sourceFrag_(device.device()) {}

BlurPipelines::~BlurPipelines() {
    VkDevice vkDevice = device_.device();
    for (auto &[_, handle] : pipelines_) {
        if (handle != VK_NULL_HANDLE) {
            vkDestroyPipeline(vkDevice, handle, nullptr);
        }
    }
    if (sourcePipelineLayout_ != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(vkDevice, sourcePipelineLayout_, nullptr);
    }
    if (passPipelineLayout_ != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(vkDevice, passPipelineLayout_, nullptr);
    }
    if (sourceLayout_ != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(vkDevice, sourceLayout_, nullptr);
    }
    if (passLayout_ != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(vkDevice, passLayout_, nullptr);
    }
}

bool BlurPipelines::ensureInitialized() {
    if (initialized_) {
        return passPipelineLayout_ != VK_NULL_HANDLE && sourcePipelineLayout_ != VK_NULL_HANDLE;
    }
    initialized_ = true;

    if (passVert_.create(kBlurPassVertSpv) != VK_SUCCESS ||
        passFrag_.create(kBlurPassFragSpv) != VK_SUCCESS ||
        sourceVert_.create(kBlurSourceVertSpv) != VK_SUCCESS ||
        sourceFrag_.create(kBlurSourceFragSpv) != VK_SUCCESS) {
        return false;
    }

    VkDescriptorSetLayoutBinding passBindings[5]{};
    passBindings[0] = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    passBindings[1] = {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    passBindings[2] = {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr};
    passBindings[3] = {3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr};
    passBindings[4] = {4, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};

    VkDescriptorSetLayoutCreateInfo passSetInfo{};
    passSetInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    passSetInfo.bindingCount = 5;
    passSetInfo.pBindings = passBindings;
    if (vkCreateDescriptorSetLayout(device_.device(), &passSetInfo, nullptr, &passLayout_) != VK_SUCCESS) {
        return false;
    }

    VkPipelineLayoutCreateInfo passLayoutInfo{};
    passLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    passLayoutInfo.setLayoutCount = 1;
    passLayoutInfo.pSetLayouts = &passLayout_;
    if (vkCreatePipelineLayout(device_.device(), &passLayoutInfo, nullptr, &passPipelineLayout_) != VK_SUCCESS) {
        return false;
    }

    VkDescriptorSetLayoutBinding sourceBindings[2]{};
    sourceBindings[0] = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    sourceBindings[1] = {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};

    VkDescriptorSetLayoutCreateInfo sourceSetInfo{};
    sourceSetInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    sourceSetInfo.bindingCount = 2;
    sourceSetInfo.pBindings = sourceBindings;
    if (vkCreateDescriptorSetLayout(device_.device(), &sourceSetInfo, nullptr, &sourceLayout_) != VK_SUCCESS) {
        return false;
    }

    VkPipelineLayoutCreateInfo sourceLayoutInfo{};
    sourceLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    sourceLayoutInfo.setLayoutCount = 1;
    sourceLayoutInfo.pSetLayouts = &sourceLayout_;
    return vkCreatePipelineLayout(device_.device(), &sourceLayoutInfo, nullptr, &sourcePipelineLayout_) == VK_SUCCESS;
}

VkPipeline BlurPipelines::pipeline(uint32_t fragmentIndex, VkFormat format, bool sourceOver) {
    if (format == VK_FORMAT_UNDEFINED ||
        !ensureInitialized() ||
        !device_.capabilities().supportsFormat(format, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, sourceOver)) {
        return VK_NULL_HANDLE;
    }
    const uint64_t key = (static_cast<uint64_t>(format) << 16) |
        (static_cast<uint64_t>(sourceOver ? 1u : 0u) << 8) |
        (fragmentIndex & 0xFFu);
    const auto found = pipelines_.find(key);
    if (found != pipelines_.end()) {
        return found->second;
    }
    VkRenderPass renderPass = encoder_.compatibleRenderPass(format);
    if (renderPass == VK_NULL_HANDLE) {
        return VK_NULL_HANDLE;
    }

    VkSpecializationMapEntry specEntry{};
    specEntry.constantID = 0;
    specEntry.offset = 0;
    specEntry.size = sizeof(uint32_t);

    VkSpecializationInfo specInfo{};
    specInfo.mapEntryCount = 1;
    specInfo.pMapEntries = &specEntry;
    specInfo.dataSize = sizeof(uint32_t);
    specInfo.pData = &fragmentIndex;

    VkPipeline created = createBlurGraphicsPipeline(
        device_.device(),
        device_.pipelineCache(),
        renderPass,
        passPipelineLayout_,
        passVert_.handle(),
        passFrag_.handle(),
        &specInfo,
        sourceOver,
        VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST
    );
    if (created == VK_NULL_HANDLE) {
        return VK_NULL_HANDLE;
    }
    pipelines_.emplace(key, created);
    return created;
}

VkPipeline BlurPipelines::sourcePipeline(VkFormat format) {
    if (format == VK_FORMAT_UNDEFINED ||
        !ensureInitialized() ||
        !device_.capabilities().supportsFormat(format, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, false)) {
        return VK_NULL_HANDLE;
    }
    const uint64_t key = (uint64_t{1} << 48) | static_cast<uint64_t>(format);
    const auto found = pipelines_.find(key);
    if (found != pipelines_.end()) {
        return found->second;
    }
    VkRenderPass renderPass = encoder_.compatibleRenderPass(format);
    if (renderPass == VK_NULL_HANDLE) {
        return VK_NULL_HANDLE;
    }
    VkPipeline created = createBlurGraphicsPipeline(
        device_.device(),
        device_.pipelineCache(),
        renderPass,
        sourcePipelineLayout_,
        sourceVert_.handle(),
        sourceFrag_.handle(),
        nullptr,
        false,
        VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP
    );
    if (created == VK_NULL_HANDLE) {
        return VK_NULL_HANDLE;
    }
    pipelines_.emplace(key, created);
    return created;
}

SurfaceRef prepareBlurSource(
    BlurPipelines &pipelines,
    BlurContext &context,
    const rendering::RenderContent &input,
    const PixelBounds &bounds,
    double renderScale,
    std::array<int32_t, 2> anchor,
    VkFormat format
) {
    Image *inputImage = image(input.surface);
    if (!inputImage || bounds.width < 1 || bounds.height < 1) {
        return nullptr;
    }
    VkPipeline pipeline = pipelines.sourcePipeline(format);
    if (pipeline == VK_NULL_HANDLE) {
        return nullptr;
    }

    BlurSourceUniforms uniforms;
    inputRegion(input, renderScale, uniforms.input);
    uniforms.anchor = anchor;
    uniforms.targetOrigin = {bounds.x, bounds.y};
    uniforms.targetSize = {bounds.width, bounds.height};
    const BufferAllocation uniformData = upload(context, &uniforms, sizeof(uniforms));
    if (!uniformData) {
        return nullptr;
    }

    const SurfaceRef surface = context.acquire(
        static_cast<size_t>(bounds.width + rendering::kBlurSourceMargin),
        static_cast<size_t>(bounds.height + rendering::kBlurSourceMargin),
        format,
        TextureUsage::RenderTarget | TextureUsage::ShaderRead
    );
    if (!surface) {
        return nullptr;
    }

    const VkFilter filter = context.device.capabilities().supportsLinearFiltering(inputImage->format())
        ? VK_FILTER_LINEAR
        : VK_FILTER_NEAREST;
    const VkSampler sampler = context.device.sampler(filter, filter, VK_SAMPLER_MIPMAP_MODE_NEAREST, true);
    const VkDescriptorSet set = context.descriptors.allocate(pipelines.sourceLayout(), {
        DescriptorBinding::combinedImageSampler(0, inputImage->view(), sampler),
        DescriptorBinding::storageBuffer(1, uniformData),
    });
    if (set == VK_NULL_HANDLE) {
        context.release(surface);
        return nullptr;
    }

    VkPipelineLayout pipeLayout = pipelines.sourcePipelineLayout();
    const void *inputRoot = inputImage->root();
    const size_t operation = context.encoder.beginDraw({
        surface,
        rendering::LoadAction::clear,
        rendering::StoreAction::store,
        {0, 0, 0, 0},
        static_cast<uint32_t>(bounds.width),
        static_cast<uint32_t>(bounds.height),
        true,
        0,
        0,
        static_cast<uint32_t>(rendering::kBlurSourceMargin) + 1u,
    });
    context.encoder.addDraw(operation, {input.surface}, [pipeline, pipeLayout, set, inputRoot](
        VkCommandBuffer cmd,
        const DrawTarget &,
        AuditRecord *audit
    ) {
        if (audit) {
            audit->reads.push_back(inputRoot);
        }
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeLayout, 0, 1, &set, 0, nullptr);
        vkCmdDraw(cmd, 4, 1, 0, 0);
    });
    context.encoder.endDraw(operation);
    return surface;
}

SurfaceRef drawBlur(BlurPipelines &pipelines, BlurContext &context, const rendering::BlurDraw &blur, std::string &failure) {
    const VkFormat destinationFormat = imageFormat(blur.destinationFormat, context.device.capabilities());
    const VkFormat levelFormat = imageFormat(blur.levelFormat, context.device.capabilities());
    const PixelBounds &bounds = blur.destinationBounds;
    if (!image(blur.source) ||
        destinationFormat == VK_FORMAT_UNDEFINED ||
        levelFormat == VK_FORMAT_UNDEFINED ||
        bounds.width < 1 ||
        bounds.height < 1) {
        failure = "a resource is missing";
        return nullptr;
    }
    BlurSequenceEncoder encoder(
        pipelines,
        context,
        blur.sequence,
        TrackedSurface{blur.source, blur.sourceBounds, true},
        bounds,
        destinationFormat,
        levelFormat,
        blur.color
    );
    if (!encoder.encode(failure, blur.mayReuseSource)) {
        return nullptr;
    }
    return encoder.takeDestination();
}

bool encodeBlurBatchStage(
    BlurPipelines &pipelines,
    BlurContext &context,
    const SurfaceRef &readSurface,
    const SurfaceRef &writeSurface,
    std::span<const BatchedBlurStageItem> items,
    std::string &failure
) {
    Image *readImage = image(readSurface);
    Image *writeImage = image(writeSurface);
    if (!readImage || !writeImage || items.empty()) {
        failure = "a resource is missing";
        return false;
    }
    const int32_t readAllocW = static_cast<int32_t>(readImage->width());
    const int32_t readAllocH = static_cast<int32_t>(readImage->height());
    const int32_t writeAllocW = static_cast<int32_t>(writeImage->width());
    const int32_t writeAllocH = static_cast<int32_t>(writeImage->height());
    const TrackedSurface target{writeSurface, {0, 0, writeAllocW, writeAllocH}, false};

    std::vector<PassDraw> draws;
    for (const BatchedBlurStageItem &entry : items) {
        if (!entry.pass) {
            failure = "missing blur pass";
            return false;
        }
        const BlurPass &pass = *entry.pass;
        const std::optional<uint32_t> fragIndex = blurFragmentIndex(pass);
        VkPipeline pipeline = fragIndex
            ? pipelines.pipeline(*fragIndex, writeImage->format())
            : VK_NULL_HANDLE;
        if (pipeline == VK_NULL_HANDLE) {
            failure = "a render-form blur pipeline is missing";
            return false;
        }
        const auto &vp = entry.writeViewport;
        if (vp[2] == 0 ||
            vp[3] == 0 ||
            vp[0] + vp[2] > writeImage->width() ||
            vp[1] + vp[3] > writeImage->height()) {
            failure = "a batched blur viewport is out of bounds";
            return false;
        }
        BlurFragmentUniforms uniforms;
        if (pass.kind == BlurPassKind::singlePassBlur) {
            const float tx = 1.0f / static_cast<float>(readAllocW);
            const float ty = 1.0f / static_cast<float>(readAllocH);
            for (size_t index = 0; index < 4; ++index) {
                uniforms.offset[2 * index] = pass.offsets[2 * index] * tx;
                uniforms.offset[2 * index + 1] = pass.offsets[2 * index + 1] * ty;
            }
            uniforms.weight[0] = pass.weights[0];
            uniforms.divide = pass.divides ? 1.0f : 0.0f;
        } else {
            const auto arguments = rendering::blurRenderUniforms(pass, readAllocW, readAllocH);
            uniforms.offset = arguments.offsets;
            uniforms.weight = arguments.weights;
            uniforms.divide = arguments.divide;
            uniforms.pairCount = arguments.pairCount;
            uniforms.hasCenter = arguments.hasCenter;
        }

        PassDraw *group = nullptr;
        for (PassDraw &candidate : draws) {
            if (candidate.pipeline == pipeline &&
                std::memcmp(&candidate.uniforms, &uniforms, sizeof(uniforms)) == 0) {
                group = &candidate;
                break;
            }
        }
        if (!group) {
            draws.push_back(PassDraw{pipeline, {}, {}, uniforms});
            group = &draws.back();
        }

        const PixelBounds writeBounds =
            pass.target == BlurPassTarget::destination ? pass.destinationBounds : pass.levelSurfaceBounds;
        const float rectShiftX = static_cast<float>(vp[0]) - static_cast<float>(writeBounds.x);
        const float rectShiftY = static_cast<float>(vp[1]) - static_cast<float>(writeBounds.y);
        const float texShiftX = static_cast<float>(entry.readOrigin[0]);
        const float texShiftY = static_cast<float>(entry.readOrigin[1]);
        const std::array<float, 4> minTexcoord = {
            texShiftX + 0.5f,
            texShiftY + 0.5f,
            texShiftX + 0.5f,
            texShiftY + 0.5f,
        };
        const Scissor scissor = vp;
        for (const auto &quad : rendering::blurPassQuads(pass)) {
            const std::array<float, 4> placedRect = {
                quad.rect[0] + rectShiftX,
                quad.rect[1] + rectShiftY,
                quad.rect[2] + rectShiftX,
                quad.rect[3] + rectShiftY,
            };
            const std::array<float, 4> placedTexcoords = {
                quad.texcoords[0] + texShiftX,
                quad.texcoords[1] + texShiftY,
                quad.texcoords[2] + texShiftX,
                quad.texcoords[3] + texShiftY,
            };
            appendQuad(group->vertices, placedRect, placedTexcoords, minTexcoord);
            group->scissors.push_back(scissor);
        }
    }

    BlurVertexUniforms vertexUniforms;
    vertexUniforms.projection = surfaceProjection(target);
    vertexUniforms.textureScale = {
        1.0f / static_cast<float>(readAllocW),
        1.0f / static_cast<float>(readAllocH),
    };
    vertexUniforms.sourceTextureScale = vertexUniforms.textureScale;
    const BufferAllocation vertexUniformData = upload(context, &vertexUniforms, sizeof(vertexUniforms));
    if (!vertexUniformData) {
        failure = "upload memory is exhausted";
        return false;
    }

    const VkFilter readFilter = context.device.capabilities().supportsLinearFiltering(readImage->format())
        ? VK_FILTER_LINEAR
        : VK_FILTER_NEAREST;
    const VkSampler linearSampler = context.device.sampler(
        readFilter,
        readFilter,
        VK_SAMPLER_MIPMAP_MODE_NEAREST,
        true
    );
    const VkSampler nearestSampler = context.device.sampler(
        VK_FILTER_NEAREST,
        VK_FILTER_NEAREST,
        VK_SAMPLER_MIPMAP_MODE_NEAREST,
        true
    );

    struct Encoded {
        VkPipeline pipeline = VK_NULL_HANDLE;
        VkDescriptorSet set = VK_NULL_HANDLE;
        std::vector<Scissor> scissors;
        uint32_t quads = 0;
    };
    std::vector<Encoded> encoded;
    encoded.reserve(draws.size());
    for (const PassDraw &draw : draws) {
        if (draw.vertices.empty()) {
            continue;
        }
        const BufferAllocation vertexData = upload(
            context,
            draw.vertices.data(),
            draw.vertices.size() * sizeof(BlurVertex)
        );
        const BufferAllocation fragmentData = upload(context, &draw.uniforms, sizeof(draw.uniforms));
        if (!vertexData || !fragmentData) {
            failure = "upload memory is exhausted";
            return false;
        }
        const VkDescriptorSet set = context.descriptors.allocate(pipelines.passLayout(), {
            DescriptorBinding::combinedImageSampler(0, readImage->view(), linearSampler),
            DescriptorBinding::combinedImageSampler(1, readImage->view(), nearestSampler),
            DescriptorBinding::storageBuffer(2, vertexData),
            DescriptorBinding::storageBuffer(3, vertexUniformData),
            DescriptorBinding::storageBuffer(4, fragmentData),
        });
        if (set == VK_NULL_HANDLE) {
            failure = "descriptor memory is exhausted";
            return false;
        }
        Encoded item;
        item.pipeline = draw.pipeline;
        item.set = set;
        item.scissors = draw.scissors;
        item.quads = static_cast<uint32_t>(draw.vertices.size() / 6);
        encoded.push_back(std::move(item));
    }

    const size_t operation = context.encoder.beginDraw({
        writeSurface,
        rendering::LoadAction::clear,
        rendering::StoreAction::store,
        {0, 0, 0, 0},
    });
    VkPipelineLayout pipeLayout = pipelines.passPipelineLayout();
    const void *readRoot = readImage->root();
    for (Encoded &item : encoded) {
        context.encoder.addDraw(operation, {readSurface}, [item = std::move(item), pipeLayout, readRoot](
            VkCommandBuffer cmd,
            const DrawTarget &drawTarget,
            AuditRecord *audit
        ) {
            if (audit) {
                audit->reads.push_back(readRoot);
            }
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, item.pipeline);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeLayout, 0, 1, &item.set, 0, nullptr);
            for (uint32_t quad = 0; quad < item.quads; ++quad) {
                const Scissor &scissor = item.scissors[quad];
                if (scissor[2] == 0 || scissor[3] == 0) {
                    continue;
                }
                VkRect2D vkScissor{};
                vkScissor.offset = {static_cast<int32_t>(scissor[0]), static_cast<int32_t>(scissor[1])};
                vkScissor.extent = {scissor[2], scissor[3]};
                vkCmdSetScissor(cmd, 0, 1, &vkScissor);
                vkCmdDraw(cmd, 6, 1, 6 * quad, 0);
            }
            if (drawTarget.image) {
                VkRect2D fullScissor{{0, 0}, {drawTarget.image->width(), drawTarget.image->height()}};
                vkCmdSetScissor(cmd, 0, 1, &fullScissor);
            }
        });
    }
    context.encoder.endDraw(operation);
    return true;
}

} // namespace ipr::vulkan
