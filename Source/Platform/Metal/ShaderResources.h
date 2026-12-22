//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#import <Metal/Metal.h>
#include "Diagnostics/Diagnostics.h"
#include "Scene/Layer.h"
#include <initializer_list>
#include <optional>
#include <string>
#include <utility>
#include <unordered_map>
#include <vector>

namespace ipr::metal {

/// The entry points of the shader library (Metal/Shaders); the only place the host spells them.
namespace shaderFunction {
static NSString *const glassBackgroundTextureFragment = @"glassBackgroundTextureFragment";
static NSString *const glassBackgroundSDFFragment = @"glassBackgroundSDFFragment";
static NSString *const glassForegroundTextureFragment = @"glassForegroundTextureFragment";
static NSString *const glassForegroundSDFFragment = @"glassForegroundSDFFragment";
static NSString *const sdfGlassDisplacementFragment = @"sdfGlassDisplacementFragment";
static NSString *const sdfElementVertex = @"sdfElementVertex";
static NSString *const sdfElementWriteFragment = @"sdfElementWriteFragment";
static NSString *const sdfElementUnionFragment = @"sdfElementUnionFragment";
static NSString *const sdfElementSubtractionFragment = @"sdfElementSubtractionFragment";
static NSString *const sdfElementUnionTextureFragment = @"sdfElementUnionTextureFragment";
static NSString *const sdfElementSubtractionTextureFragment = @"sdfElementSubtractionTextureFragment";
static NSString *const sdfFieldCopyFragment = @"sdfFieldCopyFragment";
static NSString *const sdfKeyFillHighlightFragment = @"sdfKeyFillHighlightFragment";
static NSString *const sdfDiffuseKeyFillHighlightFragment = @"sdfDiffuseKeyFillHighlightFragment";
static NSString *const sdfVisualizationFragment = @"sdfVisualizationFragment";
static NSString *const displacementMapFragment = @"displacementMapFragment";
static NSString *const compositeVertex = @"compositeVertex";
static NSString *const compositeFragment = @"compositeFragment";
static NSString *const compositePlainFragment = @"compositePlainFragment";
static NSString *const compositeEdgeFragment = @"compositeEdgeFragment";
static NSString *const compositeCircularClipFragment = @"compositeCircularClipFragment";
static NSString *const compositeContinuousClipFragment = @"compositeContinuousClipFragment";
static NSString *const solidFillFragment = @"solidFillFragment";
static NSString *const solidFillPlainFragment = @"solidFillPlainFragment";
static NSString *const solidFillEdgeFragment = @"solidFillEdgeFragment";
static NSString *const solidFillCircularClipFragment = @"solidFillCircularClipFragment";
static NSString *const solidFillContinuousClipFragment = @"solidFillContinuousClipFragment";
static NSString *const fullScreenVertex = @"fullScreenVertex";
static NSString *const atlasRegionFillKernel = @"atlasRegionFillKernel";
static NSString *const projectColorFragment = @"projectColorFragment";
static NSString *const cornerMaskVertex = @"cornerMaskVertex";
static NSString *const cornerMaskTextureFragment = @"cornerMaskTextureFragment";
static NSString *const cornerMaskAttachmentFragment = @"cornerMaskAttachmentFragment";
static NSString *const cornerMaskCopyFragment = @"cornerMaskCopyFragment";
static NSString *const cornerMaskMultiplyFragment = @"cornerMaskMultiplyFragment";
static NSString *const cornerMaskAddFragment = @"cornerMaskAddFragment";
static NSString *const cornerMaskSaveFragment = @"cornerMaskSaveFragment";
static NSString *const backdropCopyVertex = @"backdropCopyVertex";
static NSString *const backdropCopyFragment = @"backdropCopyFragment";
static NSString *const backdropCopyHalfFragment = @"backdropCopyHalfFragment";
static NSString *const backdropDownsample4Fragment = @"backdropDownsample4Fragment";
static NSString *const backdropDownsample4HalfFragment = @"backdropDownsample4HalfFragment";
static NSString *const backdropDownsample8Fragment = @"backdropDownsample8Fragment";
static NSString *const backdropDownsample8HalfFragment = @"backdropDownsample8HalfFragment";
static NSString *const backdropCaptureComputeTileKernel = @"backdropCaptureComputeTileKernel";
static NSString *const backdropCaptureComputeTileHalfKernel = @"backdropCaptureComputeTileHalfKernel";
static NSString *const backdropAverageLumaKernel = @"backdropAverageLumaKernel";
static NSString *const backdropSumLumaKernel = @"backdropSumLumaKernel";
static NSString *const variableBlurCopyKernel = @"variableBlurCopyKernel";
static NSString *const variableBlurMirrorCopyKernel = @"variableBlurMirrorCopyKernel";
static NSString *const variableBlurDownsampleKernel = @"variableBlurDownsampleKernel";
static NSString *const variableBlurFragment = @"variableBlurFragment";
static NSString *const colorMatrixFragment = @"colorMatrixFragment";
static NSString *const colorMatrixHalfFragment = @"colorMatrixHalfFragment";
static NSString *const colorMatrixInPlaceFragment = @"colorMatrixInPlaceFragment";
static NSString *const colorMatrixInPlaceHalfFragment = @"colorMatrixInPlaceHalfFragment";
static NSString *const compositeColorMatrixFragment = @"compositeColorMatrixFragment";
static NSString *const compositeColorMatrixHalfFragment = @"compositeColorMatrixHalfFragment";
static NSString *const compositeGradientFragment = @"compositeGradientFragment";
static NSString *const compositeMaskedFragment = @"compositeMaskedFragment";
static NSString *const opacityPairFragment = @"opacityPairFragment";
static NSString *const alphaThresholdFragment = @"alphaThresholdFragment";
static NSString *const alphaSmoothThresholdFragment = @"alphaSmoothThresholdFragment";
static NSString *const vibrantColorMatrixCompositeFragment = @"vibrantColorMatrixCompositeFragment";
static NSString *const vibrantColorMatrixFragment = @"vibrantColorMatrixFragment";
static NSString *const luminanceCurveMapFragment = @"luminanceCurveMapFragment";
static NSString *const luminanceColorMapFragment = @"luminanceColorMapFragment";
static NSString *const chromaticAberrationFragment = @"chromaticAberrationFragment";
static NSString *const blurSourceCopyKernel = @"blurSourceCopyKernel";
static NSString *const blurPassVertex = @"blurPassVertex";
static NSString *const blurKeptSourceVertex = @"blurKeptSourceVertex";
static NSString *const singlePassBlurFragment = @"singlePassBlurFragment";
static NSString *const blurUpsampleFragment = @"blurUpsampleFragment";
static NSString *const blurUnpremultipliedUpsampleFragment = @"blurUnpremultipliedUpsampleFragment";
static NSString *const blurShadowUpsampleFragment = @"blurShadowUpsampleFragment";
static NSString *const blurInverseShadowUpsampleFragment = @"blurInverseShadowUpsampleFragment";
static NSString *const blurKeptSourceUpsampleFragment = @"blurKeptSourceUpsampleFragment";
static NSString *const blurFieldResolveFragment = @"blurFieldResolveFragment";
static NSString *const blurDownsample4Fragment = @"blurDownsample4Fragment";
static NSString *const blurDownsample8Fragment = @"blurDownsample8Fragment";
static NSString *const blurSeparableFragment = @"blurSeparableFragment";
static NSString *const blurClearEdgeFragment = @"blurClearEdgeFragment";
static NSString *const pathFieldKernel = @"pathFieldKernel";
static NSString *const meshDrawVertex = @"meshDrawVertex";
static NSString *const meshDrawFragment = @"meshDrawFragment";
static NSString *const layerShadowMeshVertex = @"layerShadowMeshVertex";
static NSString *const layerShadowMeshCompositeFragment = @"layerShadowMeshCompositeFragment";
static NSString *const layerShadowCompositeFragment = @"layerShadowCompositeFragment";
} // namespace shaderFunction

inline std::string description(NSError *error) {
    return error ? std::string(error.localizedDescription.UTF8String) : std::string("unknown error");
}

/// The shader library, pipeline states, samplers and shared full-screen quad of one device. Owned
/// by the renderer and shared with every pass through `RenderContext::shaderResources`. A failed
/// pipeline is remembered as nil and reported once.
class ShaderResources {
public:
    explicit ShaderResources(id<MTLDevice> device);
    ShaderResources(const ShaderResources &) = delete;
    ShaderResources &operator=(const ShaderResources &) = delete;

