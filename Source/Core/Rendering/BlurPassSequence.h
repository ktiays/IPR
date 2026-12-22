//
//  Created by ktiays on 2026/11/8.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/BlurKernel.h"
#include "Rendering/SurfaceCache.h"
#include "Scene/Layer.h"
#include <array>
#include <cstdint>
#include <optional>
#include <vector>

namespace ipr::rendering {

/// Edge handling outside the source bounds during Gaussian blur passes.
enum class BlurEdgeMode {
    /// Transparent beyond the source.
    clear,
    /// Repeat border texels outward.
    replicate,
    /// Transparent beyond the source, dividing the blurred result by accumulated alpha coverage.
    normalize,
};

/// Composite operation applied when drawing the final blurred level into the destination.
enum class BlurCompositeFunction {
    /// Sample the level color directly.
    source,
    /// Multiply the level color by the draw color.
    sourceTimesColor,
    /// Multiply the draw color by the level alpha (drop/image shadow).
    colorTimesSourceAlpha,
    /// Multiply the draw color by (1 - level alpha) with solid surround (inverted shadow).
    colorTimesInverseSourceAlpha,
    /// Any other composite function, left unchanged by the upsample.
    other,
};

/// Blur configuration parameters passed to `createBlurPassSequence`.
struct BlurParameters {
    /// Gaussian standard deviation per axis in source pixels.
    float sigmaX = 0;
    float sigmaY = 0;
    /// Translation offset moving work bounds backward and upsampled quad forward.
    float offsetX = 0;
    float offsetY = 0;
    /// Whether an appended color matrix is active.
    bool hasColorMatrix = false;
    /// Optional crop/bounds rectangle in destination units.
    std::optional<Rect> bounds;
    /// Optional destination shape rectangles.
    std::optional<std::vector<PixelBounds>> destinationShape;
    /// Optional clip rectangles for in-place linear conversion of the source.
    std::optional<std::vector<PixelBounds>> sourceClip;
    BlurEdgeMode edgeMode = BlurEdgeMode::clear;
    /// Scissor applied during SDF field resolve.
    PixelBounds fieldScissor;
    /// Skip bounds copy and 1-pixel inset.
    bool noBoundsInset = false;
    /// Use lower-quality downsample thresholds.
    bool lowQuality = false;
    /// Use per-axis Nyquist-prefiltered Gaussian downsamples instead of box downsamples.
    bool prefilteredPerAxis = false;
    /// Run blur passes in linear color space.
    bool linear = false;
    /// Mark upsample level for dithering.
    bool dither = false;
    bool fade = false;
    /// Keep the unblurred source and bind it on texture unit 1 for punch-out compositing.
    bool keepSource = false;
    /// Resolve a blurred signed distance field on upsample.
    bool resolvesField = false;
    /// Request 16-bit floating-point intermediate levels regardless of destination precision.
    bool requestsFloatLevels = false;
};

PixelFormat blurLevelPixelFormat(const BlurParameters &parameters, DestinationPrecision destination);

struct BlurSurfaces {
    float sourceScale = 1;
    float destinationScale = 1;
    PixelBounds sourceBounds;
    int32_t sourceAllocatedWidth = 0;
    int32_t sourceAllocatedHeight = 0;
    bool sourceLinear = false;
    PixelBounds destinationBounds;
    bool destinationLinear = false;
    std::vector<PixelBounds> destinationClip;
    /// Whether the caller accepts a downsampled final destination surface.
    bool requestsFinalScale = false;
    BlurCompositeFunction compositeFunction = BlurCompositeFunction::source;
};

/// Backend capabilities queried while planning a blur pass sequence.
struct BlurCapabilities {
    bool prefilteredDownsampleByFour = true;
    bool boxDownsampleByEight = true;
    /// Maximum paired bilinear taps per side supported by separable passes (1..7, default 7 = 27 taps).
    int maxSeparablePairs = kSeparableBlurMaxPairs;
    bool singlePassBlur = true;
    bool softwareRenderer = false;
    int32_t maxTextureExtent = 16384;
};

/// Kind of pass within a blur sequence.
enum class BlurPassKind {
    sourceToLinear,
    copy,
    boxDownsampleByEight,
    boxDownsampleByFour,
    boxDownsampleByTwo,
    prefilteredDownsampleByFour,
    prefilteredDownsampleByTwo,
    separableBlur,
    singlePassBlur,
    linearToSRGB,
    colorMatrix,
};

/// What a blur pass writes to.
enum class BlurPassTarget {
    level,
    inPlace,
    destination,
};

/// Band treatment around each drawn rectangle in a render pass.
enum class BlurEdgeTreatment {
    none,
    replicate,
    clear,
};

inline constexpr int kBlurPassOffsetCapacity = kSeparableBlurOffsetCount;
inline constexpr int kBlurPassWeightCapacity = kSeparableBlurWeightCount;

struct BlurPass {
    BlurPassKind kind = BlurPassKind::copy;
    BlurPassTarget target = BlurPassTarget::level;

