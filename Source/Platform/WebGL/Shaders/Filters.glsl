//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

// Full-screen filter passes assembled after Common.glsl, Sampling.glsl, AnalyticImage.glsl,
// and ColorOperation.glsl.

#define IPR_FILTER_COLOR_MATRIX 0
#define IPR_FILTER_OPACITY_PAIR 1
#define IPR_FILTER_ALPHA_THRESHOLD 2
#define IPR_FILTER_ALPHA_SMOOTH_THRESHOLD 3
#define IPR_FILTER_DISPLACEMENT_MAP 4
#define IPR_FILTER_VIBRANT_COLOR_MATRIX 5
#define IPR_FILTER_LUMINANCE_CURVE_MAP 6
#define IPR_FILTER_CHROMATIC_ABERRATION 7
#define IPR_FILTER_LUMINANCE_COLOR_MAP 8
#define IPR_FILTER_LUMINANCE_CURVE_COLOR_MATRIX 9

struct InputRegion {
    vec4 atlasRect;
    vec4 sampleRect;
    vec2 frameMin;
    vec2 frameMax;
};

struct LuminanceCurveMapValues {
    InputRegion inputRegion;
    vec4 coefficients;
    float amount;
};

#if IPR_FILTER_KIND == IPR_FILTER_COLOR_MATRIX
layout(std140) uniform FilterParameters {
    InputRegion inputRegion;
    vec4 columns[5];
    vec4 color;
    uint operation;
} colorMatrix;
#elif IPR_FILTER_KIND == IPR_FILTER_OPACITY_PAIR
layout(std140) uniform FilterParameters {
    InputRegion inputRegion;
    float amount;
    float transparentAmount;
} opacityPair;
#elif IPR_FILTER_KIND == IPR_FILTER_ALPHA_THRESHOLD
layout(std140) uniform FilterParameters {
    InputRegion inputRegion;
    vec4 color;
    float amount;
} alphaThreshold;
#elif IPR_FILTER_KIND == IPR_FILTER_ALPHA_SMOOTH_THRESHOLD
layout(std140) uniform FilterParameters {
    InputRegion inputRegion;
    vec4 color;
    float start;
    float inverseRange;
    float amount;
} smoothThreshold;
#elif IPR_FILTER_KIND == IPR_FILTER_DISPLACEMENT_MAP
layout(std140) uniform FilterParameters {
    InputRegion inputRegion;
    vec4 mapAtlasRect;
    vec4 mapSampleRect;
    vec2 mapFrameMin;
    vec2 mapFrameMax;
    vec2 amount;
    int hasMap;
} displacement;
#elif IPR_FILTER_KIND == IPR_FILTER_VIBRANT_COLOR_MATRIX
layout(std140) uniform FilterParameters {
    InputRegion inputRegion;
    vec4 coverageAtlasRect;
    vec4 coverageSampleRect;
    vec2 coverageFrameMin;
    vec2 coverageFrameMax;
    vec4 red;
    vec4 green;
    vec4 blue;
    vec4 alpha;
    vec4 bias;
    float clampLimit;
    int preservesHue;
    int hasCoverage;
} vibrant;
#elif IPR_FILTER_KIND == IPR_FILTER_LUMINANCE_CURVE_MAP
layout(std140) uniform FilterParameters {
    LuminanceCurveMapValues curve;
} luminanceCurveMap;
#elif IPR_FILTER_KIND == IPR_FILTER_CHROMATIC_ABERRATION
layout(std140) uniform FilterParameters {
    InputRegion inputRegion;
    vec4 bounds;
    vec4 domain;
    vec2 redOffset;
    vec2 greenOffset;
    vec2 blueOffset;
    int extendsEdges;
} aberration;
#elif IPR_FILTER_KIND == IPR_FILTER_LUMINANCE_COLOR_MAP
layout(std140) uniform FilterParameters {
    InputRegion inputRegion;
    vec4 addColor;
    float amount;
    float overlayOpacity;
    uint hasColorMap;
} luminanceColorMap;
#else
layout(std140) uniform FilterParameters {
    LuminanceCurveMapValues curve;
    vec4 columns[5];
    vec4 color;
    uint operation;
    vec2 outputScale;
} curveMatrix;
#endif

