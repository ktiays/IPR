//
//  Created by ktiays on 2026/11/24.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

// 9-tap separable binomial [1/4, 1/2, 1/4] (x) [1/4, 1/2, 1/4] Gaussian mip pyramid
// and continuous-LOD variable blur composition.
// Assembled after Common.glsl and Sampling.glsl.

struct InputRegion {
    vec4 atlasRect;
    vec4 sampleRect;
    vec2 frameMin;
    vec2 frameMax;
};

#ifdef IPR_VERTEX
void main() {
    gl_Position = iprPosition(vec4(stripCorner(gl_VertexID) * 2.0 - 1.0, 0.0, 1.0));
}
#endif

#ifdef IPR_FRAGMENT

layout(location = 0) out vec4 fragColor;

vec2 inputLocal(InputRegion region, vec2 position) {
    return (position - region.frameMin) / (region.frameMax - region.frameMin);
}

vec2 inputUV(InputRegion region, vec2 local, vec2 texSize) {
    return clampUVToSampleRect(mix(region.atlasRect.xy, region.atlasRect.zw, local), region.sampleRect, texSize);
}

vec4 combineBinomial3x3(vec4 center, vec4 cardinalSum, vec4 diagonalSum) {
    return center * 0.25 + cardinalSum * 0.125 + diagonalSum * 0.0625;
}

#if defined(IPR_VB_COPY)

uniform sampler2D chainInput;

layout(std140) uniform CopyUniforms {
    InputRegion inputRegion;
    vec2 origin;
    uint width;
    uint height;
} copyUniforms;

void main() {
    uvec2 gid = uvec2(gl_FragCoord.xy);
    if (gid.x >= copyUniforms.width || gid.y >= copyUniforms.height) {
        fragColor = vec4(0.0);
        return;
    }
    vec2 pixel = vec2(gid) + 0.5 - copyUniforms.origin;
    vec2 local = inputLocal(copyUniforms.inputRegion, pixel);
    vec4 value = vec4(0.0);
    if (all(greaterThanEqual(local, vec2(0.0))) && all(lessThan(local, vec2(1.0)))) {
        vec2 size = vec2(textureSize(chainInput, 0));
        value = textureLod(chainInput, inputUV(copyUniforms.inputRegion, local, size), 0.0);
    }
    fragColor = value;
}

#elif defined(IPR_VB_MIRROR_COPY)

uniform sampler2D chainInput;

layout(std140) uniform MirrorCopyUniforms {
    InputRegion inputRegion;
    vec2 origin;
    vec2 clampMin;
    vec2 clampMax;
    uint width;
    uint height;
    int skipsBaseLevel;
} mirrorUniforms;

vec4 sampleMirroredTexel(vec2 index, vec2 size) {
    vec2 pixel = index - mirrorUniforms.origin;
    pixel = mix(pixel, 2.0 * mirrorUniforms.clampMin - pixel, lessThan(pixel, mirrorUniforms.clampMin));
    pixel = mix(pixel, 2.0 * mirrorUniforms.clampMax - pixel, greaterThan(pixel, mirrorUniforms.clampMax));
    pixel = clamp(pixel, mirrorUniforms.clampMin, mirrorUniforms.clampMax);
    vec2 local = inputLocal(mirrorUniforms.inputRegion, pixel + 0.5);
    return textureLod(chainInput, inputUV(mirrorUniforms.inputRegion, local, size), 0.0);
}

vec4 sampleMirroredBox2x2(vec2 index, vec2 size, bool unitTexelStep) {
    vec2 p0 = index - mirrorUniforms.origin;
    if (unitTexelStep &&
        all(greaterThanEqual(p0, mirrorUniforms.clampMin)) &&
        all(lessThanEqual(p0 + vec2(1.0), mirrorUniforms.clampMax))) {
        vec2 local = inputLocal(mirrorUniforms.inputRegion, p0 + vec2(1.0));
        return textureLod(chainInput, inputUV(mirrorUniforms.inputRegion, local, size), 0.0);
    }
    return 0.25 * (
        sampleMirroredTexel(index, size) +
        sampleMirroredTexel(index + vec2(1.0, 0.0), size) +
        sampleMirroredTexel(index + vec2(0.0, 1.0), size) +
        sampleMirroredTexel(index + vec2(1.0, 1.0), size)
    );
}

