//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGPU/Filters/BlurPassEncoder.h"
#include "Rendering/GaussianBlurRender.h"
#include "WebGPU/Filters/FilterPipelines.h"
#include "WebGPU/PixelFormat.h"
#include "WebGPU/ShaderSources.h"
#include "WebGPU/Texture.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <memory>
#include <optional>
#include <tuple>
#include <type_traits>
#include <vector>

namespace ipr::webgpu {

using rendering::BlurPass;
using rendering::PixelBounds;
using rendering::BlurPassKind;
using rendering::BlurPassSequence;
using rendering::BlurPassTarget;
using rendering::SurfaceRef;

namespace {

// `Shaders/Blur.wgsl`'s structures in WGSL's storage layout.
struct BlurVertex {
    std::array<float, 2> position{};
    std::array<float, 2> texcoord{};
    std::array<float, 2> sourceTexcoord{};
};
static_assert(sizeof(BlurVertex) == 24, "WGSL's storage layout of BlurVertex");

struct BlurVertexUniforms {
    std::array<float, 4> projection{};
    std::array<float, 2> textureScale{};
    std::array<float, 2> sourceTextureScale{};
};
static_assert(sizeof(BlurVertexUniforms) == 32, "WGSL's storage layout of BlurVertexUniforms");

struct BlurFragmentUniforms {
    std::array<float, 16> offset{};
    std::array<float, 8> weight{};
    std::array<float, 4> color{};
    float divide = 0;
    float edrScale = 1;
    int32_t pairCount = 0;
    int32_t hasCenter = 0;
};
static_assert(sizeof(BlurFragmentUniforms) == 128, "WGSL's storage layout of BlurFragmentUniforms");

struct BlurSourceUniforms {
    InputRegionData input;
    std::array<int32_t, 2> anchor{};
    std::array<int32_t, 2> targetOrigin{};
    std::array<int32_t, 2> targetSize{};
    std::array<int32_t, 2> padding{};
};
static_assert(sizeof(BlurSourceUniforms) == 80, "WGSL's storage layout of BlurSourceUniforms");

constexpr int kSourceLevel = -1;

/// A storage allocation holding `bytes`; empty when the arena has no memory.
UploadAllocation upload(BlurContext &context, const void *bytes, size_t size) {
    const UploadAllocation allocation = context.uploads.allocate((size + 15) & ~size_t{15}, context.capabilities.minStorageBufferOffsetAlignment);
    if (allocation) {
        std::memset(allocation.bytes, 0, allocation.size);
        std::memcpy(allocation.bytes, bytes, size);
    }
    return allocation;
}

UploadAllocation uploadVertices(BlurContext &context, const void *bytes, size_t size) {
    const UploadAllocation allocation = context.uploads.allocate((size + 3) & ~size_t{3}, 4);
    if (allocation) {
        std::memset(allocation.bytes, 0, allocation.size);
        std::memcpy(allocation.bytes, bytes, size);
    }
    return allocation;
}

WGPUBindGroupEntry staticBufferEntry(uint32_t binding, const UploadAllocation &allocation) {
    WGPUBindGroupEntry entry = WGPU_BIND_GROUP_ENTRY_INIT;
    entry.binding = binding;
    entry.buffer = allocation.buffer;
    entry.offset = 0;
    entry.size = allocation.size;
    return entry;
}

/// A surface of the blur as the sequence tracks it (Metal's `TrackedSurface`): its surface, its bounds and
/// whether anything has been drawn into it.
struct TrackedSurface {
    SurfaceRef surface;
    PixelBounds bounds;
    bool drawn = false;