#ifdef IPR_VERTEX

#if IPR_FILTER_KIND == IPR_FILTER_LUMINANCE_CURVE_COLOR_MATRIX
void main() {
    vec2 corner = vec2(float(gl_VertexID & 1), 1.0 - float((gl_VertexID >> 1) & 1));
    gl_Position = iprPosition(vec4(vec2(-1.0, 1.0) + vec2(2.0, -2.0) * corner * curveMatrix.outputScale, 0.0, 1.0));
}
#else
void main() {
    gl_Position = iprPosition(vec4(stripCorner(gl_VertexID) * 2.0 - 1.0, 0.0, 1.0));
}
#endif

#endif

#ifdef IPR_FRAGMENT

uniform sampler2D inputTexture;
uniform sampler2D secondaryTexture;
layout(location = 0) out vec4 fragColor;

vec2 inputLocal(InputRegion region, vec2 position) {
    return (position - region.frameMin) / (region.frameMax - region.frameMin);
}

vec2 inputUV(InputRegion region, vec2 local, vec2 size) {
    return clampUVToSampleRect(mix(region.atlasRect.xy, region.atlasRect.zw, local), region.sampleRect, size);
}

vec4 sampleInput(InputRegion region, vec2 position) {
    vec2 local = inputLocal(region, position);
    vec2 size = vec2(textureSize(inputTexture, 0));
    vec4 color = textureLod(inputTexture, inputUV(region, clamp(local, vec2(0.0), vec2(1.0)), size), 0.0);
    return (all(greaterThanEqual(local, vec2(0.0))) && all(lessThan(local, vec2(1.0)))) ? color : vec4(0.0);
}

vec4 applyLuminanceCurve(vec4 c, vec4 coefficients, float amount) {
    const float divisionFloor = 1e-6;
    vec3 rgb = c.rgb / max(c.a, divisionFloor);
    float luma = saturate(dot(rgb, vec3(0.2126, 0.7152, 0.0722)));
    float mapped = saturate(((luma * coefficients.x + coefficients.y) * luma + coefficients.z) * luma + coefficients.w);
    rgb = mix(rgb, vec3(mapped), vec3(amount));
    return vec4(rgb * c.a, c.a);
}

#if IPR_FILTER_KIND == IPR_FILTER_COLOR_MATRIX

vec4 filterColor(vec2 position) {
    vec4 color = sampleInput(colorMatrix.inputRegion, position);
    return colorOperation(color, colorMatrix.columns, colorMatrix.operation) * colorMatrix.color;
}

#elif IPR_FILTER_KIND == IPR_FILTER_OPACITY_PAIR

vec4 filterColor(vec2 position) {
    vec4 color = sampleInput(opacityPair.inputRegion, position);
    if (opacityPair.amount > opacityPair.transparentAmount) {
        return vec4(0.0);
    }
    return color * ((1.0 - opacityPair.amount) / (1.0 - opacityPair.amount * color.a));
}

#elif IPR_FILTER_KIND == IPR_FILTER_ALPHA_THRESHOLD

float thresholdEdgeAbove(float p, float q, float amount) {
    float hi = max(p, q);
    float lo = min(p, q);
    if (hi == lo) {
        return (hi > amount) ? 1.0 : 0.0;
    }
    return saturate((hi - amount) / (hi - lo));
}

