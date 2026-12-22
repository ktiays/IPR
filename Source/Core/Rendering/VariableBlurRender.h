//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/RenderContent.h"
#include "Rendering/TextureDescriptor.h"
#include "Scene/VariableBlurFilter.h"
#include <cstdint>
#include <memory>
#include <optional>

namespace ipr::rendering {

/// Standard Gaussian deviation per point-space blur radius (sigma = 2 * radius).
inline constexpr double kVariableBlurSigmaScale = 2.0;
/// Pyramid border padding in radius units (3 * radius = 1.5 * sigma).
inline constexpr double kVariableBlurOutset = 3.0;
/// Maximum power-of-two grid alignment exponent for pyramid bounds (2^6 = 64 px).
inline constexpr int kVariableBlurAlignmentLevels = 6;

/// Continuous mip level corresponding to Gaussian standard deviation `sigma` (in pixels)
/// for a 9-tap separable binomial [1,2,1]/4 mip pyramid (sigma^2(L) = 3/4 * (4^L - 1)).
double variableBlurLodForSigma(double sigma);

int variableBlurLevels(double radius, double side);

struct VariableBlurChain {
    /// Where full-resolution texel (0, 0) lies, in the pixels of the region the frame was given in.
    double originX = 0;
    double originY = 0;
    /// The full-resolution extent: the region's frame outset by `kVariableBlurOutset` times the
    /// largest radius, aligned to the pyramid grid.
    uint32_t fullWidth = 0;
    uint32_t fullHeight = 0;
    int levels = 0;
    /// True when the smallest required blur stays at or above level 1, allowing level 0 to store
    /// the half-resolution binomial downsample directly.
    bool skipsBaseLevel = false;

    /// The surface's level-0 size and its level count.
    uint32_t width() const { return skipsBaseLevel ? fullWidth / 2 : fullWidth; }
    uint32_t height() const { return skipsBaseLevel ? fullHeight / 2 : fullHeight; }
    int count() const { return skipsBaseLevel ? levels - 1 : levels; }
};

/// Parameters describing a mip-pyramid layout request for `variableBlurChain`.
struct VariableBlurChainRequest {
    /// The region's frame, in its pixels.
    double frameMinX = 0;
    double frameMinY = 0;
    double frameMaxX = 0;
    double frameMaxY = 0;
    /// The larger side used to bound the pyramid depth.
    double side = 0;
    /// Target pixel grid anchor used to keep pyramid alignment stable under translation.
    double anchorX = 0;
    double anchorY = 0;
    /// Extra alignment shift ceil(log2(bufferScale)) when rendering into a scaled buffer.
    int alignmentShift = 0;
    /// Maximum alignment exponent (defaults to `kVariableBlurAlignmentLevels`).
    int alignmentCap = kVariableBlurAlignmentLevels;
    /// Largest blur radius in the region's pixels.
    double largest = 0;
    /// Smallest blur radius, when base level skipping is permitted.
    std::optional<double> smallest;
};

std::optional<VariableBlurChain> variableBlurChain(const VariableBlurChainRequest &request);

/// Backend execution description for a variable blur: builds the binomial mip pyramid, then
/// composites each pixel from its mask-weighted Gaussian level of detail.
struct VariableBlurDraw {
    /// No mask is bound: returns a transparent surface of the drawable's size without drawing.
    bool transparent = false;
    /// Input content; samples outside its frame evaluate as transparent.
    std::shared_ptr<RenderContent> input;
    /// Mask and fill-mask contents (null if absent this frame).
    std::shared_ptr<RenderContent> mask;
    std::shared_ptr<RenderContent> fillMask;
    bool hasMask = false;
    bool hasFillMask = false;
    /// Pyramid layout in drawable pixels.
    VariableBlurChain chain;
    PixelFormat format = PixelFormat::Invalid;
    /// Target Gaussian sigmas in pixels (`kVariableBlurSigmaScale * radius`).
    float maxBlur = 0;
    float fillRadius = 0;
    /// Fill opacities, with darken and lighten normalized to sum to at most 1.
    float darkenOpacity = 0;
    float lightenOpacity = 0;
    float normalOpacity = 0;
    bool drawsFill = false;
    bool normalizesEdges = false;
    bool fade = false;
};

} // namespace ipr::rendering