void main() {
    uvec2 gid = uvec2(gl_FragCoord.xy);
    if (gid.x >= mirrorUniforms.width || gid.y >= mirrorUniforms.height) {
        fragColor = vec4(0.0);
        return;
    }
    vec2 size = vec2(textureSize(chainInput, 0));
    if (mirrorUniforms.skipsBaseLevel == 0) {
        fragColor = sampleMirroredTexel(vec2(gid), size);
        return;
    }
    vec2 frameExtent = mirrorUniforms.inputRegion.frameMax - mirrorUniforms.inputRegion.frameMin;
    vec2 texelExtent = (mirrorUniforms.inputRegion.atlasRect.zw - mirrorUniforms.inputRegion.atlasRect.xy) * size;
    vec2 texelOrigin = mirrorUniforms.inputRegion.atlasRect.xy * size - mirrorUniforms.inputRegion.frameMin - mirrorUniforms.origin;
    bool unitTexelStep = all(lessThan(abs(texelExtent - frameExtent), vec2(1e-3))) &&
        all(lessThan(abs(texelOrigin - round(texelOrigin)), vec2(1e-3)));
    vec2 base = 2.0 * vec2(gid);
    vec4 center = sampleMirroredBox2x2(base, size, unitTexelStep);
    vec4 cardinalSum = sampleMirroredBox2x2(base + vec2(-2.0, 0.0), size, unitTexelStep) +
        sampleMirroredBox2x2(base + vec2(2.0, 0.0), size, unitTexelStep) +
        sampleMirroredBox2x2(base + vec2(0.0, -2.0), size, unitTexelStep) +
        sampleMirroredBox2x2(base + vec2(0.0, 2.0), size, unitTexelStep);
    vec4 diagonalSum = sampleMirroredBox2x2(base + vec2(-2.0, -2.0), size, unitTexelStep) +
        sampleMirroredBox2x2(base + vec2(-2.0, 2.0), size, unitTexelStep) +
        sampleMirroredBox2x2(base + vec2(2.0, -2.0), size, unitTexelStep) +
        sampleMirroredBox2x2(base + vec2(2.0, 2.0), size, unitTexelStep);
    fragColor = combineBinomial3x3(center, cardinalSum, diagonalSum);
}

#elif defined(IPR_VB_DOWNSAMPLE)

uniform sampler2D chainInput;

layout(std140) uniform DownsampleUniforms {
    vec2 texel;
    uint width;
    uint height;
} downsampleUniforms;

void main() {
    uvec2 gid = uvec2(gl_FragCoord.xy);
    if (gid.x >= downsampleUniforms.width || gid.y >= downsampleUniforms.height) {
        fragColor = vec4(0.0);
        return;
    }
    vec2 centerUV = (vec2(gid) + 0.5) * downsampleUniforms.texel;
    vec2 stepX = vec2(downsampleUniforms.texel.x, 0.0);
    vec2 stepY = vec2(0.0, downsampleUniforms.texel.y);
    vec4 center = textureLod(chainInput, centerUV, 0.0);
    vec4 cardinalSum = textureLod(chainInput, centerUV - stepX, 0.0) +
        textureLod(chainInput, centerUV + stepX, 0.0) +
        textureLod(chainInput, centerUV - stepY, 0.0) +
        textureLod(chainInput, centerUV + stepY, 0.0);
    vec4 diagonalSum = textureLod(chainInput, centerUV - stepX - stepY, 0.0) +
        textureLod(chainInput, centerUV - stepX + stepY, 0.0) +
        textureLod(chainInput, centerUV + stepX - stepY, 0.0) +
        textureLod(chainInput, centerUV + stepX + stepY, 0.0);
    fragColor = combineBinomial3x3(center, cardinalSum, diagonalSum);
}

