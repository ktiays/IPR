//
//  Created by ktiays on 2026/10/10.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#include "Scene/Color.h"
#include <optional>

namespace ipr {

/// A two-component input.
struct GlassVector {
    double x = 0;
    double y = 0;
    bool operator==(const GlassVector &) const = default;
};

struct GlassBackgroundInputs {
    // Refraction.
    double innerRefractionAmount = -150;
    double innerRefractionHeight = 60;
    double outerRefractionAmount = 100;
    double outerRefractionHeight = 50;
    double refractionDistance0 = -11;
    double refractionDistance1 = -3;
    double refractionOpacity = 0.75;
    // Blur.
    double blurRadius = 30;
    double blurOpacity0 = 1;
    double blurOpacity1 = 0.1;
    double blurOpacity2 = 0.1;
    double blurOpacity3 = 0.4;
    double blurDistance0 = -450;
    double blurDistance1 = -3;
    double blurDistance2 = 0;
    double blurDistance3 = 0;
    // Blur fill.
    double blurFillBlurRadius = 0;
    double blurFillDarkenOpacity = 0;
    double blurFillLightenOpacity = 0;
    double blurFillNormalOpacity = 0;
    double bleedAmount = 400;
    double bleedHeight = 500;
    double bleedBlurRadius = 100;
    std::optional<double> bleedOpacity;
    double bleedDistance0 = -400;
    double bleedDistance1 = -42;
    double bleedColorMatrixWhite = 1;
    double bleedColorMatrixBlack = 0;
    double bleedColorMatrixSaturation = 1;
    Color bleedColorMatrixFillColor = {0, 0, 0, 0};
    bool bleedDarkenBlend = false;
    // Face (`faceColorMatrixMaxLumaSDR` defaults to `faceColorMatrixMaxLuma`).
    double faceColorMatrixWhite = 1;
    double faceColorMatrixBlack = 0;
    double faceColorMatrixSaturation = 1;
    Color faceColorMatrixFillColor = {0, 0, 0, 0};
    double faceOpacity = 1;
    double faceColorMatrixMaxLuma = 1;
    std::optional<double> faceColorMatrixMaxLumaSDR;
    // Drop shadow.
    double shadowOpacity = 1;
    double shadowRadius = 25;
    GlassVector shadowOffset = {0, 10};
    double shadowAmount = 200;
    double shadowHeight = 250;
    double shadowDistanceOffset = -50;
    double shadowBlurRadius = 25;
    double shadowVibrancyContribution = 1;
    double shadowColorMatrixWhite = 1;
    double shadowColorMatrixBlack = 0;
    double shadowColorMatrixSaturation = 1;
    Color shadowColorMatrixFillColor = {0, 0, 0, 0};
    double sdrShadowOpacity = 0;
    double maxHeadroom = 1.2;
    // Ring shadow.
    double ringShadowStrokeWidth = 0;
    double ringShadowBlurRadius = 0;
    double ringShadowOpacity = 0;
    double ringShadowMask = 1;
    double ringShadowOffset = 0;
    // Key-fill highlight (`keyFillHighlightSpreadSDR` defaults to `keyFillHighlightSpread`).
    double keyFillHighlightHeight = 0;
    double keyFillHighlightAngle = 0;
    double keyFillHighlightSpread = 0;
    std::optional<double> keyFillHighlightSpreadSDR;
    double keyFillHighlightAmount = 0;
    double keyFillHighlightEffectOffset = 0;
    double keyFillHighlightColorBias = 0;
    // Chromatic aberration.
    double aberrationAmount = 0;
    double aberrationHeight = 20;
    double aberrationOffset = 0;
    double aberrationAngle = 0;
    // SDR holding tone and clamp.
    bool sdrHoldingToneEnabled = false;
    double sdrGradientDistance0 = -2.5;
    double sdrGradientDistance1 = -1.5;
    double sdrHoldingToneWhite = 0.97;
    double clamp = 0;
    bool clampPreserveHue = false;

    bool operator==(const GlassBackgroundInputs &) const = default;

    /// Effective bleed opacity, defaulting to 0.2 when unset.
    double renderedBleedOpacity() const {
        return bleedOpacity.value_or(0.2);
    }

    double bleedBlurRadiusRead() const {
        return bleedOpacity.value_or(1) > 0 ? bleedBlurRadius * 0.5 : 0;
    }

    double shadowVibrancyContributionRead() const {
        return shadowOpacity > 0 ? shadowVibrancyContribution : 0;
    }

    double shadowBlurRadiusRead() const {
        return shadowVibrancyContributionRead() > 0 ? shadowBlurRadius * 0.5 : 0;
    }

    double blurFillBlurRadiusRead() const {
        return blurFillDarkenOpacity > 0 || blurFillLightenOpacity > 0 || blurFillNormalOpacity > 0
                   ? blurFillBlurRadius
                   : 0;
    }
};

} // namespace ipr
