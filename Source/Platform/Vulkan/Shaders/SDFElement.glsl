//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

// SDF element evaluation and smooth boolean operations.
// Requires `Common.glsl`.

struct SDFFieldInput {
    vec4 atlasRectPx;
    vec4 sampleRectPx;
    vec2 frameMin;
    vec2 frameMax;
    vec4 elementMatrix;
    vec2 elementOffset;
    vec2 halfSize;
    vec4 radii;
    vec4 gradientMatrix;
    vec2 blend;
    float ovalization;
    int perCorner;
    int inlined;
    int present;
    int pad0;
    int pad1;
};

vec3 sdfCorner(vec2 p, vec2 halfSize, float radius, vec2 blend) {
    float absRadius = abs(radius);
    float extent = absRadius * kContinuousCornerExpansion;
    float inset = mix(extent, absRadius, max(blend.x, blend.y));
    vec2 q = p - halfSize + inset;
    vec2 u = abs(max(vec2(0.0), (p - halfSize + extent) / extent));
    float magnitude = length(u);
    float hi = max(u.x, u.y);
    float lo = min(u.x, u.y);
    float t = (hi > 0.0) ? saturate(lo / hi) : 0.0;
    float continuous = magnitude + 1.0 - 1.0 / (1.0 - t * t * saturate(magnitude) * continuousCornerQuartic(t));
    float circular = continuousCornerCircularRadius(u);
    float alongX = mix(continuous, circular, blend.x);
    float alongY = mix(continuous, circular, blend.y);
    float axisSign = (u.y > u.x) ? 1.0 : -1.0;
    float contourOffset = mix(alongX, alongY, saturate(0.5 - axisSign + axisSign * t)) - 1.0;

    vec2 outside = max(vec2(0.0), q);
    float squared = dot(outside, outside);
    vec2 gradient = (q.x > q.y) ? vec2(1.0, 0.0) : vec2(0.0, 1.0);
    if (squared > 0.0) {
        vec2 normal = outside / sqrt(squared);
        if (normal.x + normal.y > 0.0) {
            gradient = normal;
        }
    }
    float dist = min(max(q.x, q.y), 0.0) + extent * contourOffset;
    return vec3(dist, gradient);
}

vec3 sdfBox(vec2 p, vec2 halfSize) {
    vec2 q = abs(p) - halfSize;
    vec2 signs = vec2((p.x >= 0.0) ? 1.0 : -1.0, (p.y >= 0.0) ? 1.0 : -1.0);
    vec2 axis = (q.x > q.y) ? vec2(1.0, 0.0) : vec2(0.0, 1.0);
    return vec3(max(q.x, q.y), axis * signs);
}

vec3 sdfPerCornerShape(vec2 p, vec2 halfSize, vec4 radii) {
    vec4 means = (vec4(radii.x, radii.y, radii.w, radii.x) + vec4(radii.y, radii.w, radii.z, radii.z)) * 0.5;
    vec4 continuousSides = saturate((kContinuousCornerExpansion + vec4(halfSize, halfSize) / means) * kContinuousCornerBlendScale);
    vec4 sides = mix(vec4(1.0), continuousSides, lessThan(means, vec4(0.0)));

    const vec2 quadrantSigns[4] = vec2[4](
        vec2(1.0, 1.0),
        vec2(-1.0, 1.0),
        vec2(1.0, -1.0),
        vec2(-1.0, -1.0)
    );
    vec2 cornerBlends[4];
    cornerBlends[0] = vec2(sides.x, sides.w);
    cornerBlends[1] = vec2(sides.x, sides.y);
    cornerBlends[2] = vec2(sides.z, sides.w);
    cornerBlends[3] = vec2(sides.z, sides.y);

    vec3 best = sdfCorner(p, halfSize, radii.x, cornerBlends[0]);
    for (int index = 1; index < 4; ++index) {
        vec2 signVec = quadrantSigns[index];
        vec3 candidate = sdfCorner(p * signVec, halfSize, radii[index], cornerBlends[index]);
        if (candidate.x > best.x) {
            best = vec3(candidate.x, candidate.yz * signVec);
        }
    }
    return best;
}

