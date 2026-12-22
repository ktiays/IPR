//
//  Created by ktiays on 2026/10/8.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include <metal_stdlib>
#include "CornerMaskTypes.h"
#include "AnalyticImage.h"

using namespace metal;
using namespace ipr::shader;

struct CornerMaskVertexOut {
    float4 position [[position]];
    float2 coordinate;
    float2 savedCoordinate;
};

vertex CornerMaskVertexOut cornerMaskVertex(
    uint vertexId [[vertex_id]],
    constant CornerMaskVertex *vertices [[buffer(0)]],
    constant float4 &projection [[buffer(1)]]
) {
    const CornerMaskVertex inputVertex = vertices[vertexId];
    CornerMaskVertexOut out;
    out.position = float4(inputVertex.position * projection.xy + projection.zw, 0.0f, 1.0f);
    out.coordinate = inputVertex.coordinate;
    out.savedCoordinate = inputVertex.savedCoordinate;
    return out;
}

static inline half cornerImageCoverage(float2 coordinate, constant CornerMaskParameters &u) {
    const float2 uv = u.clampsCoordinates != 0 ? clamp(coordinate, float2(-1.0f), float2(0.0f)) : coordinate;
    return u.continuous != 0 ? supercircleImageCoverage(uv, u.blend) : circleImageCoverage(uv);
}

fragment half4 cornerMaskTextureFragment(
    CornerMaskVertexOut in [[stage_in]],
    half4 destination [[color(0)]],
    texture2d<half> saved [[texture(0)]],
    constant CornerMaskParameters &u [[buffer(0)]]
) {
    constexpr sampler savedSampler(coord::pixel, address::clamp_to_edge, filter::nearest);
    const half coverage = cornerImageCoverage(in.coordinate, u);
    return mix(saved.sample(savedSampler, in.savedCoordinate), destination, coverage);
}

fragment half4 cornerMaskAttachmentFragment(
    CornerMaskVertexOut in [[stage_in]],
    half4 destination [[color(0)]],
    half4 saved [[color(1)]],
    constant CornerMaskParameters &u [[buffer(0)]]
) {
    return mix(saved, destination, cornerImageCoverage(in.coordinate, u));
}

fragment half4 cornerMaskMultiplyFragment(
    CornerMaskVertexOut in [[stage_in]],
    constant CornerMaskParameters &u [[buffer(0)]]
) {
    return half4(cornerImageCoverage(in.coordinate, u));
}

fragment half4 cornerMaskAddFragment(
    CornerMaskVertexOut in [[stage_in]],
    texture2d<half> saved [[texture(0)]],
    constant CornerMaskParameters &u [[buffer(0)]]
) {
    constexpr sampler savedSampler(coord::pixel, address::clamp_to_edge, filter::nearest);
    return saved.sample(savedSampler, in.savedCoordinate) * (1.0h - cornerImageCoverage(in.coordinate, u));
}

struct CornerMaskCopyOut {
    half4 saved [[color(1)]];
};

fragment CornerMaskCopyOut cornerMaskCopyFragment(
    CornerMaskVertexOut in [[stage_in]],
    half4 destination [[color(0)]]
) {
    CornerMaskCopyOut out;
    out.saved = destination;
    return out;
}
