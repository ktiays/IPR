//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#version 450
#extension GL_GOOGLE_include_directive : require

#include "Sampling.glsl"

struct BlurInputRegion {
    vec4 atlasRect;
    vec4 sampleRect;
    vec2 frameMin;
    vec2 frameMax;
};

layout(set = 0, binding = 0) uniform sampler2D texture0;

layout(std430, set = 0, binding = 1) readonly buffer BlurSourceBuffer {
    BlurInputRegion inputRegion;
    ivec2 anchor;
    ivec2 targetOrigin;
    ivec2 targetSize;
    ivec2 padding;
} source;

layout(location = 0) out vec4 outColor;

void main() {
    ivec2 p = ivec2(floor(gl_FragCoord.xy));
    if (any(greaterThanEqual(p, source.targetSize))) {
        outColor = vec4(0.0);
        return;
    }
    BlurInputRegion region = source.inputRegion;
    vec2 local = (vec2(p + source.targetOrigin - source.anchor) + 0.5 - region.frameMin) /
        (region.frameMax - region.frameMin);
    if (any(lessThan(local, vec2(0.0))) || any(greaterThanEqual(local, vec2(1.0)))) {
        outColor = vec4(0.0);
        return;
    }
    vec2 size = vec2(textureSize(texture0, 0));
    vec2 uv = clampUVToSampleRect(mix(region.atlasRect.xy, region.atlasRect.zw, local), region.sampleRect, size);
    outColor = textureLod(texture0, uv, 0.0);
}
