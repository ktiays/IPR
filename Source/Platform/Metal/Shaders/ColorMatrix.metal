//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include <metal_stdlib>

#include "ColorOperation.h"
#include "ShaderTypes.h"

using namespace metal;
using namespace ipr::shader;

template <typename T>
static inline float4 colorMatrixStage(float4 color, constant ColorMatrixUniforms &u) {
    const vec<T, 4> result = colorOperation<T>(vec<T, 4>(color), u.columns, u.operation);
    return float4(result * vec<T, 4>(u.color));
}

fragment float4 colorMatrixFragment(
    FullScreenVertexOut in [[stage_in]],
    texture2d<float, access::sample> input [[texture(0)]],
    sampler textureSampler [[sampler(0)]],
    constant ColorMatrixUniforms &u [[buffer(0)]]
) {
    return colorMatrixStage<float>(sampleInput(input, textureSampler, u.input, in.position.xy), u);
}

fragment float4 colorMatrixHalfFragment(
    FullScreenVertexOut in [[stage_in]],
    texture2d<float, access::sample> input [[texture(0)]],
    sampler textureSampler [[sampler(0)]],
    constant ColorMatrixUniforms &u [[buffer(0)]]
) {
    return colorMatrixStage<half>(sampleInput(input, textureSampler, u.input, in.position.xy), u);
}

fragment float4 colorMatrixInPlaceFragment(
    FullScreenVertexOut in [[stage_in]],
    float4 destination [[color(0)]],
    constant ColorMatrixUniforms &u [[buffer(0)]]
) {
    return colorMatrixStage<float>(destination, u);
}

fragment float4 colorMatrixInPlaceHalfFragment(
    FullScreenVertexOut in [[stage_in]],
    float4 destination [[color(0)]],
    constant ColorMatrixUniforms &u [[buffer(0)]]
) {
    return colorMatrixStage<half>(destination, u);
}