    id<MTLDevice> device() const { return device_; }
    /// Nil when the library failed to load; every pipeline request then returns nil.
    id<MTLLibrary> library() const { return library_; }
    id<MTLBuffer> fullScreenQuadBuffer() const { return fullScreenQuadBuffer_; }
    /// A transparent 1 × 1 texture for an argument a pass binds but does not sample.
    id<MTLTexture> placeholderTexture();
    /// Linear, clamp-to-edge; the mipmapped variant adds a linear mip filter.
    id<MTLSamplerState> sampler(bool mipmapped) const { return mipmapped ? mipmapSampler_ : linearSampler_; }
    /// Linear, clamp-to-zero border for unbounded blur reads outside source bounds.
    id<MTLSamplerState> clampToZeroSampler() const { return clampToZeroSampler_; }
    bool usesHalfPrecisionShaders();
    /// Whether the device supports image blocks: the backdrop capture's compute
    /// form needs them.
    bool supportsImageBlocks();
    id<MTLSamplerState> sampler(ContentFilter minification, ContentFilter magnification, bool mipmapped) const {
        const size_t index = (minification == ContentFilter::Nearest ? 1 : 0) + (magnification == ContentFilter::Nearest ? 2 : 0) +
            (mipmapped && minification == ContentFilter::Trilinear ? 4 : 0);
        return contentSamplers_[index];
    }

