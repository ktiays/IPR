//
//  Created by ktiays on 2026/10/10.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/GlassBackgroundRender.h"
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <numbers>

namespace ipr::rendering {
namespace {

std::array<float, 20> multiplyColorMatrices(const std::array<float, 20> &a, const std::array<float, 20> &b) {
    std::array<float, 20> out{};
    for (int row = 0; row < 4; ++row) {
        for (int col = 0; col < 4; ++col) {
            float sum = 0.0f;
            for (int k = 0; k < 4; ++k) {
                sum += a[5 * row + k] * b[5 * k + col];
            }
            out[5 * row + col] = sum;
        }
        float bias = a[5 * row + 4];
        for (int k = 0; k < 4; ++k) {
            bias += a[5 * row + k] * b[5 * k + 4];
        }
        out[5 * row + 4] = bias;
    }
    return out;
}

// Rec. 709 RGB <-> YCbCr (centered chroma at 0.5).
constexpr std::array<float, 20> kRGBToYCC{
    0.2126f, 0.7152f, 0.0722f, 0.0f, 0.0f,
    -0.1146f, -0.3854f, 0.5f, 0.0f, 0.5f,
    0.5f, -0.4542f, -0.0458f, 0.0f, 0.5f,
    0.0f, 0.0f, 0.0f, 1.0f, 0.0f,
};
constexpr std::array<float, 20> kYCCToRGB{
    1.0f, 0.0f, 1.5748f, 0.0f, -0.7874f,
    1.0f, -0.187324f, -0.468124f, 0.0f, 0.327724f,
    1.0f, 1.8556f, 0.0f, 0.0f, -0.9278f,
    0.0f, 0.0f, 0.0f, 1.0f, 0.0f,
};

std::array<float, 4> matrixRow(const std::array<float, 20> &m, int row) {
    return {m[5 * row], m[5 * row + 1], m[5 * row + 2], m[5 * row + 4]};
}

float clamp01(float value) {
    return std::clamp(value, 0.0f, 1.0f);
}

GlassRect outsetRect(GlassRect rect, double amount) {
    if (!(std::max(rect.width, rect.height) < DBL_MAX) || !(std::min(rect.width, rect.height) > 0.0)) {
        return rect;
    }
    rect.x -= amount;
    rect.y -= amount;
    const double width = rect.width + 2.0 * amount;
    const double height = rect.height + 2.0 * amount;
    if (std::min(width, height) > 0.0) {
        rect.width = width;
        rect.height = height;
    } else {
        rect.width = 0.0;
        rect.height = 0.0;
    }
    return rect;
}

bool isEmptyRect(GlassRect rect) {
    return !(rect.width > 0.0) || !(rect.height > 0.0);
}

GlassRect uniteRects(GlassRect a, GlassRect b) {
    if (isEmptyRect(b)) {
        return a;
    }
    if (isEmptyRect(a)) {
        return b;
    }
    const double x = std::fmin(a.x, b.x);
    const double y = std::fmin(a.y, b.y);
    const double maxX = std::fmax(a.x + a.width, b.x + b.width);
    const double maxY = std::fmax(a.y + a.height, b.y + b.height);
    return {x, y, maxX - x, maxY - y};
}

double ringExpansion(const GlassBackgroundInputs &inputs) {
    const double mask = std::min(inputs.ringShadowMask, 0.0);
    return gaussianExpansionFactor(inputs.ringShadowOpacity * (1.0 - mask));
}

} // namespace

std::array<float, 20> yccComposite(float white, float black, float saturation, Color fill) {
    std::array<float, 20> luma{};
    luma[0] = white - black;
    luma[4] = black;
    luma[6] = 1.0f;
    luma[12] = 1.0f;
    luma[18] = 1.0f;

    const float chromaOffset = static_cast<float>(0.5 - 0.5 * static_cast<double>(saturation));
    std::array<float, 20> chroma{};
    chroma[0] = 1.0f;
    chroma[6] = saturation;
    chroma[9] = chromaOffset;
    chroma[12] = saturation;
    chroma[14] = chromaOffset;
    chroma[18] = 1.0f;

    std::array<float, 20> m =
        multiplyColorMatrices(kYCCToRGB, multiplyColorMatrices(chroma, multiplyColorMatrices(luma, kRGBToYCC)));
    const float keep = 1.0f - fill.alpha;
    for (float &value : m) {
        value *= keep;
    }
    m[4] += fill.red;
    m[9] += fill.green;
    m[14] += fill.blue;
    m[18] += fill.alpha;
    return m;
}

GlassBackgroundDraw
glassBackgroundRender(const GlassBackgroundInputs &in, const GlassBackgroundContext &context) {
    GlassBackgroundDraw draw;
    auto &p = draw.params;
    const auto &t = context.transform;

    // Effective linear scale along the larger transform axis.
    double maxScale = context.uniformScale;
    if (context.generalTransform) {
        double col0Sq = t.m11 * t.m11 + t.m12 * t.m12;
        double col1Sq = t.m21 * t.m21 + t.m22 * t.m22;
        if (context.m44 != 1.0) {
            const double invW2 = 1.0 / (context.m44 * context.m44);
            col0Sq *= invW2;
            col1Sq *= invW2;
        }
        maxScale = std::max(std::sqrt(col0Sq), std::sqrt(col1Sq));
    }

    const float a = static_cast<float>(t.m11);
    const float b = static_cast<float>(t.m12);
    const float c = static_cast<float>(t.m21);
    const float d = static_cast<float>(t.m22);

    // Map shadow and ring offsets into the shape evaluation space (SDF points or normalized shape UV).
    const float shadowX = static_cast<float>(in.shadowOffset.x);
    const float shadowY = static_cast<float>(in.shadowOffset.y);
    const float ringY = static_cast<float>(in.ringShadowOffset);
    std::array<float, 2> shadowOffsetMapped{};
    std::array<float, 2> ringOffsetMapped{};
    if (context.sdf) {
        const auto &n = context.sdfTransform;
        const float n00 = static_cast<float>(n.m11);
        const float n01 = static_cast<float>(n.m12);
        const float n10 = static_cast<float>(n.m21);
        const float n11 = static_cast<float>(n.m22);
        if (a != n00 || b != n01 || c != n10 || d != n11) {
            const float invDet = 1.0f / (n00 * n11 - n10 * n01);
            const float r00 = (a * n11 - b * n10) * invDet;
            const float r01 = (b * n00 - a * n01) * invDet;
            const float r10 = (c * n11 - d * n10) * invDet;
            const float r11 = (d * n00 - c * n01) * invDet;
            shadowOffsetMapped = {-(r00 * shadowX + r10 * shadowY), -(r01 * shadowX + r11 * shadowY)};
            ringOffsetMapped = {-r10 * ringY, -r11 * ringY};
        } else {
            shadowOffsetMapped = {-shadowX, -shadowY};
            ringOffsetMapped = {0.0f, -ringY};
        }
    } else {
        const float px = a * shadowX + c * shadowY;
        const float py = b * shadowX + d * shadowY;
        const float sw = static_cast<float>(context.shapeWidth);
        const float sh = static_cast<float>(context.shapeHeight);
        shadowOffsetMapped = {-px * context.shapeScale / sw, -py * context.shapeScale / sh};
        const float ringScaled = -ringY * context.shapeScale;
        ringOffsetMapped = {c * ringScaled / sw, d * ringScaled / sh};
    }

    // Headroom blend factor in [0, 1] between SDR and HDR target parameters.
    const float maxHeadroom = static_cast<float>(in.maxHeadroom);
    float headroomRatio = 1.0f;
    if (maxHeadroom > 1.0f) {
        const float clampedHeadroom = std::clamp(context.headroom, 1.0f, maxHeadroom);
        headroomRatio = (clampedHeadroom - 1.0f) / (maxHeadroom - 1.0f);
    }

    // Color transfer matrices for face, bleed, and drop shadow.
    const auto faceMat = yccComposite(
        static_cast<float>(in.faceColorMatrixWhite),
        static_cast<float>(in.faceColorMatrixBlack),
        static_cast<float>(in.faceColorMatrixSaturation),
        in.faceColorMatrixFillColor
    );
    const auto bleedMat = yccComposite(
        static_cast<float>(in.bleedColorMatrixWhite),
        static_cast<float>(in.bleedColorMatrixBlack),
        static_cast<float>(in.bleedColorMatrixSaturation),
        in.bleedColorMatrixFillColor
    );
    Color shadowFill = in.shadowColorMatrixFillColor;
    const float sdrExtraShadow = static_cast<float>(in.sdrShadowOpacity);
    if (sdrExtraShadow > 0.0f) {
        shadowFill.alpha += sdrExtraShadow * (1.0f - headroomRatio);
    }
    const auto shadowMat = yccComposite(
        static_cast<float>(in.shadowColorMatrixWhite),
        static_cast<float>(in.shadowColorMatrixBlack),
        static_cast<float>(in.shadowColorMatrixSaturation),
        shadowFill
    );

    const float srcW = static_cast<float>(context.sourceWidth);
    const float srcH = static_cast<float>(context.sourceHeight);
    p.uvMatrix = {
        a * context.sourceScale / srcW,
        c * context.sourceScale / srcW,
        b * context.sourceScale / srcH,
        d * context.sourceScale / srcH,
    };

    // Scale point-space blur radii into target Gaussian sigma in level-0 texels (sigma = 2 * radius).
    const float blurScale = static_cast<float>(static_cast<double>(context.sourceScale) * 2.0 * maxScale);
    const float baseBlur = static_cast<float>(in.blurRadius) * blurScale;
    const float bleedBlur = static_cast<float>(in.bleedBlurRadiusRead()) * blurScale;
    const float shadowBlur = static_cast<float>(in.shadowBlurRadiusRead()) * blurScale;
    const float fillBlur = static_cast<float>(in.blurFillBlurRadiusRead()) * blurScale;

    p.refraction = {
        static_cast<float>(in.innerRefractionAmount),
        static_cast<float>(in.innerRefractionHeight),
        static_cast<float>(in.outerRefractionAmount),
        static_cast<float>(in.outerRefractionHeight),
    };
    p.outerAndBlur = {
        static_cast<float>(in.refractionDistance0),
        static_cast<float>(in.refractionDistance1),
        clamp01(static_cast<float>(in.refractionOpacity)),
        baseBlur,
    };

    // Sort the 4 (distance, width) blur knots in ascending distance order so the shader
    // can interpolate directly over monotonic intervals.
    std::array<std::pair<float, float>, 4> blurKnots{{
        {static_cast<float>(in.blurDistance0), static_cast<float>(in.blurOpacity0)},
        {static_cast<float>(in.blurDistance1), static_cast<float>(in.blurOpacity1)},
        {static_cast<float>(in.blurDistance2), static_cast<float>(in.blurOpacity2)},
        {static_cast<float>(in.blurDistance3), static_cast<float>(in.blurOpacity3)},
    }};
    std::stable_sort(blurKnots.begin(), blurKnots.end(), [](const auto &lhs, const auto &rhs) {
        return lhs.first < rhs.first;
    });
    p.blurDistances = {blurKnots[0].first, blurKnots[1].first, blurKnots[2].first, blurKnots[3].first};
    p.blurWidths = {blurKnots[0].second, blurKnots[1].second, blurKnots[2].second, blurKnots[3].second};

    float fillLighten = clamp01(static_cast<float>(in.blurFillLightenOpacity));
    float fillDarken = clamp01(static_cast<float>(in.blurFillDarkenOpacity));
    const float fillNormal = clamp01(static_cast<float>(in.blurFillNormalOpacity));
    const float fillDualSum = fillLighten + fillDarken;
    if (fillDualSum > 1.0f) {
        fillLighten /= fillDualSum;
        fillDarken /= fillDualSum;
    }
    p.blurFill = {fillBlur, fillDarken, fillLighten, fillNormal};

    p.faceMatrix0 = matrixRow(faceMat, 0);
    p.faceMatrix1 = matrixRow(faceMat, 1);
    p.faceMatrix2 = matrixRow(faceMat, 2);

    const float maxLuma = static_cast<float>(in.faceColorMatrixMaxLuma);
    const float sdrMaxLuma = static_cast<float>(in.faceColorMatrixMaxLumaSDR.value_or(maxLuma));
    const float effectiveMaxLuma = std::clamp(sdrMaxLuma + (maxLuma - sdrMaxLuma) * headroomRatio, 0.0f, 1.0f);
    const float clampLimit =
        in.clamp > 0.0 ? std::pow(static_cast<float>(in.clamp), 1.0f / context.clampDenominator) : 0.0f;
    p.faceAndClamp = {
        clamp01(static_cast<float>(in.faceOpacity)),
        effectiveMaxLuma,
        clampLimit,
        in.clampPreserveHue ? 1.0f : 0.0f,
    };

    p.bleedMatrix0 = matrixRow(bleedMat, 0);
    p.bleedMatrix1 = matrixRow(bleedMat, 1);
    p.bleedMatrix2 = matrixRow(bleedMat, 2);
    const float bleedOpacity = clamp01(static_cast<float>(in.renderedBleedOpacity()));
    p.bleedParams = {
        static_cast<float>(in.bleedAmount),
        static_cast<float>(in.bleedHeight),
        bleedBlur,
        bleedOpacity,
    };
    p.bleedBand = {
        static_cast<float>(in.bleedDistance0),
        static_cast<float>(in.bleedDistance1),
        in.bleedDarkenBlend ? 1.0f : 0.0f,
        0.0f,
    };

    const float aberrationAmount = static_cast<float>(in.aberrationAmount);
    p.dispersion = {
        aberrationAmount,
        static_cast<float>(in.aberrationHeight),
        static_cast<float>(in.aberrationOffset),
        0.0f,
    };

    const float spread = static_cast<float>(in.keyFillHighlightSpread);
    const float spreadSDR = static_cast<float>(in.keyFillHighlightSpreadSDR.value_or(spread));
    const float effectiveSpread = spreadSDR + (spread - spreadSDR) * headroomRatio;
    const float rimHeight = static_cast<float>(in.keyFillHighlightHeight);
    const float rimOffset = static_cast<float>(in.keyFillHighlightEffectOffset);
    const float rimAmount = clamp01(static_cast<float>(in.keyFillHighlightAmount));
    p.directions = {
        std::cos(static_cast<float>(in.aberrationAngle)),
        std::sin(static_cast<float>(in.aberrationAngle)),
        static_cast<float>(std::sin(in.keyFillHighlightAngle)),
        static_cast<float>(-std::cos(in.keyFillHighlightAngle)),
    };
    p.rimGeometry = {rimHeight, rimOffset, std::cos(effectiveSpread), rimAmount};
    p.rimStyle = {
        static_cast<float>(in.keyFillHighlightColorBias),
        rimOffset < 0.0f ? 1.0f : 0.0f,
        0.0f,
        0.0f,
    };

    const float ringOpacity = clamp01(static_cast<float>(in.ringShadowOpacity));
    p.ringGeometry = {
        ringOffsetMapped[0],
        ringOffsetMapped[1],
        static_cast<float>(in.ringShadowStrokeWidth),
        static_cast<float>(in.ringShadowBlurRadius),
    };
    p.ringStyle = {ringOpacity, static_cast<float>(in.ringShadowMask), 0.0f, 0.0f};

    const float shadowOpacity = clamp01(static_cast<float>(in.shadowOpacity));
    const float shadowContribution = static_cast<float>(in.shadowVibrancyContributionRead());
    p.shadowGeometry = {
        shadowOffsetMapped[0],
        shadowOffsetMapped[1],
        static_cast<float>(in.shadowRadius),
        shadowOpacity,
    };
    p.shadowBackdrop = {
        static_cast<float>(in.shadowAmount),
        static_cast<float>(in.shadowHeight),
        static_cast<float>(in.shadowDistanceOffset),
        shadowBlur,
    };
    p.shadowMatrix0 = matrixRow(shadowMat, 0);
    p.shadowMatrix1 = matrixRow(shadowMat, 1);
    p.shadowMatrix2 = matrixRow(shadowMat, 2);
    p.shadowBlend = {shadowContribution, shadowFill.alpha, 0.0f, 0.0f};
    const float holdOpacity = in.sdrHoldingToneEnabled && context.headroom > 1.0f ? headroomRatio : 0.0f;
    p.toneHold = {
        holdOpacity,
        static_cast<float>(in.sdrGradientDistance0),
        static_cast<float>(in.sdrGradientDistance1),
        static_cast<float>(in.sdrHoldingToneWhite),
    };

    uint32_t featureBits = 0u;
    const bool variableBlur = baseBlur != 0.0f &&
        (p.blurWidths[0] != p.blurWidths[1] || p.blurWidths[1] != p.blurWidths[2] ||
         p.blurWidths[2] != p.blurWidths[3]);
    if (p.refraction[0] != 0.0f || p.refraction[2] != 0.0f || variableBlur) {
        featureBits |= kGlassFlagRefraction;
    }
    if (fillNormal > 0.0f || fillDarken > 0.0f || fillLighten > 0.0f) {
        featureBits |= kGlassFlagBlurFill;
    }
    if (bleedOpacity > 0.0f) {
        featureBits |= kGlassFlagBleed;
    }
    if (rimHeight > 0.0f && rimAmount > 0.0f) {
        featureBits |= kGlassFlagRimHighlight;
    }
    if (ringOpacity > 0.0f) {
        featureBits |= kGlassFlagRingShadow;
    }
    if (shadowOpacity > 0.0f) {
        featureBits |= kGlassFlagDropShadow;
    }
    if (aberrationAmount != 0.0f) {
        featureBits |= kGlassFlagDispersion;
    }
    if (context.skipsBaseLevel) {
        featureBits |= kGlassFlagSkipsBaseLevel;
    }
    p.flags = {featureBits, 0u, 0u, 0u};

    draw.sdfGrow = -(maxScale * static_cast<double>(rimOffset));
    draw.sdfShadowOutset = 2.0 * in.shadowRadius;
    draw.sdfShadowOffset = {-static_cast<double>(shadowOffsetMapped[0]), -static_cast<double>(shadowOffsetMapped[1])};
    if (in.ringShadowMask < 1.0) {
        draw.sdfRingOutset = in.ringShadowBlurRadius * std::numbers::sqrt2 * ringExpansion(in);
        draw.sdfRingOffset = {-static_cast<double>(ringOffsetMapped[0]), -static_cast<double>(ringOffsetMapped[1])};
    }
    return draw;
}

GlassRect glassBackgroundTextureQuad(const GlassBackgroundInputs &inputs, GlassRect bounds) {
    GlassRect quad = uniteRects(bounds, outsetRect(bounds, -inputs.keyFillHighlightEffectOffset));
    GlassRect shadow = outsetRect(bounds, inputs.shadowRadius * gaussianExpansionFactor(inputs.shadowOpacity));
    shadow.x += inputs.shadowOffset.x;
    shadow.y += inputs.shadowOffset.y;
    quad = uniteRects(quad, shadow);
    if (inputs.ringShadowMask < 1.0) {
        GlassRect ring =
            outsetRect(bounds, inputs.ringShadowBlurRadius * std::numbers::sqrt2 * ringExpansion(inputs));
        ring.y += inputs.ringShadowOffset;
        quad = uniteRects(quad, ring);
    }
    return quad;
}

} // namespace ipr::rendering
