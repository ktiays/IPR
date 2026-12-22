//
//  Created by ktiays on 2026/11/8.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Metal/Filters/BlurPassEncoder.h"
#include "Metal/PixelFormat.h"
#include "Metal/RenderContent.h"
#include "Metal/RenderContext.h"
#include "Metal/ShaderResources.h"
#include "Rendering/SurfaceRegistry.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace ipr::metal {

namespace {

using ipr::rendering::BlurPass;
using ipr::rendering::BlurPassKind;
using ipr::rendering::BlurPassSequence;
using ipr::rendering::BlurPassTarget;
using ipr::rendering::PixelBounds;

constexpr int kSourceLevel = -1;

struct TrackedSurface {
    id<MTLTexture> texture = nil;
    PixelBounds bounds;
    int32_t allocatedWidth = 0;
    int32_t allocatedHeight = 0;
    bool drawn = false;
};

simd_float4 surfaceProjection(const TrackedSurface &surface) {
    const float bottom = static_cast<float>(surface.bounds.y);
    const float top = static_cast<float>(surface.allocatedHeight + surface.bounds.y);
    const float left = static_cast<float>(surface.bounds.x);
    const float right = static_cast<float>(surface.allocatedWidth + surface.bounds.x);
    const float sx = 1.0f / (right - left);
    const float sy = 1.0f / (top - bottom);
    return simd_make_float4(2.0f * sx, -2.0f * sy, -(right + left) * sx, (top + bottom) * sy);
}

TrackedSurface makeTracked(id<MTLTexture> texture, const PixelBounds &bounds, bool drawn = false) {
    TrackedSurface tracked;
    tracked.texture = texture;
    tracked.bounds = bounds;
    tracked.allocatedWidth = texture ? static_cast<int32_t>(texture.width) : 0;
    tracked.allocatedHeight = texture ? static_cast<int32_t>(texture.height) : 0;
    tracked.drawn = drawn;
    return tracked;
}

class BlurSequenceEncoder {
public:
    BlurSequenceEncoder(
        const BlurPassSequence &sequence,
        const BlurSurfaceTexture &source,
        const BlurSurfaceTexture &destination,
        MTLPixelFormat levelPixelFormat,
        RenderContext &context,
        std::array<float, 4> color
    ) : sequence_(sequence), context_(context), resources_(context.shaderResources.get()),
        levelFormat_(levelPixelFormat), color_(color) {
        source_ = makeTracked(source.texture, source.bounds, true);
        destination_ = makeTracked(destination.texture, destination.bounds, false);
        destinationBounds_ = destination.bounds;
    }

    BlurSequenceEncoder(
        const BlurPassSequence &sequence,
        const BlurSurfaceTexture &source,
        const PixelBounds &destinationBounds,
        MTLPixelFormat destinationFormat,
        MTLTextureUsage destinationUsage,
        MTLPixelFormat levelPixelFormat,
        RenderContext &context,
        std::array<float, 4> color
    ) : sequence_(sequence),
        context_(context),
        resources_(context.shaderResources.get()),
        destinationBounds_(destinationBounds),
        destinationFormat_(destinationFormat),
        destinationUsage_(destinationUsage),
        ownsDestination_(true),
        levelFormat_(levelPixelFormat),
        color_(color) {
        source_ = makeTracked(source.texture, source.bounds, true);
    }

    ~BlurSequenceEncoder() {
        for (id<MTLTexture> texture : acquired_) {
            context_.releaseTemporaryTexture(texture);
        }
        if (ownsDestination_ && destination_.texture) {
            context_.releaseTemporaryTexture(destination_.texture);
        }
    }

    id<MTLTexture> takeDestination() {
        ownsDestination_ = false;
        id<MTLTexture> result = destination_.texture;
        destination_.texture = nil;
        return result;
    }

