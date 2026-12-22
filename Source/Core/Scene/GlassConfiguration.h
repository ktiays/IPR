//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Scene/Color.h"

namespace ipr {

/// Signed SDF distances in points for a contribution ramp from zero to one.
/// Reversed endpoints reverse the ramp; equal endpoints form a step.
struct DistanceRange {
    float start;
    float end;
    bool operator==(const DistanceRange &) const = default;
};

/// Four signed SDF distances in points, paired with blur width factors.
struct BlurDistances {
    float first;
    float second;
    float third;
    float fourth;
    bool operator==(const BlurDistances &) const = default;
};

/// Local Gaussian width factors, each clamped to [0, 1]. These are not opacity.
struct BlurWidths {
    float first;
    float second;
    float third;
    float fourth;
    bool operator==(const BlurWidths &) const = default;
};

/// Rec. 709 luminance endpoint mapping with independent chroma saturation.
struct ColorTransfer {
    float white;
    float black;
    float saturation;
    bool operator==(const ColorTransfer &) const = default;
};

/// Signed displacement and interior band width in points. Positive amount samples
/// along the outward optical direction. A nonpositive height or zero amount disables it.
struct GlassInnerRefraction {
    double amount;
    double height;
    bool operator==(const GlassInnerRefraction &) const = default;
};

/// Secondary refracted ray mixed into the face by its distance mask times its opacity, after
/// the blur fill and before the face color, within the same silhouette.
struct GlassOuterRefraction {
    double amount;
    double height;
    DistanceRange distances;
    double opacity;
    bool operator==(const GlassOuterRefraction &) const = default;
};

struct GlassBlur {
    double radius;
    BlurDistances distances;
    BlurWidths widths;
    bool operator==(const GlassBlur &) const = default;
};

/// Unrefracted backdrop fill. Radius is in points, read from the blur chain as the face's radius is.
/// Darken, lighten, then normal blending use independent [0, 1] opacities; the fill is
/// blended into the face before the secondary ray and the face color.
struct GlassBlurFill {
    double radius;
    double darkenOpacity;
    double lightenOpacity;
    double normalOpacity;
    bool operator==(const GlassBlurFill &) const = default;
};

/// Analytic inner contour shadow. Width, Gaussian sigma and vertical offset use points.
/// Positive offset moves the ring toward increasing y. Mask 1 clips to the glass;
/// mask 0 retains the exterior ring. Zero opacity or width disables all ring work.
struct GlassRingShadow {
    double width;
    double blurRadius;
    double offset;
    double opacity;
    double mask;
    bool operator==(const GlassRingShadow &) const = default;
};

struct GlassDropShadow {
    double opacity;
    double radius;
    double offsetX;
    double offsetY;
    ipr::Color color;
    bool operator==(const GlassDropShadow &) const = default;
};

struct GlassFace {
    ColorTransfer colorTransfer;
    ipr::Color fillColor = {0, 0, 0, 0};
    double opacity;
    double maxLuminanceComplement = 0;
    bool operator==(const GlassFace &) const = default;
};

struct GlassBleed {
    double amount;
    double height;
    double blurRadius;
    double opacity;
    DistanceRange distances;
    ColorTransfer colorTransfer;
    bool darkenBlend;
    bool operator==(const GlassBleed &) const = default;
};

static inline GlassInnerRefraction defaultGlassInnerRefraction(void) {
    GlassInnerRefraction value = {-12, 20};
    return value;
}

static inline GlassOuterRefraction defaultGlassOuterRefraction(void) {
    GlassOuterRefraction value = {0, 0, {-1, 0}, 0};
    return value;
}

static inline GlassBlur defaultGlassBlur(void) {
    GlassBlur value = {0, {-40, -20, -8, -2}, {0, 0, 0, 0}};
    return value;
}

static inline GlassRingShadow defaultGlassRingShadow(void) {
    GlassRingShadow value = {0, 0, 0, 0, 1};
    return value;
}

static inline GlassDropShadow defaultGlassDropShadow(void) {
    GlassDropShadow value = {0, 0, 0, 0, {0, 0, 0, 0}};
    return value;
}

static inline GlassFace defaultGlassFace(void) {
    GlassFace value = {{1, 0, 1}, {0, 0, 0, 0}, 1, 0};
    return value;
}

static inline GlassBleed defaultGlassBleed(void) {
    GlassBleed value = {0, 0, 0, 0, {1, 0}, {1, 0.9f, 1.2f}, true};
    return value;
}

} // namespace ipr
