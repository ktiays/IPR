//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

struct SDFGlassDisplacementUniforms {
    field: SDFFieldInput,
    parameters: vec4f,
    rotation: vec2f,
}

struct SDFKeyFillHighlightUniforms {
    field: SDFFieldInput,
    first: vec4f,
    second: vec4f,
    firstDirection: vec2f,
    secondDirection: vec2f,
    firstColor: vec4f,
    secondColor: vec4f,
    curvature: f32,
    effectOffset: f32,
    normalizesDistance: i32,
}

struct SDFDiffuseKeyFillHighlightUniforms {
    field: SDFFieldInput,
    key: vec4f,
    fill: vec4f,
    diffuseKey: vec4f,
    diffuseFill: vec4f,
    keyColor: vec4f,
    fillColor: vec4f,
    keyDirection: vec2f,
    curvature: f32,
    effectOffset: f32,
    normalizesDistance: i32,
}

struct SDFVisualizationUniforms {
    field: SDFFieldInput,
    frequency: f32,
    effectOffset: f32,
}

struct NormalizedSDFField {
    gradient: vec2f,
    depth: f32,
    width: f32,
    valid: bool,
}

struct HighlightLightSpec {
    height: f32,
    cosineSpread: f32,
    bias: f32,
    direction: vec2f,
    usesStepCurvature: bool,
}

const kSDFEpsilon: f32 = 1e-4;
const kFlatDiagonalInset: f32 = 1.0 - 0.70710678;

fn effectTexel(field: SDFFieldInput, surface: texture_2d<f32>, fieldSampler: sampler, pixel: vec2f) -> vec4f {
    if (field.present != 0) {
        return sdfFieldTexel(field, surface, fieldSampler, pixel);
    }
    return vec4f(0.0);
}

fn normalizeSDFField(texel: vec4f, effectOffset: f32, normalizesDistance: bool) -> NormalizedSDFField {
    let lengthSquared = dot(texel.yz, texel.yz);
    let valid = texel.w > 0.5 && lengthSquared > 1e-8;
    let inverseLength = select(0.0, inverseSqrt(lengthSquared), valid);
    let scale = select(1.0, inverseLength, normalizesDistance);
    let depth = scale * -(texel.x + effectOffset);
    let width = max(fwidth(depth), 1e-4);
    return NormalizedSDFField(texel.yz * inverseLength, depth, width, valid);
}

fn evaluateHighlightLobe(sampleField: NormalizedSDFField, light: HighlightLightSpec, curvature: f32) -> f32 {
    if (sampleField.depth <= -sampleField.width || light.height <= 1e-4) {
        return 0.0;
    }
    let t = saturate(sampleField.depth / light.height);
    let radial = select(1.0 - t, mix(select(0.0, 1.0, t < 1.0), 1.0 - t, curvature), light.usesStepCurvature);
    let edgeEnvelope =
        saturate(sampleField.depth / sampleField.width + 0.5) *
        saturate((light.height - sampleField.depth) / sampleField.width + 0.5);
    let angular = saturate(
        (dot(light.direction, sampleField.gradient) - light.cosineSpread) / max(1.0 - light.cosineSpread, kSDFEpsilon)
    );
    return radial * edgeEnvelope * angular;
}

fn applyHighlightBias(lobe: f32, bias: f32) -> f32 {
    let denominator = max((1.0 - lobe) * bias + 1.0, kSDFEpsilon);
    return lobe / denominator;
}