    bool encode(std::string &failure) {
        const bool hasDestinationSpec = destination_.texture ||
            (destinationFormat_ != MTLPixelFormatInvalid && destinationBounds_.width >= 1 && destinationBounds_.height >= 1);
        if (!resources_ || !context_.currentCommandBuffer || !source_.texture || !hasDestinationSpec) {
            failure = "a resource is missing";
            return false;
        }
        if (!supported(failure)) {
            return false;
        }
        for (size_t index = 0; index < sequence_.passes.size(); ++index) {
            const BlurPass &pass = sequence_.passes[index];
            if (!encodePass(pass, failure)) {
                return false;
            }
            if ((pass.readLevel == 0 || pass.readLevel == 1) && !levelStillReadAfter(index, pass.readLevel)) {
                TrackedSurface &consumed = levels_[static_cast<size_t>(pass.readLevel)];
                releaseAcquired(consumed.texture);
                consumed = {};
            }
        }
        if (sequence_.outcome == ipr::rendering::BlurOutcome::upsample && sequence_.upsample) {
            for (int levelIndex = 0; levelIndex < 2; ++levelIndex) {
                if (sequence_.upsample->readLevel != levelIndex) {
                    TrackedSurface &unused = levels_[static_cast<size_t>(levelIndex)];
                    releaseAcquired(unused.texture);
                    unused = {};
                }
            }
            if (!encodeUpsample(*sequence_.upsample, failure)) {
                return false;
            }
        }
        if (!destination_.texture) {
            if (!ensureDestination(failure)) {
                return false;
            }
        }
        return true;
    }

private:
    const BlurPassSequence &sequence_;
    RenderContext &context_;
    ShaderResources *resources_;
    PixelBounds destinationBounds_{};
    MTLPixelFormat destinationFormat_ = MTLPixelFormatInvalid;
    MTLTextureUsage destinationUsage_ = 0;
    bool ownsDestination_ = false;
    MTLPixelFormat levelFormat_ = MTLPixelFormatInvalid;
    std::array<float, 4> color_{1, 1, 1, 1};
    TrackedSurface source_;
    TrackedSurface destination_;
    std::array<TrackedSurface, 2> levels_;
    std::vector<id<MTLTexture>> acquired_;

    void releaseAcquired(__strong id<MTLTexture> &texture) {
        if (!texture) {
            return;
        }
        auto it = std::find(acquired_.begin(), acquired_.end(), texture);
        if (it != acquired_.end()) {
            context_.releaseTemporaryTexture(*it);
            acquired_.erase(it);
        }
        texture = nil;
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
        if (sequence_.outcome == ipr::rendering::BlurOutcome::upsample &&
            sequence_.upsample &&
            sequence_.upsample->readLevel == level) {
            return true;
        }
        return false;
    }

    bool ensureDestination(std::string &failure) {
        if (destination_.texture) {
            return true;
        }
        id<MTLTexture> output = context_.acquireTemporaryTexture(
            static_cast<NSUInteger>(destinationBounds_.width),
            static_cast<NSUInteger>(destinationBounds_.height),
            destinationFormat_,
            destinationUsage_
        );
        if (!output) {
            failure = "the destination could not be allocated";
            return false;
        }
        destination_ = makeTracked(output, destinationBounds_, false);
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

    bool attachLevel(const BlurPass &pass) {
        TrackedSurface &level = levels_[static_cast<size_t>(pass.writeLevel)];
        const PixelBounds &bounds = pass.levelSurfaceBounds;
        const NSUInteger reqWidth = static_cast<NSUInteger>(
            ipr::rendering::pooledTextureDimension(static_cast<size_t>(std::max(bounds.width, 1)))
        );
        const NSUInteger reqHeight = static_cast<NSUInteger>(
            ipr::rendering::pooledTextureDimension(static_cast<size_t>(std::max(bounds.height, 1)))
        );
        const uint64_t reqArea = static_cast<uint64_t>(reqWidth) * static_cast<uint64_t>(reqHeight);
        const uint64_t curArea = level.texture
            ? static_cast<uint64_t>(level.texture.width) * static_cast<uint64_t>(level.texture.height)
            : 0;
        const bool fits = level.texture && bounds.width >= 1 && bounds.height >= 1 &&
            bounds.width <= static_cast<int32_t>(level.texture.width) &&
            bounds.height <= static_cast<int32_t>(level.texture.height) &&
            curArea <= reqArea * 2;
        if (!fits) {
            if (level.texture) {
                releaseAcquired(level.texture);
            }
            id<MTLTexture> texture = context_.acquireTemporaryTexture(
                reqWidth,
                reqHeight,
                levelFormat_,
                MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite | MTLTextureUsageRenderTarget
            );
            if (!texture) {
                return false;
            }
            acquired_.push_back(texture);
            level.texture = texture;
        }
        level = makeTracked(level.texture, bounds, false);
        return true;
    }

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
            if (ipr::rendering::blurRenderFragment(pass) == ipr::rendering::BlurRenderFragment::unsupported) {
                failure = "unsupported blur pass fragment";
                return false;
            }
            if (pass.reinterpretsDestination || pass.target == BlurPassTarget::inPlace) {
                failure = "reinterpreted or in-place blur passes are not supported";
                return false;
            }
        }
        if (sequence_.outcome == ipr::rendering::BlurOutcome::upsample && sequence_.upsample) {
            const auto &upsample = *sequence_.upsample;
            using Function = ipr::rendering::BlurUpsampleFunction;
            using Composite = ipr::rendering::BlurCompositeFunction;
            if (upsample.reinterpretsRead) {
                failure = "reinterpreted upsample read is not supported";
                return false;
            }
            const bool valid =
                (upsample.function == Function::asGiven &&
                 (upsample.composite == Composite::source ||
                  upsample.composite == Composite::colorTimesSourceAlpha ||
                  upsample.composite == Composite::colorTimesInverseSourceAlpha)) ||
                upsample.function == Function::unpremultipliedSource ||
                upsample.function == Function::keptSourceMask ||
                upsample.function == Function::fieldResolve;
            if (!valid) {
                failure = "unsupported blur upsample mode";
                return false;
            }
        }
        return true;
    }

