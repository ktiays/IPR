//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

// Distance field surface effects assembled after Common.glsl and SDFElement.glsl.

struct SDFGlassDisplacementUniforms {
    SDFFieldInput field;
    vec4 parameters;
    vec2 rotation;
};

struct SDFKeyFillHighlightUniforms {
    SDFFieldInput field;
    vec4 first;
    vec4 second;
    vec2 firstDirection;
    vec2 secondDirection;
    vec4 firstColor;
    vec4 secondColor;
    float curvature;
    float effectOffset;
    int normalizesDistance;
};

struct SDFDiffuseKeyFillHighlightUniforms {
    SDFFieldInput field;
    vec4 key;
    vec4 fill;
    vec4 diffuseKey;
    vec4 diffuseFill;
    vec4 keyColor;
    vec4 fillColor;
    vec2 keyDirection;
    float curvature;
    float effectOffset;
    int normalizesDistance;
};

struct SDFVisualizationUniforms {
    SDFFieldInput field;
    float frequency;
    float effectOffset;
};

#ifdef IPR_FRAGMENT

struct NormalizedSDFField {
    vec2 gradient;
    float depth;
    float width;
    bool valid;
};

struct HighlightLightSpec {
    float height;
    float cosineSpread;
    float bias;
    vec2 direction;
    bool usesStepCurvature;
};

const float kSDFEpsilon = 1e-4;
const float kFlatDiagonalInset = 1.0 - 0.70710678;

vec4 effectTexel(SDFFieldInput field, sampler2D surface, vec2 pixel) {
    if (field.present != 0) {
        return sdfFieldTexel(field, surface, pixel);
    }
    return vec4(0.0);
}

NormalizedSDFField normalizeSDFField(vec4 texel, float effectOffset, bool normalizesDistance) {
    float lengthSquared = dot(texel.yz, texel.yz);
    bool valid = texel.w > 0.5 && lengthSquared > 1e-8;
    float inverseLength = valid ? inversesqrt(lengthSquared) : 0.0;
    float scale = normalizesDistance ? inverseLength : 1.0;
    float depth = scale * -(texel.x + effectOffset);
    float width = max(fwidth(depth), 1e-4);
    return NormalizedSDFField(texel.yz * inverseLength, depth, width, valid);
}

float evaluateHighlightLobe(NormalizedSDFField sampleField, HighlightLightSpec light, float curvature) {
    if (sampleField.depth <= -sampleField.width || light.height <= 1e-4) {
        return 0.0;
    }
    float t = saturate(sampleField.depth / light.height);
    float radial = light.usesStepCurvature ? mix((t < 1.0) ? 1.0 : 0.0, 1.0 - t, curvature) : (1.0 - t);
    float edgeEnvelope =
        saturate(sampleField.depth / sampleField.width + 0.5) *
        saturate((light.height - sampleField.depth) / sampleField.width + 0.5);
    float angular = saturate(
        (dot(light.direction, sampleField.gradient) - light.cosineSpread) / max(1.0 - light.cosineSpread, kSDFEpsilon)
    );
    return radial * edgeEnvelope * angular;
}

float applyHighlightBias(float lobe, float bias) {
    float denominator = max((1.0 - lobe) * bias + 1.0, kSDFEpsilon);
    return lobe / denominator;
}

vec4 sdfGlassDisplacementColor(vec4 texel, SDFGlassDisplacementUniforms u) {
    float height = max(u.parameters.x, 1e-4);
    float curvature = u.parameters.y;
    float depth = -(texel.x + u.parameters.z);
    float mask = depth - u.parameters.w;
    float width = max(fwidth(mask), 1e-4);
    float coverage = saturate(mask / width + 0.5) * texel.w;
    float t = saturate(depth / height);
    float circularProfile = sqrt(max(0.0, 1.0 - (1.0 - t) * (1.0 - t)));
    float flatProfile = 1.0 - ((t < 1.0) ? kFlatDiagonalInset : 0.0);
    float magnitude = mix(flatProfile, circularProfile, curvature);
    vec2 rotation = u.rotation;
    vec2 rotated = vec2(
        rotation.x * texel.y - rotation.y * texel.z,
        rotation.y * texel.y + rotation.x * texel.z
    );
    vec2 displacement = rotated * (1.0 - magnitude) * saturate((height - depth) / width + 0.5);
    return vec4(displacement, coverage, 1.0);
}

