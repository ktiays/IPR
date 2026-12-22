//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

// Render-form blur passes, upsampling, and blur source preparation.
// Assembled after Common.glsl and Sampling.glsl.

#ifndef IPR_BLUR_SOURCE

layout(std140) uniform BlurVertexUniforms {
    vec4 projection;
    vec2 textureScale;
    vec2 sourceTextureScale;
} vertexUniforms;

layout(std140) uniform BlurFragmentUniforms {
    vec4 offsetPairs[4];
    vec4 weight[2];
    vec4 color;
    float divide;
    float edrScale;
    int pairCount;
    int hasCenter;
} u;

#else

struct BlurInputRegion {
    vec4 atlasRect;
    vec4 sampleRect;
    vec2 frameMin;
    vec2 frameMax;
};

layout(std140) uniform BlurSourceUniforms {
    BlurInputRegion inputRegion;
    ivec2 anchor;
    ivec2 targetOrigin;
    ivec2 targetSize;
} source;

#endif

#ifdef IPR_VERTEX

#ifdef IPR_BLUR_SOURCE
void main() {
    gl_Position = iprPosition(vec4(stripCorner(gl_VertexID) * 2.0 - 1.0, 0.0, 1.0));
}
#else
layout(location = 0) in vec2 inPosition;
layout(location = 1) in vec2 inTexcoord;
layout(location = 2) in vec2 inSourceTexcoord;

out vec2 vTexcoord0;
out vec2 vTexcoord1;

void main() {
    vec4 p = vertexUniforms.projection;
    gl_Position = iprPosition(vec4(p.x * inPosition.x + p.z, p.y * inPosition.y + p.w, 0.0, 1.0));
    vTexcoord0 = vertexUniforms.textureScale * inTexcoord;
    vTexcoord1 = vertexUniforms.sourceTextureScale * inSourceTexcoord;
}
#endif

#endif

#ifdef IPR_FRAGMENT

uniform sampler2D texture0;
uniform sampler2D texture1;
layout(location = 0) out vec4 fragColor;

#ifdef IPR_BLUR_SOURCE

void main() {
    ivec2 p = ivec2(floor(gl_FragCoord.xy));
    if (any(greaterThanEqual(p, source.targetSize))) {
        fragColor = vec4(0.0);
        return;
    }
    BlurInputRegion region = source.inputRegion;
    vec2 local = (vec2(p + source.targetOrigin - source.anchor) + 0.5 - region.frameMin) / (region.frameMax - region.frameMin);
    if (any(lessThan(local, vec2(0.0))) || any(greaterThanEqual(local, vec2(1.0)))) {
        fragColor = vec4(0.0);
        return;
    }
    vec2 size = vec2(textureSize(texture0, 0));
    vec2 uv = clampUVToSampleRect(mix(region.atlasRect.xy, region.atlasRect.zw, local), region.sampleRect, size);
    fragColor = textureLod(texture0, uv, 0.0);
}

#else

in vec2 vTexcoord0;
in vec2 vTexcoord1;

vec2 blurOffset(int index) {
    vec4 pair = u.offsetPairs[index / 2];
    return ((index & 1) == 0) ? pair.xy : pair.zw;
}

vec4 blurSample(vec2 texcoord) {
    return textureLod(texture0, texcoord, 0.0);
}

vec4 blurSampleClamped(vec2 texcoord, vec2 minUV) {
    vec4 color = textureLod(texture0, max(texcoord, minUV), 0.0);
    if ((u.hasCenter & 2) != 0) {
        vec2 size = vec2(textureSize(texture0, 0));
        vec2 p = texcoord * size;
        vec2 fade = clamp(p + 0.5, vec2(0.0), vec2(1.0)) * clamp(size + 0.5 - p, vec2(0.0), vec2(1.0));
        color *= fade.x * fade.y;
    }
    return color;
}

float kernelWeight(int index) {
    return u.weight[index / 4][index % 4];
}

vec4 finishBlurColor(vec4 accum, bool allowsNormalization) {
    if (allowsNormalization && u.divide != 0.0) {
        accum /= max(0.001, accum.a);
    }
    return vec4(accum.rgb * u.edrScale, accum.a);
}

vec4 evaluateSeparableGaussian(vec2 center, vec2 minUV, int pairCount, bool includeCenter) {
    vec4 accum = vec4(0.0);
    int weightIndex = 0;
    if (includeCenter) {
        accum = blurSampleClamped(center, minUV) * kernelWeight(0);
        weightIndex = 1;
    }
    for (int pair = 0; pair < pairCount; ++pair) {
        vec2 delta = blurOffset(pair);
        vec4 symmetricSum = blurSampleClamped(center - delta, minUV) + blurSampleClamped(center + delta, minUV);
        accum = fma(vec4(kernelWeight(weightIndex + pair)), symmetricSum, accum);
    }
    return accum;
}

vec4 blurSampleFragment() {
    return blurSampleClamped(vTexcoord0, vTexcoord1);
}

vec4 blurClearEdgeFragment() {
    return vec4(0.0);
}

vec4 singlePassBlurFragment() {
    vec4 sum = vec4(0.0);
    for (int index = 0; index < 4; ++index) {
        sum += blurSampleClamped(vTexcoord0 + blurOffset(index), vTexcoord1);
    }
    return finishBlurColor(sum * u.weight[0].x, true);
}

vec4 blurDownsample4Fragment() {
    vec4 accum = vec4(0.0);
    for (int index = 0; index < 4; ++index) {
        accum = fma(blurSampleClamped(vTexcoord0 + blurOffset(index), vTexcoord1), vec4(kernelWeight(index)), accum);
    }
    return finishBlurColor(accum, false);
}

vec4 blurDownsample8Fragment() {
    vec2 quadrantSigns[4] = vec2[4](vec2(1.0, 1.0), vec2(1.0, -1.0), vec2(-1.0, 1.0), vec2(-1.0, -1.0));
    vec4 accum = vec4(0.0);
    for (int quadrant = 0; quadrant < 4; ++quadrant) {
        for (int index = 0; index < 4; ++index) {
            vec2 delta = quadrantSigns[quadrant] * blurOffset(index);
            accum = fma(blurSampleClamped(vTexcoord0 + delta, vTexcoord1), vec4(0.0625), accum);
        }
    }
    return finishBlurColor(accum, false);
}

vec4 blurSeparableFragment() {
    int pairs = clamp(u.pairCount, 0, 7);
    bool includeCenter = (u.hasCenter & 1) != 0;
    return finishBlurColor(
        evaluateSeparableGaussian(vTexcoord0, vTexcoord1, pairs, includeCenter),
        !includeCenter
    );
}

vec4 blurUnpremultipliedUpsampleFragment() {
    vec4 sampleColor = blurSample(vTexcoord0);
    return vec4(sampleColor.rgb / max(sampleColor.a, 1e-6), 1.0);
}

vec4 blurShadowUpsampleFragment() {
    return u.color * blurSample(vTexcoord0).a;
}

vec4 blurKeptSourceUpsampleFragment() {
    float kept = textureLod(texture1, vTexcoord1, 0.0).a;
    return u.color * blurSample(vTexcoord0).a * (1.0 - kept);
}

vec4 blurFieldResolveFragment() {
    vec4 sampleColor = blurSample(vTexcoord0);
    if (sampleColor.a < 0.5) {
        discard;
    }
    vec2 normal = normalize(vec2(sampleColor.g, sampleColor.b));
    return vec4(sampleColor.r / sampleColor.a, normal.x, normal.y, 1.0);
}

void main() {
    fragColor = IPR_BLUR_ENTRY();
}

#endif

#endif