    bool encodePass(const BlurPass &pass, std::string &failure) {
        TrackedSurface *read = surfaceAt(pass.readLevel);
        if (!read->texture) {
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
        if (pass.kind == BlurPassKind::singlePassBlur) {
            return encodeSinglePass(pass, *read, *target, failure);
        }
        return encodeRenderFormPass(pass, *read, *target, failure);
    }

    id<MTLRenderPipelineState> renderPipeline(
        NSString *fragment,
        MTLPixelFormat format,
        bool sourceOver = false,
        NSString *vertex = shaderFunction::blurPassVertex
    ) {
        const std::string key = std::string(vertex.UTF8String) + ":" + std::string(fragment.UTF8String) + ":blur:" +
            std::to_string(format) + (sourceOver ? ":sov" : "");
        if (id<MTLRenderPipelineState> cached = resources_->cachedRenderPipeline(key)) {
            return cached;
        }
        MTLRenderPipelineDescriptor *descriptor = [[MTLRenderPipelineDescriptor alloc] init];
        descriptor.vertexFunction = resources_->function(vertex);
        descriptor.fragmentFunction = resources_->function(fragment);
        descriptor.colorAttachments[0].pixelFormat = format;
        descriptor.colorAttachments[0].blendingEnabled = sourceOver ? YES : NO;
        if (sourceOver) {
            descriptor.colorAttachments[0].rgbBlendOperation = MTLBlendOperationAdd;
            descriptor.colorAttachments[0].alphaBlendOperation = MTLBlendOperationAdd;
            descriptor.colorAttachments[0].sourceRGBBlendFactor = MTLBlendFactorOne;
            descriptor.colorAttachments[0].sourceAlphaBlendFactor = MTLBlendFactorOne;
            descriptor.colorAttachments[0].destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
            descriptor.colorAttachments[0].destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
        }
        return resources_->renderPipeline(key, descriptor);
    }

    struct RenderDraw {
        id<MTLRenderPipelineState> pipeline = nil;
        std::vector<shader::BlurPassVertex> vertices;
        std::vector<MTLScissorRect> scissors;
        std::vector<uint8_t> fragmentUniforms;
    };

    void encodeRenderPass(
        id<MTLRenderPipelineState> pipeline,
        TrackedSurface &target,
        const TrackedSurface &read,
        std::vector<shader::BlurPassVertex> vertices,
        std::vector<MTLScissorRect> scissors,
        const void *fragmentUniforms,
        NSUInteger fragmentUniformsLength,
        bool clears,
        bool clampToZero = false
    ) {
        std::vector<RenderDraw> draws(1);
        draws[0].pipeline = pipeline;
        draws[0].vertices = std::move(vertices);
        draws[0].scissors = std::move(scissors);
        if (fragmentUniforms) {
            const auto *bytes = reinterpret_cast<const uint8_t *>(fragmentUniforms);
            draws[0].fragmentUniforms.assign(bytes, bytes + fragmentUniformsLength);
        }
        encodeRenderDraws(target, read, std::move(draws), clears, clampToZero);
    }

    void encodeRenderDraws(
        TrackedSurface &target,
        const TrackedSurface &read,
        std::vector<RenderDraw> draws,
        bool clears,
        bool clampToZero = false
    ) {
        ipr::FrameMetrics *metrics = context_.frameMetrics.get();
        MTLRenderPassDescriptor *descriptor = makeRenderPassDescriptor(metrics);
        descriptor.colorAttachments[0].texture = target.texture;
        descriptor.colorAttachments[0].loadAction = clears ? MTLLoadActionClear : MTLLoadActionLoad;
        descriptor.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 0);
        descriptor.colorAttachments[0].storeAction = MTLStoreActionStore;
        RenderPassTask task = beginRenderPass(context_.currentCommandBuffer, descriptor, metrics);
        shader::BlurPassVertexUniforms vertexUniforms = {};
        vertexUniforms.projection = surfaceProjection(target);
        vertexUniforms.textureScale = simd_make_float2(
            1.0f / static_cast<float>(read.allocatedWidth),
            1.0f / static_cast<float>(read.allocatedHeight)
        );
        struct Bindings {
            id<MTLTexture> texture;
            id<MTLSamplerState> sampler;
            std::vector<RenderDraw> draws;
            shader::BlurPassVertexUniforms vertexUniforms;
        };
        auto bindings = std::make_shared<Bindings>();
        bindings->texture = read.texture;
        bindings->sampler = clampToZero ? resources_->clampToZeroSampler() : resources_->sampler(false);
        bindings->draws = std::move(draws);
        bindings->vertexUniforms = vertexUniforms;
        for (const RenderDraw &draw : bindings->draws) {
            recordDraw(metrics, draw.pipeline, static_cast<uint32_t>(draw.vertices.size() / 4),
                       static_cast<uint64_t>(target.texture.width) * target.texture.height);
        }
        id<MTLTexture> input = read.texture;
        task.drawReading(&input, 1, [bindings](id<MTLRenderCommandEncoder> encoder, const TaskPlacement &) {
            const Bindings &bound = *bindings;
            for (const RenderDraw &draw : bound.draws) {
                const size_t quads = draw.vertices.size() / 4;
                if (quads == 0) {
                    continue;
                }
                [encoder setRenderPipelineState:draw.pipeline];
                [encoder setVertexBytes:draw.vertices.data() length:draw.vertices.size() * sizeof(shader::BlurPassVertex) atIndex:0];
                [encoder setVertexBytes:&bound.vertexUniforms length:sizeof(bound.vertexUniforms) atIndex:1];
                [encoder setFragmentTexture:bound.texture atIndex:0];
                [encoder setFragmentSamplerState:bound.sampler atIndex:0];
                if (!draw.fragmentUniforms.empty()) {
                    [encoder setFragmentBytes:draw.fragmentUniforms.data() length:draw.fragmentUniforms.size() atIndex:0];
                }
                for (size_t quad = 0; quad < quads; ++quad) {
                    if (!draw.scissors.empty()) {
                        const MTLScissorRect scissor = draw.scissors[quad];
                        if (scissor.width == 0 || scissor.height == 0) {
                            continue;
                        }
                        [encoder setScissorRect:scissor];
                    }
                    [encoder drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:4 * quad vertexCount:4];
                }
            }
        });
        task.end();
        recordTextureRead(read.texture, ipr::rendering::AttachmentRead::sample);
        target.drawn = true;
    }