    Texture *texture() const { return webgpu::texture(surface); }
    int32_t allocatedWidth() const { return texture() ? static_cast<int32_t>(texture()->width()) : 0; }
    int32_t allocatedHeight() const { return texture() ? static_cast<int32_t>(texture()->height()) : 0; }
};

/// The projection of `surface` as (m0, m5, m12, m13): Metal's `surfaceProjection`. WebGPU's clip space and
/// framebuffer coordinates have Metal's orientation.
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

/// A scissor on a texture: x, y, width, height.
using Scissor = std::array<uint32_t, 4>;

/// One draw of a render pass (Metal's `RenderDraw`): a pipeline, its quads (four vertices each, each under
/// its scissor when given) and its fragment arguments.
struct PassDraw {
    WGPURenderPipeline pipeline = nullptr;
    std::vector<BlurVertex> vertices;
    std::vector<Scissor> scissors;
    BlurFragmentUniforms uniforms;
};

/// Executes one `BlurPassSequence` in the render form (Metal's `BlurSequenceEncoder`, whose compute
/// dispatches have no counterpart here: `blurCapabilities` reports the render form).
class BlurSequenceEncoder {
public:
    BlurSequenceEncoder(
        BlurPipelines &pipelines,
        BlurContext &context,
        const BlurPassSequence &sequence,
        TrackedSurface source,
        PixelBounds destinationBounds,
        WGPUTextureFormat destinationFormat,
        WGPUTextureFormat levelFormat,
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

    bool encode(std::string &failure, bool mayReuseSource) {
        if (!source_.texture() || destinationFormat_ == WGPUTextureFormat_Undefined ||
            destination_.bounds.width < 1 || destination_.bounds.height < 1) {
            failure = "a resource is missing";
            return false;
        }
        if (!supported(failure)) {
            return false;
        }
        size_t first = 0;
        if (mayReuseSource && !sequence_.passes.empty() && canReadSourceLevel(sequence_.passes.front())) {
            const auto &copy = sequence_.passes.front();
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
            // Nothing reached the destination (an empty sequence): it is transparent.
            context_.encoder.endDraw(context_.encoder.beginDraw(
                {destination_.surface, rendering::LoadAction::clear, rendering::StoreAction::store, {0, 0, 0, 0}}
            ));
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
    WGPUTextureFormat destinationFormat_ = WGPUTextureFormat_Undefined;
    WGPUTextureFormat levelFormat_ = WGPUTextureFormat_Undefined;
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

    /// Whether every pass and the upsample are executable in the render form, checked before anything is
    /// recorded (Metal's `supported`, less the compute passes, which this form never receives).
    bool supported(std::string &failure) const {
        for (const BlurPass &pass : sequence_.passes) {
            switch (pass.kind) {
                case BlurPassKind::sourceToLinear:
                case BlurPassKind::linearToSRGB:
                case BlurPassKind::colorMatrix:
                    failure = "the blur's colour matrix and linear conversions are not supported";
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
            if (!ported || (keptSource && !upsample.bindsKeptSource) || upsample.drawsSurround || upsample.reinterpretsRead ||
                upsample.blends != resolvesField) {
                failure = "the blur's upsample function is not supported";
                return false;
            }
        }
        return true;
    }

    // A full, one-to-one copy with a transparent border has the same texels as the color
    // filter's output. Both logical extents and allocation sizes must also agree so all
    // subsequent normalized blur coordinates sample the same texel centers.
    bool canReadSourceLevel(const BlurPass &copy) const {
        const auto &bounds = copy.levelSurfaceBounds;
        const auto &source = source_.bounds;
        if (copy.kind != BlurPassKind::copy || copy.target != BlurPassTarget::level ||
            copy.readLevel != kSourceLevel || copy.edges != rendering::BlurEdgeTreatment::clear ||
            !copy.clearsOnAttach || !copy.shape || copy.shape->size() != 1 || copy.shape->front() != source ||
            copy.readSurfaceBounds != source || bounds != source || copy.samplingScaleX != 1 ||
            copy.samplingScaleY != 1 || source_.texture()->format() != WGPUTextureFormat_BGRA8Unorm ||
            levelFormat_ != WGPUTextureFormat_BGRA8Unorm) {
            return false;
        }
        const auto &size = source_.surface->description();
        if (size.requestedWidth != static_cast<size_t>(bounds.width) ||
            size.requestedHeight != static_cast<size_t>(bounds.height) ||
            size.allocatedWidth != rendering::pooledTextureDimension(size.requestedWidth) ||
            size.allocatedHeight != rendering::pooledTextureDimension(size.requestedHeight)) {
            return false;
        }
        // Later ping-pong passes may overwrite this level. No subsequent pass may read the
        // original source, including an upsample which keeps it as a second texture.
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
        const bool fits = level.texture() && bounds.width >= 1 && bounds.height >= 1 &&
            bounds.width <= level.allocatedWidth() && bounds.height <= level.allocatedHeight() &&
            curArea <= reqArea * 2;
        if (!fits) {
            if (level.surface) {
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
        if (!read->texture()) {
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

    /// The entry point of a render-form pass (Metal's `renderFormFragment`, the float family).
    static const char *fragment(const BlurPass &pass) {
        switch (rendering::blurRenderFragment(pass)) {
            case rendering::BlurRenderFragment::sample:
                return "blurSampleFragment";
            case rendering::BlurRenderFragment::boxDownsampleByFour:
                return "blurDownsample4Fragment";
            case rendering::BlurRenderFragment::boxDownsampleByEight:
                return "blurDownsample8Fragment";
            case rendering::BlurRenderFragment::separableBlur:
                return "blurSeparableFragment";
            case rendering::BlurRenderFragment::singlePassBlur:
                return "singlePassBlurFragment";
            case rendering::BlurRenderFragment::unsupported:
                return nullptr;
        }
        return nullptr;
    }

    bool encodeRenderFormPass(const BlurPass &pass, const TrackedSurface &read, TrackedSurface &target, std::string &failure) {
        const char *entry = fragment(pass);
        WGPURenderPipeline main = entry ? pipelines_.pipeline(entry, target.texture()->format()) : nullptr;
        if (!main) {
            failure = "a render-form blur pipeline is missing";
            return false;
        }
        const bool clears = pass.target == BlurPassTarget::level ? pass.clearsOnAttach : !target.drawn;
        std::vector<PassDraw> draws;
        // A transparent attachment clear already covers the band outside the blur.
        if (pass.edges == rendering::BlurEdgeTreatment::replicate ||
            (pass.edges == rendering::BlurEdgeTreatment::clear && !clears)) {
            const bool replicate = pass.edges == rendering::BlurEdgeTreatment::replicate;
            PassDraw edges;
            edges.pipeline = pipelines_.pipeline(replicate ? "blurSampleFragment" : "blurClearEdgeFragment", target.texture()->format());
            if (!edges.pipeline) {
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
            // Single-pass 4-tap blur uniforms: normalized offsets and shared tap weight in weight[0].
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
        return encodeRenderPass(target, read, nullptr, std::move(draws), clears, failure);
    }

    /// The scissor of a clip rectangle on the destination's texture (Metal's `destinationScissor`).
    Scissor destinationScissor(const PixelBounds &rect) const {
        const PixelBounds &bounds = destination_.bounds;
        const int64_t width = destination_.allocatedWidth();
        const int64_t height = destination_.allocatedHeight();
        const int64_t x0 = std::clamp<int64_t>(int64_t(rect.x) - bounds.x, 0, width);
        const int64_t y0 = std::clamp<int64_t>(int64_t(rect.y) - bounds.y, 0, height);
        const int64_t x1 = std::clamp<int64_t>(int64_t(rect.x) + rect.width - bounds.x, 0, width);
        const int64_t y1 = std::clamp<int64_t>(int64_t(rect.y) + rect.height - bounds.y, 0, height);
        return {uint32_t(x0), uint32_t(y0), uint32_t(std::max<int64_t>(x1 - x0, 0)), uint32_t(std::max<int64_t>(y1 - y0, 0))};
    }

    bool encodeUpsample(const rendering::BlurUpsample &upsample, std::string &failure) {
        TrackedSurface *read = surfaceAt(upsample.readLevel);
        if (!read->texture()) {
            failure = "the upsample reads a level that was not written";
            return false;
        }
        if (!ensureDestination(failure)) {
            return false;
        }
        using Function = rendering::BlurUpsampleFunction;
        const bool keptSource = upsample.function == Function::keptSourceMask;
        const char *entry = "blurSampleFragment";
        if (keptSource) {
            entry = "blurKeptSourceUpsampleFragment";
        } else if (upsample.function == Function::asGiven && upsample.composite == rendering::BlurCompositeFunction::colorTimesSourceAlpha) {
            entry = "blurShadowUpsampleFragment";
        } else if (upsample.function == Function::fieldResolve) {
            entry = "blurFieldResolveFragment";
        } else if (upsample.function == Function::unpremultipliedSource) {
            entry = "blurUnpremultipliedUpsampleFragment";
        }
        PassDraw draw;
        draw.pipeline = pipelines_.pipeline(entry, destination_.texture()->format(), upsample.blends);
        if (!draw.pipeline) {
            failure = "the upsample's pipeline is missing";
            return false;
        }
        for (const PixelBounds &rect : upsample.scissors) {
            draw.scissors.push_back(destinationScissor(rect));
            appendQuad(draw.vertices, upsample.quad, upsample.texcoords, keptSource ? upsample.keptSourceTexcoords : std::array<float, 4>{});
        }
        draw.uniforms.color = color_;
        std::vector<PassDraw> draws;
        draws.push_back(std::move(draw));
        return encodeRenderPass(destination_, *read, keptSource ? &source_ : nullptr, std::move(draws), !destination_.drawn, failure);
    }

    /// One render pass into `target` encoding `draws` in order, with `read` on unit 0 and `kept` on unit 1
    /// (nearest) when given (Metal's `encodeRenderDraws`).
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
        vertexUniforms.textureScale = {1.0f / static_cast<float>(read.allocatedWidth()), 1.0f / static_cast<float>(read.allocatedHeight())};
        vertexUniforms.sourceTextureScale = {
            1.0f / static_cast<float>(second.allocatedWidth()),
            1.0f / static_cast<float>(second.allocatedHeight())
        };
        const UploadAllocation vertexUniformData = upload(context_, &vertexUniforms, sizeof(vertexUniforms));
        if (!vertexUniformData) {
            failure = "upload memory is exhausted";
            return false;
        }
        struct Encoded {
            WGPURenderPipeline pipeline = nullptr;
            std::shared_ptr<BindGroupHandle> bindGroup;
            WGPUBuffer vertexBuffer = nullptr;
            uint64_t vertexOffset = 0;
            uint64_t vertexSize = 0;
            uint32_t dynamicOffsets[2]{};
            std::vector<Scissor> scissors;
            uint32_t quads = 0;
        };
        std::vector<Encoded> encoded;
        for (const PassDraw &draw : draws) {
            if (draw.vertices.empty()) {
                continue;
            }
            const UploadAllocation vertexData = uploadVertices(context_, draw.vertices.data(), draw.vertices.size() * sizeof(BlurVertex));
            const UploadAllocation fragmentData = upload(context_, &draw.uniforms, sizeof(draw.uniforms));
            if (!vertexData || !fragmentData) {
                failure = "upload memory is exhausted";
                return false;
            }
            BindGroupKey key;
            key.layout = reinterpret_cast<uintptr_t>(pipelines_.passLayout());
            key.words[0] = read.texture()->id();
            key.words[1] = second.texture()->id();
            key.words[2] = vertexUniformData.bufferId;
            key.words[3] = vertexUniformData.size;
            key.words[4] = fragmentData.bufferId;
            key.words[5] = fragmentData.size;
            Encoded item;
            item.pipeline = draw.pipeline;
            item.bindGroup = pipelines_.bindGroups().get(
                pipelines_.device(),
                pipelines_.passLayout(),
                key,
                [&](WGPUBindGroupEntry (&entries)[10]) -> size_t {
                    for (uint32_t index = 0; index < 4; ++index) {
                        entries[index] = WGPU_BIND_GROUP_ENTRY_INIT;
                        entries[index].binding = index;
                    }
                    entries[0].textureView = read.texture()->view();
                    entries[1].textureView = second.texture()->view();
                    entries[2].sampler = pipelines_.linearSampler();
                    entries[3].sampler = pipelines_.nearestSampler();
                    entries[4] = staticBufferEntry(5, vertexUniformData);
                    entries[5] = staticBufferEntry(6, fragmentData);
                    return 6;
                }
            );
            if (!item.bindGroup) {
                failure = "a blur bind group could not be created";
                return false;
            }
            item.vertexBuffer = vertexData.buffer;
            item.vertexOffset = vertexData.offset;
            item.vertexSize = vertexData.size;
            item.dynamicOffsets[0] = static_cast<uint32_t>(vertexUniformData.offset);
            item.dynamicOffsets[1] = static_cast<uint32_t>(fragmentData.offset);
            item.scissors = draw.scissors;
            item.quads = static_cast<uint32_t>(draw.vertices.size() / 6);
            encoded.push_back(std::move(item));
        }
        FrameEncoder &encoder = context_.encoder;
        const size_t operation = encoder.beginDraw({
            target.surface,
            clears ? rendering::LoadAction::clear : rendering::LoadAction::load,
            rendering::StoreAction::store,
            {0, 0, 0, 0},
        });
        const SurfaceRef keptSurface = kept ? kept->surface : nullptr;
        for (Encoded &item : encoded) {
            encoder.addDraw(operation, {read.surface, keptSurface}, [item](WGPURenderPassEncoder pass, const DrawTarget &drawTarget) {
                wgpuRenderPassEncoderSetPipeline(pass, item.pipeline);
                wgpuRenderPassEncoderSetVertexBuffer(pass, 0, item.vertexBuffer, item.vertexOffset, item.vertexSize);
                wgpuRenderPassEncoderSetBindGroup(pass, 0, item.bindGroup->get(), 2, item.dynamicOffsets);
                if (item.scissors.empty()) {
                    wgpuRenderPassEncoderDraw(pass, 6 * item.quads, 1, 0, 0);
                } else {
                    for (uint32_t quad = 0; quad < item.quads; ++quad) {
                        const Scissor &scissor = item.scissors[quad];
                        if (scissor[2] == 0 || scissor[3] == 0) {
                            continue;
                        }
                        wgpuRenderPassEncoderSetScissorRect(pass, scissor[0], scissor[1], scissor[2], scissor[3]);
                        wgpuRenderPassEncoderDraw(pass, 6, 1, 6 * quad, 0);
                    }
                    if (drawTarget.texture) {
                        wgpuRenderPassEncoderSetScissorRect(pass, 0, 0, drawTarget.texture->width(), drawTarget.texture->height());
                    }
                }
            });
        }
        encoder.endDraw(operation);
        target.drawn = true;
        return true;
    }
};

} // namespace

BlurPipelines::BlurPipelines(WGPUDevice device) : device_(device) {
    const std::string code = std::string(kSamplingShader) + kBlurShader;
    WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
    source.code = {code.data(), code.size()};
    WGPUShaderModuleDescriptor shaderDescriptor = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    shaderDescriptor.nextInChain = &source.chain;
    shaderDescriptor.label = stringView("IPR blur");
    shader_ = ShaderModuleHandle(wgpuDeviceCreateShaderModule(device_, &shaderDescriptor));

    WGPUSamplerDescriptor samplerDescriptor = WGPU_SAMPLER_DESCRIPTOR_INIT;
    samplerDescriptor.addressModeU = WGPUAddressMode_ClampToEdge;
    samplerDescriptor.addressModeV = WGPUAddressMode_ClampToEdge;
    samplerDescriptor.minFilter = WGPUFilterMode_Linear;
    samplerDescriptor.magFilter = WGPUFilterMode_Linear;
    linear_ = SamplerHandle(wgpuDeviceCreateSampler(device_, &samplerDescriptor));
    samplerDescriptor.minFilter = WGPUFilterMode_Nearest;
    samplerDescriptor.magFilter = WGPUFilterMode_Nearest;
    nearest_ = SamplerHandle(wgpuDeviceCreateSampler(device_, &samplerDescriptor));

    const auto textureEntry = [](uint32_t binding) {
        WGPUBindGroupLayoutEntry entry = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
        entry.binding = binding;
        entry.visibility = WGPUShaderStage_Fragment;
        entry.texture.sampleType = WGPUTextureSampleType_Float;
        entry.texture.viewDimension = WGPUTextureViewDimension_2D;
        return entry;
    };
    const auto samplerEntry = [](uint32_t binding) {
        WGPUBindGroupLayoutEntry entry = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
        entry.binding = binding;
        entry.visibility = WGPUShaderStage_Fragment;
        entry.sampler.type = WGPUSamplerBindingType_Filtering;
        return entry;
    };
    const auto storageEntry = [](uint32_t binding, WGPUShaderStage visibility) {
        WGPUBindGroupLayoutEntry entry = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
        entry.binding = binding;
        entry.visibility = visibility;
        entry.buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
        entry.buffer.hasDynamicOffset = true;
        return entry;
    };
    const WGPUBindGroupLayoutEntry passEntries[] = {
        textureEntry(0),
        textureEntry(1),
        samplerEntry(2),
        samplerEntry(3),
        storageEntry(5, WGPUShaderStage_Vertex),
        storageEntry(6, WGPUShaderStage_Fragment),
    };
    const WGPUBindGroupLayoutEntry sourceEntries[] = {
        textureEntry(0),
        samplerEntry(2),
        storageEntry(7, WGPUShaderStage_Fragment),
    };
    for (auto [entries, count, layout, pipelineLayout] : {
             std::tuple{passEntries, size_t(6), &passLayout_, &passPipelineLayout_},
             std::tuple{sourceEntries, size_t(3), &sourceLayout_, &sourcePipelineLayout_},
         }) {
        WGPUBindGroupLayoutDescriptor layoutDescriptor = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
        layoutDescriptor.entryCount = count;
        layoutDescriptor.entries = entries;
        *layout = BindGroupLayoutHandle(wgpuDeviceCreateBindGroupLayout(device_, &layoutDescriptor));
        WGPUBindGroupLayout layouts[] = {layout->get()};
        WGPUPipelineLayoutDescriptor pipelineLayoutDescriptor = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
        pipelineLayoutDescriptor.bindGroupLayoutCount = 1;
        pipelineLayoutDescriptor.bindGroupLayouts = layouts;
        *pipelineLayout = std::remove_reference_t<decltype(*pipelineLayout)>(wgpuDeviceCreatePipelineLayout(device_, &pipelineLayoutDescriptor));
    }
}

namespace {

constexpr const char *kUnblendedBlurFragments[] = {
    "blurSampleFragment",
    "blurClearEdgeFragment",
    "singlePassBlurFragment",
    "blurDownsample4Fragment",
    "blurDownsample8Fragment",
    "blurSeparableFragment",
    "blurUnpremultipliedUpsampleFragment",
    "blurShadowUpsampleFragment",
    "blurKeptSourceUpsampleFragment",
};

template <typename Action>
bool withPipelineDescriptor(
    WGPUDevice device,
    WGPUShaderModule shader,
    WGPUPipelineLayout layout,
    const char *vertex,
    const char *fragment,
    WGPUTextureFormat format,
    bool sourceOver,
    Action &&action
) {
    if (!shader || !layout || format == WGPUTextureFormat_Undefined ||
        (sourceOver && !supportsBlending(device, format))) {
        return false;
    }
    WGPUBlendState blend = WGPU_BLEND_STATE_INIT;
    blend.color = {WGPUBlendOperation_Add, WGPUBlendFactor_One, WGPUBlendFactor_OneMinusSrcAlpha};
    blend.alpha = {WGPUBlendOperation_Add, WGPUBlendFactor_One, WGPUBlendFactor_OneMinusSrcAlpha};
    WGPUColorTargetState target = WGPU_COLOR_TARGET_STATE_INIT;
    target.format = format;
    target.blend = sourceOver ? &blend : nullptr;
    target.writeMask = WGPUColorWriteMask_All;
    WGPUFragmentState fragmentState = WGPU_FRAGMENT_STATE_INIT;
    fragmentState.module = shader;
    fragmentState.entryPoint = stringView(fragment);
    fragmentState.targetCount = 1;
    fragmentState.targets = &target;
    WGPUVertexAttribute passAttributes[3];
    for (uint32_t index = 0; index < 3; ++index) {
        passAttributes[index] = WGPU_VERTEX_ATTRIBUTE_INIT;
        passAttributes[index].shaderLocation = index;
        passAttributes[index].format = WGPUVertexFormat_Float32x2;
        passAttributes[index].offset = index * 8;
    }
    WGPUVertexBufferLayout passVertexBuffer = WGPU_VERTEX_BUFFER_LAYOUT_INIT;
    passVertexBuffer.stepMode = WGPUVertexStepMode_Vertex;
    passVertexBuffer.arrayStride = sizeof(BlurVertex);
    passVertexBuffer.attributeCount = 3;
    passVertexBuffer.attributes = passAttributes;
    const bool hasVertexBuffer = std::strcmp(vertex, "blurPassVertex") == 0;
    WGPURenderPipelineDescriptor descriptor = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
    descriptor.label = stringView(fragment);
    descriptor.layout = layout;
    descriptor.vertex.module = shader;
    descriptor.vertex.entryPoint = stringView(vertex);
    descriptor.vertex.bufferCount = hasVertexBuffer ? 1 : 0;
    descriptor.vertex.buffers = hasVertexBuffer ? &passVertexBuffer : nullptr;
    descriptor.primitive.topology =
        hasVertexBuffer ? WGPUPrimitiveTopology_TriangleList : WGPUPrimitiveTopology_TriangleStrip;
    descriptor.multisample.count = 1;
    descriptor.multisample.mask = 0xFFFFFFFF;
    descriptor.fragment = &fragmentState;
    action(descriptor);
    return true;
}

} // namespace

WGPURenderPipeline BlurPipelines::pipeline(const char *fragment, WGPUTextureFormat format, bool sourceOver) {
    const std::string key = std::string(fragment) + ":" + std::to_string(static_cast<uint32_t>(format)) + (sourceOver ? ":sov" : "");
    const auto found = pipelines_.find(key);
    if (found != pipelines_.end()) {
        return found->second.get();
    }
    WGPURenderPipeline created = nullptr;
    withPipelineDescriptor(
        device_,
        shader_.get(),
        passPipelineLayout_.get(),
        "blurPassVertex",
        fragment,
        format,
        sourceOver,
        [&](const WGPURenderPipelineDescriptor &descriptor) {
            created = wgpuDeviceCreateRenderPipeline(device_, &descriptor);
        }
    );
    if (!created) {
        return nullptr;
    }
    pipelines_.emplace(key, RenderPipelineHandle(created));
    return created;
}

WGPURenderPipeline BlurPipelines::sourcePipeline(WGPUTextureFormat format) {
    const std::string key = "blurSourceFragment:" + std::to_string(static_cast<uint32_t>(format));
    const auto found = pipelines_.find(key);
    if (found != pipelines_.end()) {
        return found->second.get();
    }
    WGPURenderPipeline created = nullptr;
    withPipelineDescriptor(
        device_,
        shader_.get(),
        sourcePipelineLayout_.get(),
        "blurSourceVertex",
        "blurSourceFragment",
        format,
        false,
        [&](const WGPURenderPipelineDescriptor &descriptor) {
            created = wgpuDeviceCreateRenderPipeline(device_, &descriptor);
        }
    );
    if (!created) {
        return nullptr;
    }
    pipelines_.emplace(key, RenderPipelineHandle(created));
    return created;
}

void BlurPipelines::prepareAsync(WGPUTextureFormat format, PipelinePreparation &preparation) {
    if (format == WGPUTextureFormat_Undefined) {
        return;
    }
    const auto enqueue = [&](WGPUPipelineLayout layout, const char *vertex, const char *fragment, bool sourceOver) {
        const std::string key = std::string(fragment) + ":" + std::to_string(static_cast<uint32_t>(format)) + (sourceOver ? ":sov" : "");
        if (pipelines_.contains(key)) {
            return;
        }
        if (!withPipelineDescriptor(
                device_,
                shader_.get(),
                layout,
                vertex,
                fragment,
                format,
                sourceOver,
                [&](const WGPURenderPipelineDescriptor &descriptor) {
                    preparation.createRenderPipeline(descriptor, [this, key](RenderPipelineHandle handle) {
                        pipelines_.try_emplace(key, std::move(handle));
                    });
                }
            )) {
            preparation.noteFailure();
        }
    };
    enqueue(sourcePipelineLayout_.get(), "blurSourceVertex", "blurSourceFragment", false);
    for (const char *fragment : kUnblendedBlurFragments) {
        enqueue(passPipelineLayout_.get(), "blurPassVertex", fragment, false);
    }
    if (format == WGPUTextureFormat_RGBA16Float && supportsBlending(device_, format)) {
        enqueue(passPipelineLayout_.get(), "blurPassVertex", "blurFieldResolveFragment", true);
    }
}

SurfaceRef prepareBlurSource(
    BlurPipelines &pipelines,
    BlurContext &context,
    const rendering::RenderContent &input,
    const PixelBounds &bounds,
    double renderScale,
    std::array<int32_t, 2> anchor,
    WGPUTextureFormat format
) {
    Texture *inputTexture = texture(input.surface);
    if (!inputTexture || bounds.width < 1 || bounds.height < 1) {
        return nullptr;
    }
    WGPURenderPipeline pipeline = pipelines.sourcePipeline(format);
    if (!pipeline) {
        return nullptr;
    }
    BlurSourceUniforms uniforms;
    inputRegion(input, renderScale, uniforms.input);
    uniforms.anchor = anchor;
    uniforms.targetOrigin = {bounds.x, bounds.y};
    uniforms.targetSize = {bounds.width, bounds.height};
    const UploadAllocation uniformData = upload(context, &uniforms, sizeof(uniforms));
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
    BindGroupKey key;
    key.layout = reinterpret_cast<uintptr_t>(pipelines.sourceLayout());
    key.words[0] = inputTexture->id();
    key.words[1] = uniformData.bufferId;
    key.words[2] = uniformData.size;
    auto bindGroup = pipelines.bindGroups().get(
        pipelines.device(),
        pipelines.sourceLayout(),
        key,
        [&](WGPUBindGroupEntry (&entries)[10]) -> size_t {
            for (size_t index = 0; index < 2; ++index) {
                entries[index] = WGPU_BIND_GROUP_ENTRY_INIT;
            }
            entries[0].binding = 0;
            entries[0].textureView = inputTexture->view();
            entries[1].binding = 2;
            entries[1].sampler = pipelines.linearSampler();
            entries[2] = staticBufferEntry(7, uniformData);
            return 3;
        }
    );
    if (!bindGroup) {
        context.release(surface);
        return nullptr;
    }
    const uint32_t dynamicOffset = static_cast<uint32_t>(uniformData.offset);
    const size_t operation = context.encoder.beginDraw({surface, rendering::LoadAction::clear, rendering::StoreAction::store, {0, 0, 0, 0}});
    context.encoder.addDraw(operation, {input.surface}, [pipeline, bindGroup, dynamicOffset](WGPURenderPassEncoder pass, const DrawTarget &) {
        wgpuRenderPassEncoderSetPipeline(pass, pipeline);
        wgpuRenderPassEncoderSetBindGroup(pass, 0, bindGroup->get(), 1, &dynamicOffset);
        wgpuRenderPassEncoderDraw(pass, 4, 1, 0, 0);
    });
    context.encoder.endDraw(operation);
    return surface;
}

SurfaceRef drawBlur(BlurPipelines &pipelines, BlurContext &context, const rendering::BlurDraw &blur, std::string &failure) {
    const WGPUTextureFormat destinationFormat = textureFormat(blur.destinationFormat, context.capabilities);
    const WGPUTextureFormat levelFormat = textureFormat(blur.levelFormat, context.capabilities);
    const PixelBounds &bounds = blur.destinationBounds;
    if (!texture(blur.source) || destinationFormat == WGPUTextureFormat_Undefined || levelFormat == WGPUTextureFormat_Undefined ||
        bounds.width < 1 || bounds.height < 1) {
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
    Texture *readTexture = texture(readSurface);
    Texture *writeTexture = texture(writeSurface);
    if (!readTexture || !writeTexture || items.empty()) {
        failure = "a resource is missing";
        return false;
    }
    const int32_t readAllocW = static_cast<int32_t>(readTexture->width());
    const int32_t readAllocH = static_cast<int32_t>(readTexture->height());
    const int32_t writeAllocW = static_cast<int32_t>(writeTexture->width());
    const int32_t writeAllocH = static_cast<int32_t>(writeTexture->height());
    const TrackedSurface target{writeSurface, {0, 0, writeAllocW, writeAllocH}, false};
    const auto fragmentForPass = [](const BlurPass &pass) -> const char * {
        switch (rendering::blurRenderFragment(pass)) {
            case rendering::BlurRenderFragment::sample:
                return "blurSampleFragment";
            case rendering::BlurRenderFragment::boxDownsampleByFour:
                return "blurDownsample4Fragment";
            case rendering::BlurRenderFragment::boxDownsampleByEight:
                return "blurDownsample8Fragment";
            case rendering::BlurRenderFragment::separableBlur:
                return "blurSeparableFragment";
            case rendering::BlurRenderFragment::singlePassBlur:
                return "singlePassBlurFragment";
            case rendering::BlurRenderFragment::unsupported:
                return nullptr;
        }
        return nullptr;
    };

    std::vector<PassDraw> draws;
    for (const BatchedBlurStageItem &entry : items) {
        if (!entry.pass) {
            failure = "missing blur pass";
            return false;
        }
        const BlurPass &pass = *entry.pass;
        const char *name = fragmentForPass(pass);
        WGPURenderPipeline pipeline = name ? pipelines.pipeline(name, writeTexture->format()) : nullptr;
        if (!pipeline) {
            failure = "a render-form blur pipeline is missing";
            return false;
        }
        const auto &vp = entry.writeViewport;
        if (vp[2] == 0 || vp[3] == 0 || vp[0] + vp[2] > writeTexture->width() ||
            vp[1] + vp[3] > writeTexture->height()) {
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

        // Coalesce items with identical pipeline and uniforms into one draw batch.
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
    vertexUniforms.textureScale = {1.0f / static_cast<float>(readAllocW), 1.0f / static_cast<float>(readAllocH)};
    vertexUniforms.sourceTextureScale = vertexUniforms.textureScale;
    const UploadAllocation vertexUniformData = upload(context, &vertexUniforms, sizeof(vertexUniforms));
    if (!vertexUniformData) {
        failure = "upload memory is exhausted";
        return false;
    }
    struct Encoded {
        WGPURenderPipeline pipeline = nullptr;
        std::shared_ptr<BindGroupHandle> bindGroup;
        WGPUBuffer vertexBuffer = nullptr;
        uint64_t vertexOffset = 0;
        uint64_t vertexSize = 0;
        uint32_t dynamicOffsets[2]{};
        std::vector<Scissor> scissors;
        uint32_t quads = 0;
    };
    std::vector<Encoded> encoded;
    encoded.reserve(draws.size());
    for (const PassDraw &draw : draws) {
        if (draw.vertices.empty()) {
            continue;
        }
        const UploadAllocation vertexData = uploadVertices(context, draw.vertices.data(), draw.vertices.size() * sizeof(BlurVertex));
        const UploadAllocation fragmentData = upload(context, &draw.uniforms, sizeof(draw.uniforms));
        if (!vertexData || !fragmentData) {
            failure = "upload memory is exhausted";
            return false;
        }
        BindGroupKey key;
        key.layout = reinterpret_cast<uintptr_t>(pipelines.passLayout());
        key.words[0] = readTexture->id();
        key.words[1] = readTexture->id();
        key.words[2] = vertexUniformData.bufferId;
        key.words[3] = vertexUniformData.size;
        key.words[4] = fragmentData.bufferId;
        key.words[5] = fragmentData.size;
        Encoded item;
        item.pipeline = draw.pipeline;
        item.bindGroup = pipelines.bindGroups().get(
            pipelines.device(),
            pipelines.passLayout(),
            key,
            [&](WGPUBindGroupEntry (&entries)[10]) -> size_t {
                for (uint32_t index = 0; index < 4; ++index) {
                    entries[index] = WGPU_BIND_GROUP_ENTRY_INIT;
                    entries[index].binding = index;
                }
                entries[0].textureView = readTexture->view();
                entries[1].textureView = readTexture->view();
                entries[2].sampler = pipelines.linearSampler();
                entries[3].sampler = pipelines.nearestSampler();
                entries[4] = staticBufferEntry(5, vertexUniformData);
                entries[5] = staticBufferEntry(6, fragmentData);
                return 6;
            }
        );
        if (!item.bindGroup) {
            failure = "a blur bind group could not be created";
            return false;
        }
        item.vertexBuffer = vertexData.buffer;
        item.vertexOffset = vertexData.offset;
        item.vertexSize = vertexData.size;
        item.dynamicOffsets[0] = static_cast<uint32_t>(vertexUniformData.offset);
        item.dynamicOffsets[1] = static_cast<uint32_t>(fragmentData.offset);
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
    for (Encoded &item : encoded) {
        context.encoder.addDraw(operation, {readSurface}, [item = std::move(item)](WGPURenderPassEncoder pass, const DrawTarget &drawTarget) {
            wgpuRenderPassEncoderSetPipeline(pass, item.pipeline);
            wgpuRenderPassEncoderSetVertexBuffer(pass, 0, item.vertexBuffer, item.vertexOffset, item.vertexSize);
            wgpuRenderPassEncoderSetBindGroup(pass, 0, item.bindGroup->get(), 2, item.dynamicOffsets);
            for (uint32_t quad = 0; quad < item.quads; ++quad) {
                const Scissor &scissor = item.scissors[quad];
                if (scissor[2] == 0 || scissor[3] == 0) {
                    continue;
                }
                wgpuRenderPassEncoderSetScissorRect(pass, scissor[0], scissor[1], scissor[2], scissor[3]);
                wgpuRenderPassEncoderDraw(pass, 6, 1, 6 * quad, 0);
            }
            if (drawTarget.texture) {
                wgpuRenderPassEncoderSetScissorRect(pass, 0, 0, drawTarget.texture->width(), drawTarget.texture->height());
            }
        });
    }
    context.encoder.endDraw(operation);
    return true;
}

} // namespace ipr::webgpu
