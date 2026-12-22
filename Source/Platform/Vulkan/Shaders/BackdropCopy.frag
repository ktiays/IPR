//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#version 450

layout(constant_id = 0) const uint kDownsampleMode = 0u;

const uint kBackdropDownsampleNone = 0u;
const uint kBackdropDownsampleFourTaps = 1u;

layout(set = 0, binding = 0) uniform sampler2D source;

layout(std430, set = 0, binding = 2) readonly buffer UniformBuffer {
    vec2 targetSize;
    vec2 sourceSize;
    vec4 offsets[4];
    vec4 weights;
} u;

layout(location = 0) in vec2 inTexcoord;
layout(location = 0) out vec4 outColor;

void main() {
    if (kDownsampleMode == kBackdropDownsampleNone) {
        outColor = textureLod(source, inTexcoord, 0.0);
        return;
    }
    vec2 texel = 1.0 / u.sourceSize;
    if (kDownsampleMode == kBackdropDownsampleFourTaps) {
        vec4 sum = vec4(0.0);
        for (int index = 0; index < 4; ++index) {
            sum = fma(
                textureLod(source, inTexcoord + u.offsets[index].xy * texel, 0.0),
                vec4(u.weights[index]),
                sum
            );
        }
        outColor = sum;
        return;
    }
    const vec2 signs[4] = vec2[4](
        vec2(1.0, 1.0),
        vec2(1.0, -1.0),
        vec2(-1.0, 1.0),
        vec2(-1.0, -1.0)
    );
    vec4 sum = vec4(0.0);
    for (int signIndex = 0; signIndex < 4; ++signIndex) {
        for (int index = 0; index < 4; ++index) {
            vec2 offset = u.offsets[index].xy * signs[signIndex];
            sum = fma(
                textureLod(source, inTexcoord + offset * texel, 0.0),
                vec4(1.0 / 16.0),
                sum
            );
        }
    }
    outColor = sum;
}