#else

uniform sampler2D chain;
uniform sampler2D mask;
uniform sampler2D fillMask;

layout(std140) uniform VariableBlurUniforms {
    vec4 maskAtlasRect;
    vec4 maskSampleRect;
    vec2 maskFrameMin;
    vec2 maskFrameMax;
    vec4 fillMaskAtlasRect;
    vec4 fillMaskSampleRect;
    vec2 fillMaskFrameMin;
    vec2 fillMaskFrameMax;
    vec2 inputFrameMin;
    vec2 inputFrameMax;
    vec2 chainOrigin;
    vec2 chainSize;
    vec2 tap;
    vec2 drawableSize;
    float maxBlur;
    float fillRadius;
    float darkenOpacity;
    float lightenOpacity;
    float normalOpacity;
    int hasMask;
    int hasFillMask;
    int drawsFill;
    int normalizesEdges;
    int fade;
} u;

float evaluateMaskCoverage(
    sampler2D coverageTex,
    vec2 pixel,
    vec4 atlasRect,
    vec4 sampleRect,
    vec2 frameMin,
    vec2 frameMax,
    bool enabled
) {
    if (!enabled) {
        return 1.0;
    }
    if (any(lessThanEqual(frameMax, frameMin))) {
        return 0.0;
    }
    vec2 local = (pixel - frameMin) / (frameMax - frameMin);
    if (any(lessThan(local, vec2(0.0))) || any(greaterThanEqual(local, vec2(1.0)))) {
        return 0.0;
    }
    vec2 size = vec2(textureSize(coverageTex, 0));
    vec2 uv = mix(atlasRect.xy, atlasRect.zw, local);
    return saturate(textureLod(coverageTex, clampUVToSampleRect(uv, sampleRect, size), 0.0).a);
}

float blurSigmaToLod(float sigma) {
    if (sigma <= 0.0) {
        return 0.0;
    }
    return 0.5 * log2(1.0 + (12.0 / 11.0) * sigma * sigma);
}

void main() {
    vec2 pixel = gl_FragCoord.xy;
    if (any(lessThan(pixel, u.inputFrameMin)) || any(greaterThanEqual(pixel, u.inputFrameMax))) {
        fragColor = vec4(0.0);
        return;
    }
    float amount = evaluateMaskCoverage(
        mask,
        pixel,
        u.maskAtlasRect,
        u.maskSampleRect,
        u.maskFrameMin,
        u.maskFrameMax,
        u.hasMask != 0
    );
    float sigma = u.maxBlur * amount;
    float lod = blurSigmaToLod(sigma);
    vec2 uv = (pixel + u.chainOrigin) / u.chainSize;
    vec4 blur = textureLod(chain, uv, lod);
    if (u.normalizesEdges != 0) {
        blur = vec4(blur.rgb / max(0.001, blur.a), 1.0);
    }
    if (u.drawsFill != 0) {
        float fillLod = blurSigmaToLod(u.fillRadius);
        vec4 fillSample = textureLod(chain, uv, fillLod);
        vec3 fillColor = fillSample.rgb / max(fillSample.a, 1e-6);
        vec3 baseColor = blur.rgb / max(blur.a, 1e-6);
        float fillWeight = evaluateMaskCoverage(
            fillMask,
            pixel,
            u.fillMaskAtlasRect,
            u.fillMaskSampleRect,
            u.fillMaskFrameMin,
            u.fillMaskFrameMax,
            u.hasFillMask != 0
        );
        float darken = fillWeight * u.darkenOpacity;
        float lighten = fillWeight * u.lightenOpacity;
        vec3 blended = darken * min(baseColor, fillColor) +
            lighten * max(baseColor, fillColor) +
            (1.0 - darken - lighten) * baseColor;
        blended = mix(blended, fillColor, fillWeight * u.normalOpacity);
        blur = vec4(blended * blur.a, blur.a);
    }
    if (u.fade != 0) {
        blur *= smoothstep(0.0, 0.25, sigma);
    }
    fragColor = blur;
}

#endif

#endif