    static void appendQuad(
        std::vector<shader::BlurPassVertex> &vertices,
        const std::array<float, 4> &rect,
        const std::array<float, 4> &texcoords
    ) {
        vertices.push_back({simd_make_float2(rect[0], rect[1]), simd_make_float2(texcoords[0], texcoords[1])});
        vertices.push_back({simd_make_float2(rect[2], rect[1]), simd_make_float2(texcoords[2], texcoords[1])});
        vertices.push_back({simd_make_float2(rect[0], rect[3]), simd_make_float2(texcoords[0], texcoords[3])});
        vertices.push_back({simd_make_float2(rect[2], rect[3]), simd_make_float2(texcoords[2], texcoords[3])});
    }

    bool encodeSinglePass(const BlurPass &pass, const TrackedSurface &read, TrackedSurface &target, std::string &failure) {
        id<MTLRenderPipelineState> pipeline = renderPipeline(shaderFunction::singlePassBlurFragment, target.texture.pixelFormat);
        if (!pipeline) {
            failure = "the single-pass blur's pipeline is missing";
            return false;
        }
        const float tx = 1.0f / static_cast<float>(read.allocatedWidth);
        const float ty = 1.0f / static_cast<float>(read.allocatedHeight);
        shader::BlurPassFragmentUniforms uniforms = {};
        for (size_t index = 0; index < 4; ++index) {
            uniforms.offset[index] = simd_make_float2(pass.offsets[2 * index] * tx, pass.offsets[2 * index + 1] * ty);
        }
        uniforms.weight = simd_make_float4(pass.weights[0], pass.weights[1], pass.weights[2], pass.weights[3]);
        uniforms.divide = pass.divides ? 1.0f : 0.0f;
        uniforms.edrScale = 1.0f;
        std::vector<shader::BlurPassVertex> vertices;
        for (const auto &quad : ipr::rendering::blurPassQuads(pass)) {
            appendQuad(vertices, quad.rect, quad.texcoords);
        }
        const bool clears = pass.target == BlurPassTarget::level ? pass.clearsOnAttach : !target.drawn;
        const bool clampToZero = pass.readLevel == kSourceLevel;
        encodeRenderPass(pipeline, target, read, std::move(vertices), {}, &uniforms, sizeof(uniforms), clears, clampToZero);
        return true;
    }

    static NSString *renderFormFragment(const BlurPass &pass) {
        switch (ipr::rendering::blurRenderFragment(pass)) {
            case ipr::rendering::BlurRenderFragment::sample:
                return shaderFunction::blurUpsampleFragment;
            case ipr::rendering::BlurRenderFragment::boxDownsampleByFour:
                return shaderFunction::blurDownsample4Fragment;
            case ipr::rendering::BlurRenderFragment::boxDownsampleByEight:
                return shaderFunction::blurDownsample8Fragment;
            case ipr::rendering::BlurRenderFragment::separableBlur:
                return shaderFunction::blurSeparableFragment;
            case ipr::rendering::BlurRenderFragment::singlePassBlur:
                return shaderFunction::singlePassBlurFragment;
            case ipr::rendering::BlurRenderFragment::unsupported:
                return nil;
        }
        return nil;
    }