vec4 sdfElementTexel(
    vec2 p,
    vec2 halfSize,
    vec4 radii,
    vec2 blend,
    bool perCorner,
    float ovalization,
    vec4 gradientMatrix,
    bool box
) {
    vec3 shape;
    if (box) {
        shape = sdfBox(p, halfSize);
    } else if (!perCorner) {
        shape = sdfCorner(abs(p), halfSize, radii.x, blend);
        shape = vec3(shape.x, shape.yz * vec2((p.x >= 0.0) ? 1.0 : -1.0, (p.y >= 0.0) ? 1.0 : -1.0));
    } else {
        shape = sdfPerCornerShape(p, halfSize, radii);
    }
    vec2 ellipse = vec2(p.x, halfSize.x * p.y / max(halfSize.y, 1e-6));
    float ellipseSquared = dot(ellipse, ellipse);
    vec2 radial = (ellipseSquared > 0.0) ? (ellipse * inversesqrt(ellipseSquared)) : shape.yz;
    vec2 mixed = mix(shape.yz, radial, ovalization);
    float mixedSquared = dot(mixed, mixed);
    vec2 normalized = (mixedSquared > 0.0) ? (mixed * inversesqrt(mixedSquared)) : shape.yz;
    vec2 gradient = vec2(
        gradientMatrix.x * normalized.x + gradientMatrix.y * normalized.y,
        gradientMatrix.z * normalized.x + gradientMatrix.w * normalized.y
    );
    return vec4(shape.x, gradient, 1.0);
}

// C^2 cubic polynomial smooth-min modulated by chord-based normal opposition sin^2(theta / 2),
// calibrated with k = 1.5 * k_eff so the bridge depth at d_a == d_b equals k_eff / 4.
vec4 sdfUnion(vec4 source, vec4 destination, float smoothness) {
    if (destination.w < 0.5) {
        return vec4(source.xyz, 1.0);
    }
    vec2 normalDiff = source.yz - destination.yz;
    float opposition = min(1.0, 0.25 * dot(normalDiff, normalDiff));
    float k = 1.5 * smoothness * opposition;
    if (k <= 1e-5) {
        return (source.x <= destination.x) ? vec4(source.xyz, 1.0) : vec4(destination.xyz, 1.0);
    }
    float h = max(k - abs(source.x - destination.x), 0.0) / k;
    float dist = min(source.x, destination.x) - (1.0 / 6.0) * k * h * h * h;
    float halfH2 = 0.5 * h * h;
    float sourceWeight = (source.x <= destination.x) ? (1.0 - halfH2) : halfH2;
    return vec4(dist, mix(destination.yz, source.yz, sourceWeight), 1.0);
}

// C^2 cubic polynomial smooth-max for subtraction modulated by opposing normal alignment.
vec4 sdfSubtraction(vec4 source, vec4 destination, float smoothness) {
    if (destination.w < 0.5) {
        return vec4(0.0);
    }
    float cutDist = -source.x;
    vec2 cutGrad = -source.yz;
    vec2 normalSum = source.yz + destination.yz;
    float opposition = min(1.0, 0.25 * dot(normalSum, normalSum));
    float k = 1.5 * smoothness * opposition;
    if (k <= 1e-5) {
        return (destination.x >= cutDist) ? vec4(destination.xyz, 1.0) : vec4(cutDist, cutGrad, 1.0);
    }
    float h = max(k - abs(destination.x - cutDist), 0.0) / k;
    float dist = max(destination.x, cutDist) + (1.0 / 6.0) * k * h * h * h;
    float halfH2 = 0.5 * h * h;
    float destWeight = (destination.x >= cutDist) ? (1.0 - halfH2) : halfH2;
    return vec4(dist, mix(cutGrad, destination.yz, destWeight), 1.0);
}

vec4 sdfFieldTexel(SDFFieldInput field, sampler2D surface, vec2 pixel) {
    if (field.inlined != 0) {
        vec2 p = vec2(dot(field.elementMatrix.xz, pixel), dot(field.elementMatrix.yw, pixel)) + field.elementOffset;
        return sdfElementTexel(
            p,
            field.halfSize,
            field.radii,
            field.blend,
            field.perCorner != 0,
            field.ovalization,
            field.gradientMatrix,
            false
        );
    }
    vec2 position = mix(field.atlasRectPx.xy, field.atlasRectPx.zw, (pixel - field.frameMin) / (field.frameMax - field.frameMin));
    vec2 size = vec2(textureSize(surface, 0));
    vec2 clamped = clamp(position, field.sampleRectPx.xy + 0.5, field.sampleRectPx.zw - 0.5);
    return texture(surface, clamped / size);
}