vec4 sdfKeyFillHighlightColor(vec4 texel, SDFKeyFillHighlightUniforms u) {
    NormalizedSDFField sampleField = normalizeSDFField(texel, u.effectOffset, u.normalizesDistance != 0);
    if (!sampleField.valid) {
        discard;
    }
    HighlightLightSpec primary = HighlightLightSpec(u.first.x, u.first.y, u.first.z, u.firstDirection, true);
    HighlightLightSpec secondary = HighlightLightSpec(u.second.x, u.second.y, u.second.z, u.secondDirection, true);
    float firstLobe = evaluateHighlightLobe(sampleField, primary, u.curvature);
    float secondLobe = evaluateHighlightLobe(sampleField, secondary, u.curvature);
    if (firstLobe + secondLobe < kSDFEpsilon) {
        discard;
    }
    return applyHighlightBias(firstLobe, primary.bias) * u.firstColor +
        applyHighlightBias(secondLobe, secondary.bias) * u.secondColor;
}

vec4 sdfDiffuseKeyFillHighlightColor(vec4 texel, SDFDiffuseKeyFillHighlightUniforms u) {
    NormalizedSDFField sampleField = normalizeSDFField(texel, u.effectOffset, u.normalizesDistance != 0);
    if (!sampleField.valid) {
        discard;
    }
    vec2 keyDir = u.keyDirection;
    HighlightLightSpec keySpec = HighlightLightSpec(u.key.x, u.key.y, u.key.z, keyDir, true);
    HighlightLightSpec fillSpec = HighlightLightSpec(u.fill.x, u.fill.y, u.fill.z, -keyDir, true);
    HighlightLightSpec diffuseKeySpec = HighlightLightSpec(u.diffuseKey.x, u.diffuseKey.y, u.diffuseKey.z, keyDir, false);
    HighlightLightSpec diffuseFillSpec = HighlightLightSpec(u.diffuseFill.x, u.diffuseFill.y, u.diffuseFill.z, -keyDir, false);

    float keyLobe = evaluateHighlightLobe(sampleField, keySpec, u.curvature);
    float fillLobe = evaluateHighlightLobe(sampleField, fillSpec, u.curvature);
    float diffuseKeyLobe = evaluateHighlightLobe(sampleField, diffuseKeySpec, u.curvature);
    float diffuseFillLobe = evaluateHighlightLobe(sampleField, diffuseFillSpec, u.curvature);
    if (keyLobe + fillLobe + diffuseKeyLobe + diffuseFillLobe < kSDFEpsilon) {
        discard;
    }
    float keyResponse =
        applyHighlightBias(keyLobe, keySpec.bias) + applyHighlightBias(diffuseKeyLobe, diffuseKeySpec.bias);
    float fillResponse =
        applyHighlightBias(fillLobe, fillSpec.bias) + applyHighlightBias(diffuseFillLobe, diffuseFillSpec.bias);
    return keyResponse * u.keyColor + fillResponse * u.fillColor;
}

vec4 sdfVisualizationColor(vec4 texel, SDFVisualizationUniforms u) {
    float distance = texel.x + u.effectOffset;
    float band = fract(abs(distance) * u.frequency) * 0.5 + 0.5;
    vec2 gradientColor = texel.yz * 0.5 + 0.5;
    return vec4(gradientColor * band, (distance < 0.0) ? 0.5 : 1.0, 1.0);
}

#ifdef IPR_SDF_EFFECT_KIND
    #if IPR_SDF_EFFECT_KIND == 0
        layout(std140) uniform SDFEffectParameters {
            SDFGlassDisplacementUniforms effect;
        };
        #define IPR_SDF_EFFECT_COLOR(texel) sdfGlassDisplacementColor(texel, effect)
    #elif IPR_SDF_EFFECT_KIND == 1
        layout(std140) uniform SDFEffectParameters {
            SDFKeyFillHighlightUniforms effect;
        };
        #define IPR_SDF_EFFECT_COLOR(texel) sdfKeyFillHighlightColor(texel, effect)
    #elif IPR_SDF_EFFECT_KIND == 2
        layout(std140) uniform SDFEffectParameters {
            SDFDiffuseKeyFillHighlightUniforms effect;
        };
        #define IPR_SDF_EFFECT_COLOR(texel) sdfDiffuseKeyFillHighlightColor(texel, effect)
    #else
        layout(std140) uniform SDFEffectParameters {
            SDFVisualizationUniforms effect;
        };
        #define IPR_SDF_EFFECT_COLOR(texel) sdfVisualizationColor(texel, effect)
    #endif
#endif

#endif