    bool encodeRenderFormPass(const BlurPass &pass, const TrackedSurface &read, TrackedSurface &target, std::string &failure) {
        NSString *fragment = renderFormFragment(pass);
        id<MTLRenderPipelineState> pipeline = fragment ? renderPipeline(fragment, target.texture.pixelFormat) : nil;
        if (!pipeline) {
            failure = "a render-form blur pipeline is missing";
            return false;
        }
        const bool clears = pass.target == BlurPassTarget::level ? pass.clearsOnAttach : !target.drawn;
        std::vector<RenderDraw> draws;
        if (pass.edges == ipr::rendering::BlurEdgeTreatment::replicate ||
            (pass.edges == ipr::rendering::BlurEdgeTreatment::clear && !clears)) {
            const bool replicate = pass.edges == ipr::rendering::BlurEdgeTreatment::replicate;
            NSString *edgeFragment = replicate ? shaderFunction::blurUpsampleFragment : shaderFunction::blurClearEdgeFragment;
            id<MTLRenderPipelineState> edgePipeline = renderPipeline(edgeFragment, target.texture.pixelFormat);
            if (!edgePipeline) {
                failure = "the render-form band's pipeline is missing";
                return false;
            }
            RenderDraw edges;
            edges.pipeline = edgePipeline;
            for (const auto &quad : ipr::rendering::blurEdgeQuads(pass)) {
                appendQuad(edges.vertices, quad.rect, quad.texcoords);
            }
            draws.push_back(std::move(edges));
        }
        const auto arguments = ipr::rendering::blurRenderUniforms(pass, read.allocatedWidth, read.allocatedHeight);
        shader::BlurRenderFragmentUniforms uniforms = {};
        for (size_t index = 0; index < 8; ++index) {
            uniforms.offset[index] = simd_make_float2(arguments.offsets[2 * index], arguments.offsets[2 * index + 1]);
        }
        uniforms.weight[0] = simd_make_float4(arguments.weights[0], arguments.weights[1], arguments.weights[2], arguments.weights[3]);
        uniforms.weight[1] = simd_make_float4(arguments.weights[4], arguments.weights[5], arguments.weights[6], arguments.weights[7]);
        uniforms.divide = arguments.divide;
        uniforms.edrScale = 1.0f;
        uniforms.pairCount = arguments.pairCount;
        uniforms.hasCenter = arguments.hasCenter;
        RenderDraw main;
        main.pipeline = pipeline;
        for (const auto &quad : ipr::rendering::blurPassQuads(pass)) {
            appendQuad(main.vertices, quad.rect, quad.texcoords);
        }
        const auto *bytes = reinterpret_cast<const uint8_t *>(&uniforms);
        main.fragmentUniforms.assign(bytes, bytes + sizeof(uniforms));
        draws.push_back(std::move(main));
        const bool clampToZero =
            pass.readLevel == kSourceLevel && pass.edges != ipr::rendering::BlurEdgeTreatment::replicate;
        encodeRenderDraws(target, read, std::move(draws), clears, clampToZero);
        return true;
    }

    MTLScissorRect destinationScissor(const PixelBounds &rect) const {
        const PixelBounds &bounds = destination_.bounds;
        const int64_t width = static_cast<int64_t>(destination_.texture.width);
        const int64_t height = static_cast<int64_t>(destination_.texture.height);
        const int64_t x0 = std::clamp<int64_t>(static_cast<int64_t>(rect.x) - bounds.x, 0, width);
        const int64_t y0 = std::clamp<int64_t>(static_cast<int64_t>(rect.y) - bounds.y, 0, height);
        const int64_t x1 = std::clamp<int64_t>(static_cast<int64_t>(rect.x) + rect.width - bounds.x, 0, width);
        const int64_t y1 = std::clamp<int64_t>(static_cast<int64_t>(rect.y) + rect.height - bounds.y, 0, height);
        return {
            static_cast<NSUInteger>(x0),
            static_cast<NSUInteger>(y0),
            static_cast<NSUInteger>(std::max<int64_t>(x1 - x0, 0)),
            static_cast<NSUInteger>(std::max<int64_t>(y1 - y0, 0)),
        };
    }