float thresholdCoverage(float topLeft, float topRight, float bottomLeft, float bottomRight, float amount) {
    bool aboveTL = topLeft > amount;
    bool aboveTR = topRight > amount;
    bool aboveBL = bottomLeft > amount;
    bool aboveBR = bottomRight > amount;
    int count = int(aboveTL) + int(aboveTR) + int(aboveBL) + int(aboveBR);
    if (count == 0) {
        return 0.0;
    }
    if (count == 4) {
        return 1.0;
    }
    float top = thresholdEdgeAbove(topLeft, topRight, amount);
    float bottom = thresholdEdgeAbove(bottomLeft, bottomRight, amount);
    float left = thresholdEdgeAbove(topLeft, bottomLeft, amount);
    float right = thresholdEdgeAbove(topRight, bottomRight, amount);
    if (count == 1) {
        if (aboveTL) {
            return 0.5 * top * left;
        }
        if (aboveTR) {
            return 0.5 * top * right;
        }
        if (aboveBL) {
            return 0.5 * left * bottom;
        }
        return 0.5 * right * bottom;
    }
    if (count == 3) {
        if (!aboveTL) {
            return 1.0 - 0.5 * (1.0 - top) * (1.0 - left);
        }
        if (!aboveTR) {
            return 1.0 - 0.5 * (1.0 - top) * (1.0 - right);
        }
        if (!aboveBL) {
            return 1.0 - 0.5 * (1.0 - left) * (1.0 - bottom);
        }
        return 1.0 - 0.5 * (1.0 - right) * (1.0 - bottom);
    }
    if (aboveTL == aboveTR) {
        return 0.5 * (left + right);
    }
    if (aboveTL == aboveBL) {
        return 0.5 * (top + bottom);
    }
    return 0.5;
}

vec4 filterColor(vec2 position) {
    InputRegion region = alphaThreshold.inputRegion;
    vec2 frameSize = region.frameMax - region.frameMin;
    vec2 local = (position - region.frameMin) / frameSize;
    if (any(lessThan(local, vec2(0.0))) || any(greaterThanEqual(local, vec2(1.0)))) {
        return vec4(0.0);
    }
    vec2 size = vec2(textureSize(inputTexture, 0));
    vec2 pixel = floor(position);
    float alpha[4];
    for (int corner = 0; corner < 4; corner += 1) {
        vec2 cornerPosition = pixel + vec2(float(corner & 1), float(corner >> 1));
        vec2 cornerLocal = (cornerPosition - region.frameMin) / frameSize;
        vec2 uv = mix(region.atlasRect.xy, region.atlasRect.zw, clamp(cornerLocal, vec2(0.0), vec2(1.0)));
        alpha[corner] = textureLod(inputTexture, clampUVToSampleRect(uv, region.sampleRect, size), 0.0).a;
    }
    return alphaThreshold.color * thresholdCoverage(alpha[0], alpha[1], alpha[2], alpha[3], alphaThreshold.amount);
}

#elif IPR_FILTER_KIND == IPR_FILTER_ALPHA_SMOOTH_THRESHOLD

float smoothThresholdBias(float x, float k) {
    return x / (k * (1.0 - x) + 1.0);
}

float smoothThresholdGain(float t, float amount) {
    if (amount <= 0.0) {
        return (t > 0.5) ? 1.0 : 0.0;
    }
    if (amount >= 1.0) {
        return (t > 0.0 && t < 1.0) ? 0.5 : 0.0;
    }
    float k = 1.0 / amount - 2.0;
    if (t < 0.5) {
        return 0.5 * smoothThresholdBias(2.0 * t, k);
    }
    return 1.0 - 0.5 * smoothThresholdBias(2.0 - 2.0 * t, k);
}

vec4 filterColor(vec2 position) {
    float alpha = sampleInput(smoothThreshold.inputRegion, position).a;
    float t = saturate((alpha - smoothThreshold.start) * smoothThreshold.inverseRange);
    return smoothThreshold.color * smoothThresholdGain(t, smoothThreshold.amount);
}

#elif IPR_FILTER_KIND == IPR_FILTER_DISPLACEMENT_MAP