    /// Surface index read: -1 = source, -2 = destination, 0/1 = ping-pong level.
    int readLevel = -1;
    PixelBounds readSurfaceBounds;
    int writeLevel = -1;
    PixelBounds levelSurfaceBounds;
    std::array<float, 4> levelBounds{};
    std::array<float, 2> levelScale{1, 1};
    int32_t extension = 0;
    bool clearsOnAttach = false;
    std::optional<std::vector<PixelBounds>> shape;

    float samplingScaleX = 1;
    float samplingScaleY = 1;

    BlurEdgeTreatment edges = BlurEdgeTreatment::none;
    float edgeBand = 0;

    /// Kernel layout: `pairCount` symmetric pairs (and optional center tap when `hasCenter` is true).
    int pairCount = 0;
    bool hasCenter = false;
    std::array<float, kBlurPassOffsetCapacity> offsets{};
    int offsetCount = 0;
    std::array<float, kBlurPassWeightCapacity> weights{};
    int weightCount = 0;
    bool divides = false;
    bool horizontal = false;

    std::vector<PixelBounds> destinationRects;
    PixelBounds destinationBounds;
    bool reinterpretsDestination = false;
    std::optional<std::vector<PixelBounds>> sourceClip;
};

/// Residual blur strategy chosen after pyramid decimation.
enum class BlurResidual {
    none,
    singlePass,
    separable,
};

/// Composite mode used when upsampling the final blur level into the destination.
enum class BlurUpsampleFunction {
    asGiven,
    unpremultipliedSource,
    unpremultipliedSourceTimesColor,
    colorMatrix,
    colorMatrixScaledByColor,
    keptSourceMask,
    fieldResolve,
};

struct BlurUpsample {
    BlurUpsampleFunction function = BlurUpsampleFunction::asGiven;
    BlurCompositeFunction composite = BlurCompositeFunction::source;
    int readLevel = -1;
    PixelBounds readSurfaceBounds;
    bool reinterpretsRead = false;
    std::array<float, 4> quad{};
    std::array<float, 4> texcoords{};
    std::vector<PixelBounds> scissors;
    bool colorMatrixUnpremultiplies = false;
    bool bindsKeptSource = false;
    std::array<float, 4> keptSourceTexcoords{};
    bool drawsSurround = false;
    bool marksDither = false;
    bool blends = false;
};

enum class BlurOutcome {
    none,
    destinationWritten,
    upsample,
};

struct BlurLevelFormat {
    bool requestsEightBitFormat = false;
    bool srgbVariant = false;
    bool linear = false;
};

struct BlurPassSequence {
    BlurOutcome outcome = BlurOutcome::none;
    BlurLevelFormat levelFormat;
    std::optional<PixelBounds> boundsRect;
    PixelBounds workBounds;
    std::vector<PixelBounds> passClip;
    std::vector<BlurPass> passes;
    double residualVarianceX = 0;
    double residualVarianceY = 0;
    BlurResidual residual = BlurResidual::none;
    int residualPassesX = 0;
    int residualPassesY = 0;
    std::optional<float> finalScale;
    std::optional<BlurUpsample> upsample;
};

BlurPassSequence createBlurPassSequence(
    const BlurParameters &parameters,
    const BlurSurfaces &surfaces,
    const BlurCapabilities &capabilities
);

/// One rectangle a render pass draws, with its texture coordinates (s0, t0, s1, t1).
struct BlurQuad {
    std::array<float, 4> rect{};
    std::array<float, 4> texcoords{};
};

std::vector<BlurQuad> blurPassQuads(const BlurPass &pass);
std::vector<BlurQuad> blurEdgeQuads(const BlurPass &pass);

/// Fragment shader selection for render-form blur passes.
enum class BlurRenderFragment {
    sample,
    boxDownsampleByFour,
    boxDownsampleByEight,
    separableBlur,
    singlePassBlur,
    unsupported,
};

BlurRenderFragment blurRenderFragment(const BlurPass &pass);

struct BlurRenderUniforms {
    std::array<float, 16> offsets{};
    std::array<float, 8> weights{};
    float divide = 0;
    int32_t pairCount = 0;
    int32_t hasCenter = 0;
};

BlurRenderUniforms blurRenderUniforms(const BlurPass &pass, int32_t readAllocatedWidth, int32_t readAllocatedHeight);

std::array<float, 20> foldedBlurColorMatrix(
    const std::array<float, 20> &matrix,
    const std::array<float, 4> &color
);

} // namespace ipr::rendering
