//
//  Created by ktiays on 2026/10/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#include <metal_stdlib>
#include "ShaderTypes.h"
#include "SDFElement.h"
using namespace metal;
using namespace ipr::shader;

// Shared coordinate mapping, nine-part region classification, and inline SDF evaluation
// for glass background (`GlassBackground.metal`) and foreground (`GlassForeground.metal`) passes.

struct GlassPartRegion {
    bool insideElement;
    bool useBox;
    bool perCorner;
};

template <typename T>
static inline vec<T, 4> glassElement(float2 p, bool useBox, bool perCorner, SDFFieldInput field) {
    const float4 texel = sdfElementTexelT<T>(
        p, field.halfSize, field.radii, field.blend, perCorner && !useBox, field.ovalization, field.gradientMatrix, useBox
    );
    return vec<T, 4>(texel);
}

static inline GlassPartRegion glassPartRegion(float2 p, constant GlassDrawUniforms &draw) {
    const float2 a = abs(p);
    const bool perCorner = draw.perCorner != 0;
    if (any(a > draw.partHalfExtent)) {
        if (draw.outerParts != 0 && all(p >= draw.outerRect.xy) && all(p <= draw.outerRect.zw)) {
            return {false, false, perCorner};
        }
        discard_fragment();
        return {false, false, perCorner};
    }
    if (draw.nineParts == 0) {
        return {true, false, perCorner};
    }
    const bool cornerX = a.x >= draw.partInner.x;
    const bool cornerY = a.y >= draw.partInner.y;
    if (cornerX && cornerY) {
        return {true, false, perCorner};
    }
    if (!cornerX && !cornerY && draw.drawsCenter == 0) {
        discard_fragment();
    }
    return {true, true, perCorner};
}

/// Maps target pixel coordinates to normalized backdrop source coordinates.
static inline float2 glassSourcePoint(float2 position, constant GlassDrawUniforms &draw) {
    return position * draw.sourceMap.xy + draw.sourceMap.zw;
}

static inline bool glassInsideQuad(float2 position, constant GlassDrawUniforms &draw) {
    return all(position >= draw.quad.xy) && all(position < draw.quad.zw);
}

static inline float2 glassSDFPoint(float2 position, constant GlassDrawUniforms &draw) {
    return float2(dot(draw.field.elementMatrix.xz, position), dot(draw.field.elementMatrix.yw, position)) +
           draw.field.elementOffset;
}