    bool encodeUpsample(const ipr::rendering::BlurUpsample &upsample, std::string &failure) {
        TrackedSurface *read = surfaceAt(upsample.readLevel);
        if (!read->texture) {
            failure = "the upsample reads a level that was not written";
            return false;
        }
        if (!ensureDestination(failure)) {
            return false;
        }
        if (upsample.function == ipr::rendering::BlurUpsampleFunction::keptSourceMask) {
            return encodeKeptSourceUpsample(upsample, *read, failure);
        }
        if (upsample.drawsSurround) {
            return encodeSurroundUpsample(upsample, *read, failure);
        }
        NSString *fragment = shaderFunction::blurUpsampleFragment;
        const bool tinted = upsample.function == ipr::rendering::BlurUpsampleFunction::asGiven &&
            upsample.composite == ipr::rendering::BlurCompositeFunction::colorTimesSourceAlpha;
        if (tinted) {
            fragment = shaderFunction::blurShadowUpsampleFragment;
        } else if (upsample.function == ipr::rendering::BlurUpsampleFunction::fieldResolve) {
            fragment = shaderFunction::blurFieldResolveFragment;
        } else if (upsample.function == ipr::rendering::BlurUpsampleFunction::unpremultipliedSource) {
            fragment = shaderFunction::blurUnpremultipliedUpsampleFragment;
        }
        id<MTLRenderPipelineState> pipeline = renderPipeline(fragment, destination_.texture.pixelFormat, upsample.blends);
        if (!pipeline) {
            failure = "the upsample's pipeline is missing";
            return false;
        }
        std::vector<shader::BlurPassVertex> vertices;
        std::vector<MTLScissorRect> scissors;
        for (const PixelBounds &rect : upsample.scissors) {
            scissors.push_back(destinationScissor(rect));
            appendQuad(vertices, upsample.quad, upsample.texcoords);
        }
        const simd_float4 color = simd_make_float4(color_[0], color_[1], color_[2], color_[3]);
        encodeRenderPass(pipeline, destination_, *read, std::move(vertices), std::move(scissors),
                         tinted ? &color : nullptr, tinted ? sizeof(color) : 0, !destination_.drawn,
                         upsample.readLevel == kSourceLevel);
        return true;
    }

    bool encodeSurroundUpsample(const ipr::rendering::BlurUpsample &upsample, const TrackedSurface &read, std::string &failure) {
        id<MTLRenderPipelineState> pipeline = renderPipeline(
            shaderFunction::blurInverseShadowUpsampleFragment,
            destination_.texture.pixelFormat,
            upsample.blends
        );
        if (!pipeline) {
            failure = "the inverted shadow's upsample pipeline is missing";
            return false;
        }
        const auto &q = upsample.quad;
        const auto &t = upsample.texcoords;
        const float spanX = q[2] - q[0];
        const float spanY = q[3] - q[1];
        const float scaleX = spanX != 0 ? (t[2] - t[0]) / spanX : 0;
        const float scaleY = spanY != 0 ? (t[3] - t[1]) / spanY : 0;
        const PixelBounds &bounds = destination_.bounds;
        std::vector<shader::BlurPassVertex> vertices;
        std::vector<MTLScissorRect> scissors;
        for (const PixelBounds &rect : upsample.scissors) {
            const float x0 = static_cast<float>(rect.x);
            const float y0 = static_cast<float>(rect.y);
            const float x1 = static_cast<float>(rect.x + rect.width);
            const float y1 = static_cast<float>(rect.y + rect.height);
            scissors.push_back(destinationScissor(rect));
            appendQuad(vertices, {x0, y0, x1, y1},
                       {t[0] + (x0 - q[0]) * scaleX, t[1] + (y0 - q[1]) * scaleY,
                        t[0] + (x1 - q[0]) * scaleX, t[1] + (y1 - q[1]) * scaleY});
        }
        shader::BlurSurroundUniforms uniforms = {};
        uniforms.color = simd_make_float4(color_[0], color_[1], color_[2], color_[3]);
        uniforms.quad = simd_make_float4(
            q[0] - static_cast<float>(bounds.x),
            q[1] - static_cast<float>(bounds.y),
            q[2] - static_cast<float>(bounds.x),
            q[3] - static_cast<float>(bounds.y)
        );
        encodeRenderPass(pipeline, destination_, read, std::move(vertices), std::move(scissors),
                         &uniforms, sizeof(uniforms), !destination_.drawn);
        return true;
    }