vec4 filterColor(vec2 p) {
    if (displacement.hasMap == 0 ||
        any(lessThan(p, displacement.mapFrameMin)) ||
        any(greaterThanEqual(p, displacement.mapFrameMax))) {
        return vec4(0.0);
    }
    vec2 mapLocal = (p - displacement.mapFrameMin) / (displacement.mapFrameMax - displacement.mapFrameMin);
    vec2 mapUV = clampUVToSampleRect(
        mix(displacement.mapAtlasRect.xy, displacement.mapAtlasRect.zw, mapLocal),
        displacement.mapSampleRect,
        vec2(textureSize(secondaryTexture, 0))
    );
    vec4 vector = textureLod(secondaryTexture, mapUV, 0.0);
    if (!(finiteValue(vector.r) && finiteValue(vector.g) && finiteValue(vector.b)) || vector.b < 1.0 / 255.0) {
        return vec4(0.0);
    }
    vec2 samplePosition = p + displacement.amount * clamp(vector.rg, vec2(-1.0), vec2(1.0));
    vec2 size = vec2(textureSize(inputTexture, 0));
    vec2 uv = inputUV(displacement.inputRegion, inputLocal(displacement.inputRegion, samplePosition), size);
    return textureLod(inputTexture, uv, 0.0) * saturate(vector.b);
}

#elif IPR_FILTER_KIND == IPR_FILTER_VIBRANT_COLOR_MATRIX

vec4 filterColor(vec2 position) {
    const float divisionFloor = 1e-6;
    vec4 d = sampleInput(vibrant.inputRegion, position);
    vec4 source = vec4(d.rgb / max(d.a, divisionFloor), d.a);
    vec4 mapped = vec4(
        dot(vibrant.red, source),
        dot(vibrant.green, source),
        dot(vibrant.blue, source),
        dot(vibrant.alpha, source)
    ) + vibrant.bias;
    float alpha = saturate(mapped.a);
    float sourceAlpha = 1.0;
    if (vibrant.hasCoverage != 0) {
        vec2 local = (position - vibrant.coverageFrameMin) / (vibrant.coverageFrameMax - vibrant.coverageFrameMin);
        bool inside = all(greaterThanEqual(local, vec2(0.0))) && all(lessThan(local, vec2(1.0)));
        vec2 uv = mix(vibrant.coverageAtlasRect.xy, vibrant.coverageAtlasRect.zw, clamp(local, vec2(0.0), vec2(1.0)));
        float coverage = textureLod(
            secondaryTexture,
            clampUVToSampleRect(uv, vibrant.coverageSampleRect, vec2(textureSize(secondaryTexture, 0))),
            0.0
        ).a;
        sourceAlpha = inside ? coverage : 0.0;
    }
    vec4 r = vec4(mapped.rgb * alpha, alpha) * sourceAlpha;
    if (vibrant.clampLimit > 0.0) {
        vec3 rgb = r.rgb / max(r.a, divisionFloor);
        if (vibrant.preservesHue != 0) {
            float peak = max(max(rgb.x, rgb.y), rgb.z);
            if (peak > vibrant.clampLimit) {
                rgb *= vibrant.clampLimit / peak;
            }
        } else {
            // Preserve negative extended-sRGB headroom for wide-gamut primaries.
            rgb = clamp(rgb, vec3(-0.75), vec3(vibrant.clampLimit));
        }
        r = vec4(rgb * r.a, r.a);
    }
    return r;
}

#elif IPR_FILTER_KIND == IPR_FILTER_LUMINANCE_CURVE_MAP

vec4 filterColor(vec2 position) {
    LuminanceCurveMapValues curve = luminanceCurveMap.curve;
    return applyLuminanceCurve(sampleInput(curve.inputRegion, position), curve.coefficients, curve.amount);
}

#elif IPR_FILTER_KIND == IPR_FILTER_CHROMATIC_ABERRATION

