//
//  Created by ktiays on 2026/10/10.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#include "Rendering/BlurKernel.h"
#include "Scene/GlassBackgroundInputs.h"
#include <array>
#include <cstddef>
#include <cstdint>

namespace ipr::rendering {

inline constexpr uint32_t kGlassFlagRefraction = 1u << 0;
inline constexpr uint32_t kGlassFlagBlurFill = 1u << 1;
inline constexpr uint32_t kGlassFlagBleed = 1u << 2;
inline constexpr uint32_t kGlassFlagRimHighlight = 1u << 3;
inline constexpr uint32_t kGlassFlagRingShadow = 1u << 4;
inline constexpr uint32_t kGlassFlagDropShadow = 1u << 5;
inline constexpr uint32_t kGlassFlagDispersion = 1u << 6;
inline constexpr uint32_t kGlassFlagSkipsBaseLevel = 1u << 7;

/// Unified 16-byte-aligned uniform payload for the glass background optical shader.
/// Identical layout across C++, Metal, Vulkan (std430), WebGPU (storage), and WebGL (std140).
struct alignas(16) GlassBackgroundParams {
    /// Linear mapping from shape-space normal to source UV offset: [m00, m01, m10, m11].
    std::array<float, 4> uvMatrix{};
    /// Inner and outer bevel refraction: [innerAmount, innerHeight, outerAmount, outerHeight].
    std::array<float, 4> refraction{};
    /// Outer refraction blend range, opacity, and scaled blur radius:
    /// [outerDistStart, outerDistEnd, outerOpacity, baseBlurRadius].
    std::array<float, 4> outerAndBlur{};
    /// Four distance knots controlling layered blur width.
    std::array<float, 4> blurDistances{};
    /// Direct blur width weights at the four distance knots.
    std::array<float, 4> blurWidths{};
    /// Blur-fill pass: [fillBlurRadius, darkenOpacity, lightenOpacity, normalOpacity].
    std::array<float, 4> blurFill{};
    /// Face 3x4 affine RGB color transfer rows (xyz = weights, w = bias).
    std::array<float, 4> faceMatrix0{};
    std::array<float, 4> faceMatrix1{};
    std::array<float, 4> faceMatrix2{};
    /// Face opacity, luminance ceiling (0..1, 1 = disabled), tone clamp limit, preserve-hue flag.
    std::array<float, 4> faceAndClamp{};
    /// Edge bleed 3x4 affine RGB color transfer rows.
    std::array<float, 4> bleedMatrix0{};
    std::array<float, 4> bleedMatrix1{};
    std::array<float, 4> bleedMatrix2{};
    /// Edge bleed geometry: [bleedAmount, bleedHeight, bleedBlurRadius, bleedOpacity].
    std::array<float, 4> bleedParams{};
    /// Edge bleed distance range and polarity: [distStart, distEnd, darkenMode (1=darken, 0=lighten), 0].
    std::array<float, 4> bleedBand{};
    /// Spectral dispersion: [aberrationAmount, aberrationHeight, aberrationOffset, 0].
    std::array<float, 4> dispersion{};
    /// Precomputed directions: [aberrationCos, aberrationSin, rimDirX, rimDirY].
    std::array<float, 4> directions{};
    /// Rim highlight geometry: [height, offset, cosSpread, amount].
    std::array<float, 4> rimGeometry{};
    /// Rim highlight styling: [colorBias, exteriorExtendFlag, 0, 0].
    std::array<float, 4> rimStyle{};
    /// Ring shadow geometry: [offsetX, offsetY, strokeWidth, blurRadius].
    std::array<float, 4> ringGeometry{};
    /// Ring shadow styling: [opacity, interiorMask, 0, 0].
    std::array<float, 4> ringStyle{};
    /// Drop shadow geometry: [offsetX, offsetY, radius, opacity].
    std::array<float, 4> shadowGeometry{};
    /// Drop shadow backdrop sampling: [refractAmount, refractHeight, distanceOffset, blurRadius].
    std::array<float, 4> shadowBackdrop{};
    /// Drop shadow 3x4 affine RGB color transfer rows.
    std::array<float, 4> shadowMatrix0{};
    std::array<float, 4> shadowMatrix1{};
    std::array<float, 4> shadowMatrix2{};
    /// Drop shadow blend: [backdropContribution, fillAlpha, 0, 0].
    std::array<float, 4> shadowBlend{};
    /// EDR tone hold: [opacity, distStart, distEnd, whiteLevel].
    std::array<float, 4> toneHold{};
    /// Feature enable bitmask in flags[0].
    std::array<uint32_t, 4> flags{};
};

static_assert(sizeof(GlassBackgroundParams) == 29 * 16);

struct GlassLinearTransform {
    double m11 = 1;
    double m12 = 0;
    double m21 = 0;
    double m22 = 1;
};

/// Contextual rendering parameters supplied alongside the glass background filter's inputs.
struct GlassBackgroundContext {
    GlassLinearTransform transform;
    bool generalTransform = false;
    double uniformScale = 1;
    double m44 = 1;
    float sourceScale = 1;
    float shapeScale = 1;
    int sourceWidth = 1;
    int sourceHeight = 1;
    int shapeWidth = 1;
    int shapeHeight = 1;
    bool sdf = false;
    bool skipsBaseLevel = false;
    GlassLinearTransform sdfTransform;
    float headroom = 1;
    float clampDenominator = 1;
};

/// Prepared glass background draw parameters and SDF geometry extents.
struct GlassBackgroundDraw {
    GlassBackgroundParams params;
    double sdfGrow = 0;
    double sdfShadowOutset = 0;
    GlassVector sdfShadowOffset;
    double sdfRingOutset = 0;
    GlassVector sdfRingOffset;
};

GlassBackgroundDraw
glassBackgroundRender(const GlassBackgroundInputs &inputs, const GlassBackgroundContext &context);

std::array<float, 20> yccComposite(float white, float black, float saturation, Color fill);

struct GlassRect {
    double x = 0;
    double y = 0;
    double width = 0;
    double height = 0;
};

GlassRect glassBackgroundTextureQuad(const GlassBackgroundInputs &inputs, GlassRect bounds);

} // namespace ipr::rendering