    /// A pipeline over the shared full-screen vertex function writing `pixelFormat`, without
    /// blending, cached by (fragment function, pixel format).
    id<MTLRenderPipelineState> fullScreenPipeline(NSString *fragmentFunction, MTLPixelFormat pixelFormat);
    /// A pipeline built from `descriptor` (functions, vertex layout and blending already set),
    /// cached by `key`.
    id<MTLRenderPipelineState> cachedRenderPipeline(const std::string &key) const {
        const auto found = renderPipelines_.find(key);
        return found == renderPipelines_.end() ? nil : found->second;
    }
    id<MTLRenderPipelineState> renderPipeline(const std::string &key, MTLRenderPipelineDescriptor *descriptor);
    id<MTLComputePipelineState> computePipeline(NSString *function);
    /// A compute pipeline of `function` specialized by Boolean function constants (index, value),
    /// cached by `key`, with at most `maxThreadsPerThreadgroup` threads in a group when nonzero.
    id<MTLComputePipelineState> computePipeline(
        NSString *function,
        const std::string &key,
        std::initializer_list<std::pair<NSUInteger, bool>> constants,
        NSUInteger maxThreadsPerThreadgroup
    );
    id<MTLFunction> function(NSString *name);

    size_t fullScreenPipelineCount() const { return fullScreenPipelines_.size(); }

private:
    id<MTLDevice> device_ = nil;
    id<MTLLibrary> library_ = nil;
    id<MTLBuffer> fullScreenQuadBuffer_ = nil;
    id<MTLTexture> placeholderTexture_ = nil;
    id<MTLSamplerState> linearSampler_ = nil;
    id<MTLSamplerState> mipmapSampler_ = nil;
    id<MTLSamplerState> clampToZeroSampler_ = nil;
    /// Indexed by nearest minification (1), nearest magnification (2) and a linear mip filter (4).
    id<MTLSamplerState> contentSamplers_[8] = {};
    /// Indexed by linear filtering (1) and repeated edges (2).
    std::optional<bool> usesHalfPrecisionShaders_;
    std::optional<bool> supportsImageBlocks_;
    std::unordered_map<std::string, id<MTLFunction>> functions_;
    std::unordered_map<std::string, id<MTLRenderPipelineState>> fullScreenPipelines_;
    /// Per-draw lookups by the constant name's identity, ahead of the string map.
    struct FastFullScreenEntry {
        const void *name;
        MTLPixelFormat format;
        id<MTLRenderPipelineState> pipeline;
    };
    std::vector<FastFullScreenEntry> fastFullScreenPipelines_;
    std::unordered_map<std::string, id<MTLRenderPipelineState>> renderPipelines_;
    std::unordered_map<std::string, id<MTLComputePipelineState>> computePipelines_;
};

} // namespace ipr::metal