vec4 sampleShiftedChannel(vec2 position, vec2 offset) {
    vec2 readPosition = position - offset;
    vec2 low = aberration.bounds.xy + vec2(0.5);
    vec2 high = aberration.bounds.zw - vec2(0.5);
    bool inside = (aberration.extendsEdges != 0) ||
        (all(greaterThanEqual(readPosition, low)) && all(lessThanEqual(readPosition, high)));
    if (!inside) {
        return vec4(0.0);
    }
    if (aberration.extendsEdges != 0) {
        readPosition = clamp(readPosition, low, high);
    }
    vec2 size = vec2(textureSize(inputTexture, 0));
    vec4 sampleColor = textureLod(
        inputTexture,
        inputUV(aberration.inputRegion, inputLocal(aberration.inputRegion, readPosition), size),
        0.0
    );
    return vec4(sampleColor.rgb / max(sampleColor.a, 1e-6), sampleColor.a);
}

vec4 filterColor(vec2 position) {
    vec2 boundsMin = aberration.bounds.xy;
    vec2 boundsMax = aberration.bounds.zw;
    vec2 low = min(min(aberration.redOffset, aberration.greenOffset), min(aberration.blueOffset, vec2(0.0)));
    vec2 high = max(max(aberration.redOffset, aberration.greenOffset), max(aberration.blueOffset, vec2(0.0)));
    if (any(lessThanEqual(boundsMax, boundsMin)) ||
        any(lessThan(position, boundsMin + low)) ||
        any(greaterThanEqual(position, boundsMax + high)) ||
        any(lessThan(position, aberration.domain.xy)) ||
        any(greaterThanEqual(position, aberration.domain.zw))) {
        return vec4(0.0);
    }
    vec4 redSample = sampleShiftedChannel(position, aberration.redOffset);
    vec4 greenSample = sampleShiftedChannel(position, aberration.greenOffset);
    vec4 blueSample = sampleShiftedChannel(position, aberration.blueOffset);
    float alpha = (redSample.a + greenSample.a + blueSample.a) * (1.0 / 3.0);
    return vec4(alpha * vec3(redSample.r, greenSample.g, blueSample.b), alpha);
}

#elif IPR_FILTER_KIND == IPR_FILTER_LUMINANCE_COLOR_MAP

vec4 selfOverlayBoost(vec4 base, float boostOpacity) {
    if (boostOpacity <= 0.0 || base.a <= 1e-6) {
        return base;
    }
    float dstAlpha = base.a;
    float srcAlpha = dstAlpha * boostOpacity;
    vec3 straight = base.rgb / dstAlpha;
    vec3 darkBranch = 2.0 * straight * straight;
    vec3 lightBranch = 1.0 - 2.0 * (1.0 - straight) * (1.0 - straight);
    vec3 blended = mix(darkBranch, lightBranch, step(vec3(0.5), straight));
    float outAlpha = srcAlpha + dstAlpha * (1.0 - srcAlpha);
    float unblendedWeight = dstAlpha * (1.0 - srcAlpha) + srcAlpha * (1.0 - dstAlpha);
    vec3 outRGB = straight * unblendedWeight + blended * (dstAlpha * srcAlpha);
    return vec4(outRGB, outAlpha);
}

vec4 filterColor(vec2 position) {
    if (luminanceColorMap.hasColorMap == 0u) {
        return vec4(0.0);
    }
    vec4 surface = sampleInput(luminanceColorMap.inputRegion, position);
    float luma = dot(surface.rgb, vec3(0.2126, 0.7152, 0.0722));
    float mapped = textureLod(secondaryTexture, vec2(luma, 0.5), 0.0).r;
    vec4 tint = saturate(vec4(vec3(mapped), 1.0) + luminanceColorMap.addColor) * luminanceColorMap.amount;
    vec4 base = tint + surface * (1.0 - tint.a);
    return selfOverlayBoost(base, luminanceColorMap.overlayOpacity);
}

#else

vec4 filterColor(vec2 position) {
    LuminanceCurveMapValues curve = curveMatrix.curve;
    vec4 value = applyLuminanceCurve(sampleInput(curve.inputRegion, position), curve.coefficients, curve.amount);
    return colorOperation(saturate(value), curveMatrix.columns, curveMatrix.operation) * curveMatrix.color;
}

#endif

void main() {
    fragColor = filterColor(gl_FragCoord.xy);
}

#endif