    bool encodeKeptSourceUpsample(const ipr::rendering::BlurUpsample &upsample, const TrackedSurface &read, std::string &failure) {
        id<MTLRenderPipelineState> pipeline = renderPipeline(
            shaderFunction::blurKeptSourceUpsampleFragment,
            destination_.texture.pixelFormat,
            false,
            shaderFunction::blurKeptSourceVertex
        );
        id<MTLSamplerState> nearest = resources_->sampler(ContentFilter::Nearest, ContentFilter::Nearest, false);
        if (!pipeline || !nearest || !source_.texture) {
            failure = "the punch-out upsample's pipeline is missing";
            return false;
        }
        struct Bindings {
            std::vector<shader::BlurKeptSourceVertex> vertices;
            std::vector<MTLScissorRect> scissors;
            shader::BlurKeptSourceVertexUniforms uniforms{};
            simd_float4 color;
            id<MTLTexture> level;
            id<MTLTexture> source;
            id<MTLSamplerState> linear;
            id<MTLSamplerState> nearest;
            id<MTLRenderPipelineState> pipeline;
        };
        auto bindings = std::make_shared<Bindings>();
        const auto &q = upsample.quad;
        const auto &t = upsample.texcoords;
        const auto &k = upsample.keptSourceTexcoords;
        for (const PixelBounds &rect : upsample.scissors) {
            bindings->scissors.push_back(destinationScissor(rect));
            bindings->vertices.push_back({simd_make_float2(q[0], q[1]), simd_make_float2(t[0], t[1]), simd_make_float2(k[0], k[1])});
            bindings->vertices.push_back({simd_make_float2(q[2], q[1]), simd_make_float2(t[2], t[1]), simd_make_float2(k[2], k[1])});
            bindings->vertices.push_back({simd_make_float2(q[0], q[3]), simd_make_float2(t[0], t[3]), simd_make_float2(k[0], k[3])});
            bindings->vertices.push_back({simd_make_float2(q[2], q[3]), simd_make_float2(t[2], t[3]), simd_make_float2(k[2], k[3])});
        }
        bindings->uniforms.projection = surfaceProjection(destination_);
        bindings->uniforms.textureScale = simd_make_float2(
            1.0f / static_cast<float>(read.allocatedWidth),
            1.0f / static_cast<float>(read.allocatedHeight)
        );
        bindings->uniforms.sourceTextureScale = simd_make_float2(
            1.0f / static_cast<float>(source_.allocatedWidth),
            1.0f / static_cast<float>(source_.allocatedHeight)
        );
        bindings->color = simd_make_float4(color_[0], color_[1], color_[2], color_[3]);
        bindings->level = read.texture;
        bindings->source = source_.texture;
        bindings->linear = resources_->sampler(false);
        bindings->nearest = nearest;
        bindings->pipeline = pipeline;
        ipr::FrameMetrics *metrics = context_.frameMetrics.get();
        MTLRenderPassDescriptor *descriptor = makeRenderPassDescriptor(metrics);
        descriptor.colorAttachments[0].texture = destination_.texture;
        descriptor.colorAttachments[0].loadAction = destination_.drawn ? MTLLoadActionLoad : MTLLoadActionClear;
        descriptor.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 0);
        descriptor.colorAttachments[0].storeAction = MTLStoreActionStore;
        RenderPassTask task = beginRenderPass(context_.currentCommandBuffer, descriptor, metrics);
        recordDraw(metrics, pipeline, static_cast<uint32_t>(bindings->scissors.size()),
                   static_cast<uint64_t>(destination_.texture.width) * destination_.texture.height);
        id<MTLTexture> inputs[2] = {read.texture, source_.texture};
        task.drawReading(inputs, 2, [bindings](id<MTLRenderCommandEncoder> encoder, const TaskPlacement &) {
            const Bindings &bound = *bindings;
            [encoder setRenderPipelineState:bound.pipeline];
            [encoder setVertexBytes:bound.vertices.data() length:bound.vertices.size() * sizeof(shader::BlurKeptSourceVertex) atIndex:0];
            [encoder setVertexBytes:&bound.uniforms length:sizeof(bound.uniforms) atIndex:1];
            [encoder setFragmentTexture:bound.level atIndex:0];
            [encoder setFragmentTexture:bound.source atIndex:1];
            [encoder setFragmentSamplerState:bound.linear atIndex:0];
            [encoder setFragmentSamplerState:bound.nearest atIndex:1];
            [encoder setFragmentBytes:&bound.color length:sizeof(bound.color) atIndex:0];
            for (size_t quad = 0; quad < bound.scissors.size(); ++quad) {
                const MTLScissorRect scissor = bound.scissors[quad];
                if (scissor.width == 0 || scissor.height == 0) {
                    continue;
                }
                [encoder setScissorRect:scissor];
                [encoder drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:4 * quad vertexCount:4];
            }
        });
        task.end();
        recordTextureRead(read.texture, ipr::rendering::AttachmentRead::sample);
        recordTextureRead(source_.texture, ipr::rendering::AttachmentRead::sample);
        destination_.drawn = true;
        return true;
    }
};

} // namespace