fn sdfGlassDisplacementColor(texel: vec4f, u: SDFGlassDisplacementUniforms) -> vec4f {
    let height = max(u.parameters.x, 1e-4);
    let curvature = u.parameters.y;
    let depth = -(texel.x + u.parameters.z);
    let mask = depth - u.parameters.w;
    let width = max(fwidth(mask), 1e-4);
    let coverage = saturate(mask / width + 0.5) * texel.w;
    let t = saturate(depth / height);
    let circularProfile = sqrt(max(0.0, 1.0 - (1.0 - t) * (1.0 - t)));
    let flatProfile = 1.0 - select(0.0, kFlatDiagonalInset, t < 1.0);
    let magnitude = mix(flatProfile, circularProfile, curvature);
    let rotation = u.rotation;
    let rotated = vec2f(
        rotation.x * texel.y - rotation.y * texel.z,
        rotation.y * texel.y + rotation.x * texel.z
    );
    let displacement = rotated * (1.0 - magnitude) * saturate((height - depth) / width + 0.5);
    return vec4f(displacement, coverage, 1.0);
}

fn sdfKeyFillHighlightColor(texel: vec4f, u: SDFKeyFillHighlightUniforms) -> vec4f {
    let sampleField = normalizeSDFField(texel, u.effectOffset, u.normalizesDistance != 0);
    if (!sampleField.valid) {
        discard;
    }
    let primary = HighlightLightSpec(u.first.x, u.first.y, u.first.z, u.firstDirection, true);
    let secondary = HighlightLightSpec(u.second.x, u.second.y, u.second.z, u.secondDirection, true);
    let firstLobe = evaluateHighlightLobe(sampleField, primary, u.curvature);
    let secondLobe = evaluateHighlightLobe(sampleField, secondary, u.curvature);
    if (firstLobe + secondLobe < kSDFEpsilon) {
        discard;
    }
    return applyHighlightBias(firstLobe, primary.bias) * u.firstColor +
        applyHighlightBias(secondLobe, secondary.bias) * u.secondColor;
}

fn sdfDiffuseKeyFillHighlightColor(texel: vec4f, u: SDFDiffuseKeyFillHighlightUniforms) -> vec4f {
    let sampleField = normalizeSDFField(texel, u.effectOffset, u.normalizesDistance != 0);
    if (!sampleField.valid) {
        discard;
    }
    let keyDir = u.keyDirection;
    let keySpec = HighlightLightSpec(u.key.x, u.key.y, u.key.z, keyDir, true);
    let fillSpec = HighlightLightSpec(u.fill.x, u.fill.y, u.fill.z, -keyDir, true);
    let diffuseKeySpec = HighlightLightSpec(u.diffuseKey.x, u.diffuseKey.y, u.diffuseKey.z, keyDir, false);
    let diffuseFillSpec = HighlightLightSpec(u.diffuseFill.x, u.diffuseFill.y, u.diffuseFill.z, -keyDir, false);

    let keyLobe = evaluateHighlightLobe(sampleField, keySpec, u.curvature);
    let fillLobe = evaluateHighlightLobe(sampleField, fillSpec, u.curvature);
    let diffuseKeyLobe = evaluateHighlightLobe(sampleField, diffuseKeySpec, u.curvature);
    let diffuseFillLobe = evaluateHighlightLobe(sampleField, diffuseFillSpec, u.curvature);
    if (keyLobe + fillLobe + diffuseKeyLobe + diffuseFillLobe < kSDFEpsilon) {
        discard;
    }
    let keyResponse =
        applyHighlightBias(keyLobe, keySpec.bias) + applyHighlightBias(diffuseKeyLobe, diffuseKeySpec.bias);
    let fillResponse =
        applyHighlightBias(fillLobe, fillSpec.bias) + applyHighlightBias(diffuseFillLobe, diffuseFillSpec.bias);
    return keyResponse * u.keyColor + fillResponse * u.fillColor;
}

fn sdfVisualizationColor(texel: vec4f, u: SDFVisualizationUniforms) -> vec4f {
    let distance = texel.x + u.effectOffset;
    let band = fract(abs(distance) * u.frequency) * 0.5 + 0.5;
    let gradientColor = texel.yz * 0.5 + 0.5;
    return vec4f(gradientColor * band, select(1.0, 0.5, distance < 0.0), 1.0);
}
