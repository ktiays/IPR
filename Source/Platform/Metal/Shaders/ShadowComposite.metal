//
//  Created by ktiays on 2026/10/7.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include <metal_stdlib>
#include "ShadowTypes.h"
#include "CompositeCoverage.h"
#include "AnalyticImage.h"
#include "GaussianMath.h"

using namespace metal;
using namespace ipr::shader;

static inline half roundedShadowCoverage(float2 coordinate, constant LayerShadowUniforms &u) {
    const float radius = length(coordinate);
    const float t = saturate(min(coordinate.x, coordinate.y) / max(coordinate.x, coordinate.y));
    const float4 a = u.coefficients[0];
    const float4 b = u.coefficients[1];
    const float radialPoly = ((((a.x * t + a.y) * t + a.z) * t + a.w) * t) + b.x;
    const float smoothSlope = b.y + (t * t * (3.0f - 2.0f * t)) * b.z;
    const float signedOffset = (radius - 1.0f - radius * (t * t) * radialPoly) * smoothSlope;
    return gaussianShadowFalloffHalf(signedOffset);
}

static inline half sampleGaussianShadowTable(texture2d<half> table, float2 uv) {
    constexpr sampler gaussianSampler(
        coord::normalized, address::clamp_to_edge, filter::linear, mip_filter::none
    );
    return table.sample(gaussianSampler, uv, level(0.0f)).r;
}

static inline half shadowSourceCoverage(float2 uv, constant LayerShadowUniforms &u) {
    if (u.sourceKind == LayerShadowSourceRectangle) {
        const half2 p = half2(uv);
        const half2 edgeCoverage = saturate((1.0h - abs(p)) / max(fwidth(p), half2(1e-4h)) + 0.5h);
        return edgeCoverage.x * edgeCoverage.y;
    }
    if (u.sourceKind == LayerShadowSourceCircular) {
        return circleImageCoverage(uv);
    }
    return supercircleImageCoverage(uv, u.sourceParameters.xy);
}

static inline float4 shadeLayerShadow(
    VertexOut in,
    texture2d<half> primary,
    texture2d<half> source,
    sampler maskSampler,
    constant RoundedClipData *clips,
    constant LayerShadowUniforms &u
) {
    const float2 localFrac = (in.position.xy - in.pixelMap.xy) * in.pixelMap.zw;
    const float2 uv = mix(in.atlasRect.xy, in.atlasRect.zw, localFrac);
    VertexOut clipInput = in;
    clipInput.opacity = 1.0f;
    const float clipCoverage = compositeCoverage(clipInput, clips);

    half mask = 1.0h;
    if (u.kind == LayerShadowRectangle) {
        mask = sampleGaussianShadowTable(primary, uv);
    } else if (u.kind == LayerShadowRounded) {
        mask = roundedShadowCoverage(uv, u);
    } else if (u.kind == LayerShadowPath) {
        mask = primary.sample(maskSampler, uv).r;
    }
    if (u.inverted != 0) {
        mask = 1.0h - mask;
    }

    half4 color = half4(u.color * in.opacity) * mask;
    if (u.punchout != 0) {
        const float2 sourceUV = mix(u.sourceRect.xy, u.sourceRect.zw, localFrac);
        const half originalMask = u.sourceKind == LayerShadowSourceNone
            ? source.sample(maskSampler, sourceUV).r
            : shadowSourceCoverage(sourceUV, u);
        color *= 1.0h - originalMask;
    }
    return float4(color) * clipCoverage;
}

fragment float4 layerShadowCompositeFragment(
    VertexOut in [[stage_in]],
    texture2d<half> primary [[texture(0)]],
    texture2d<half> source [[texture(1)]],
    sampler maskSampler [[sampler(0)]],
    constant RoundedClipData *clips [[buffer(0)]],
    constant LayerShadowUniforms &u [[buffer(1)]]
) {
    return shadeLayerShadow(in, primary, source, maskSampler, clips, u);
}

struct LayerShadowMeshVertex {
    float2 position;
    float2 primary;
    float2 source;
};

struct LayerShadowMeshOut {
    float4 position [[position]];
    float2 primary;
    float2 source;
    float4 edgeCoverage [[flat]];
    float4 pixelMap [[flat]];
    float2 localSize [[flat]];
    float opacity [[flat]];
    uint clipOffset [[flat]];
    uint clipCount [[flat]];
};

vertex LayerShadowMeshOut layerShadowMeshVertex(
    uint vertexId [[vertex_id]],
    constant LayerShadowMeshVertex *vertices [[buffer(0)]],
    constant InstanceData *instances [[buffer(1)]],
    constant float4 &positionTransform [[buffer(2)]],
    uint instanceId [[instance_id]]
) {
    const LayerShadowMeshVertex inputVertex = vertices[vertexId];
    constant InstanceData &instance = instances[instanceId];
    LayerShadowMeshOut out;
    out.position = float4(inputVertex.position * positionTransform.xy + positionTransform.zw, 0.0f, 1.0f);
    out.primary = inputVertex.primary;
    out.source = inputVertex.source;
    out.edgeCoverage = instance.edgeCoverage;
    out.pixelMap = instance.pixelMap;
    out.localSize = instance.localSize;
    out.opacity = instance.opacity;
    out.clipOffset = instance.clipOffset;
    out.clipCount = instance.clipCount;
    return out;
}

fragment float4 layerShadowMeshCompositeFragment(
    LayerShadowMeshOut in [[stage_in]],
    texture2d<half> primary [[texture(0)]],
    constant RoundedClipData *clips [[buffer(0)]],
    constant LayerShadowUniforms &u [[buffer(1)]]
) {
    VertexOut clipInput;
    clipInput.position = in.position;
    clipInput.pixelMap = in.pixelMap;
    clipInput.edgeCoverage = in.edgeCoverage;
    clipInput.localSize = in.localSize;
    clipInput.opacity = 1.0f;
    clipInput.clipOffset = in.clipOffset;
    clipInput.clipCount = in.clipCount;
    const float clipCoverage = compositeCoverage(clipInput, clips);

    const half primaryMask = u.kind == LayerShadowRectangle
        ? sampleGaussianShadowTable(primary, in.primary)
        : roundedShadowCoverage(in.primary, u);
    const half sourceMask = shadowSourceCoverage(in.source, u);
    const half4 color = half4(u.color * in.opacity) * primaryMask * (1.0h - sourceMask);
    return float4(color) * clipCoverage;
}