std::optional<BlurSurfaceTexture> prepareBlurSource(
    const BlurSourceInput &input,
    const PixelBounds &bounds,
    RenderContext &context
) {
    ShaderResources *resources = context.shaderResources.get();
    if (!resources || !context.currentCommandBuffer || !input.texture || bounds.width < 1 || bounds.height < 1) {
        return std::nullopt;
    }
    id<MTLComputePipelineState> copy = resources->computePipeline(shaderFunction::blurSourceCopyKernel);
    if (!copy) {
        return std::nullopt;
    }
    id<MTLTexture> texture = context.acquireTemporaryTexture(
        static_cast<NSUInteger>(bounds.width + ipr::rendering::kBlurSourceMargin),
        static_cast<NSUInteger>(bounds.height + ipr::rendering::kBlurSourceMargin),
        input.pixelFormat,
        MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite | MTLTextureUsageRenderTarget
    );
    if (!texture) {
        return std::nullopt;
    }
    ipr::FrameMetrics *metrics = context.frameMetrics.get();
    MTLRenderPassDescriptor *descriptor = makeRenderPassDescriptor(metrics);
    descriptor.colorAttachments[0].texture = texture;
    descriptor.colorAttachments[0].loadAction = MTLLoadActionClear;
    descriptor.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 0);
    descriptor.colorAttachments[0].storeAction = MTLStoreActionStore;
    beginRenderPass(context.currentCommandBuffer, descriptor, metrics).end();
    shader::BlurSourceCopyUniforms uniforms = {};
    uniforms.input = input.region;
    uniforms.anchor = input.anchor;
    uniforms.targetOrigin = simd_make_int2(bounds.x, bounds.y);
    uniforms.targetSize = simd_make_int2(bounds.width, bounds.height);
    id<MTLSamplerState> sampler = resources->sampler(input.mipmapped);
    id<MTLTexture> source = input.texture;
    const MTLSize copyGroups = MTLSizeMake(
        (static_cast<NSUInteger>(bounds.width) + 15) / 16,
        (static_cast<NSUInteger>(bounds.height) + 15) / 16,
        1
    );
    encodeComputePass(context.currentCommandBuffer, metrics, {source}, {texture}, [=](id<MTLComputeCommandEncoder> encoder) {
        [encoder setComputePipelineState:copy];
        [encoder setTexture:source atIndex:0];
        [encoder setTexture:texture atIndex:1];
        [encoder setSamplerState:sampler atIndex:0];
        [encoder setBytes:&uniforms length:sizeof(uniforms) atIndex:0];
        [encoder dispatchThreadgroups:copyGroups threadsPerThreadgroup:MTLSizeMake(16, 16, 1)];
    });
    recordTextureRead(source, ipr::rendering::AttachmentRead::sample);
    return BlurSurfaceTexture{texture, bounds};
}

ipr::rendering::SurfaceRef prepareBlurSourceSurface(
    const ipr::rendering::RenderContent &input,
    const PixelBounds &bounds,
    RenderContext &context
) {
    if (!context.shaderResources) {
        return nullptr;
    }
    BlurSourceInput source;
    source.texture = ipr::metal::texture(input.surface);
    source.region = ipr::metal::contentRegion(input, context.renderScale).inputRegion();
    source.mipmapped = input.mipmapped;
    const auto anchor = context.targetPixelGridAnchor();
    source.anchor = simd_make_int2(anchor[0], anchor[1]);
    source.pixelFormat = context.intermediatePixelFormat();
    const auto prepared = prepareBlurSource(source, bounds, context);
    return prepared ? context.surface(prepared->texture) : nullptr;
}

ipr::rendering::SurfaceRef drawBlurSurface(
    const ipr::rendering::BlurDraw &blur,
    RenderContext &context,
    std::string &failure
) {
    id<MTLTexture> source = ipr::metal::texture(blur.source);
    const MTLPixelFormat destinationFormat = pixelFormat(blur.destinationFormat);
    const MTLPixelFormat levelFormat = pixelFormat(blur.levelFormat);
    const PixelBounds &bounds = blur.destinationBounds;
    if (!source || destinationFormat == MTLPixelFormatInvalid || levelFormat == MTLPixelFormatInvalid ||
        bounds.width < 1 || bounds.height < 1) {
        return nullptr;
    }
    const MTLTextureUsage destinationUsage = MTLTextureUsageShaderRead | MTLTextureUsageRenderTarget;
    BlurSequenceEncoder encoder(
        blur.sequence,
        {source, blur.sourceBounds},
        bounds,
        destinationFormat,
        destinationUsage,
        levelFormat,
        context,
        blur.color
    );
    if (!encoder.encode(failure)) {
        return nullptr;
    }
    id<MTLTexture> output = encoder.takeDestination();
    return output ? context.surface(output) : nullptr;
}

ipr::rendering::BlurCapabilities blurCapabilities(ShaderResources &) {
    return {};
}

bool encodeBlurPassSequence(
    const BlurPassSequence &sequence,
    const BlurSurfaceTexture &source,
    const BlurSurfaceTexture &destination,
    MTLPixelFormat levelPixelFormat,
    RenderContext &context,
    std::string *failure,
    std::array<float, 4> color
) {
    std::string reason;
    BlurSequenceEncoder encoder(sequence, source, destination, levelPixelFormat, context, color);
    const bool encoded = encoder.encode(reason);
    if (!encoded && failure) {
        *failure = reason;
    }
    return encoded;
}

} // namespace ipr::metal
