//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

// Rounded clip coverage. Requires `Common.glsl`.
// Shaders including this file bind their clip storage buffer at set 0, binding 0.

struct RoundedClip {
    vec4 bounds;
    vec4 radii;
    vec4 blendX;
    vec4 blendY;
    vec4 maskRegions[4];
    uint continuous;
    uint maskRegionCount;
    vec2 scale;
};

layout(std430, set = 0, binding = 0) readonly buffer RoundedClipBuffer {
    RoundedClip clips[];
};

float boxDistance(vec2 p, vec2 halfSize, vec4 radii) {
    vec2 sideRadii = (p.x > 0.0) ? radii.wz : radii.xy;
    float cornerRadius = (p.y > 0.0) ? sideRadii.y : sideRadii.x;
    vec2 q = abs(p) - (halfSize - cornerRadius);
    float interior = max(q.x, q.y);
    vec2 outside = max(q, vec2(0.0));
    return ((interior > 0.0) ? length(outside) : interior) - cornerRadius;
}

float continuousBoxValue(vec2 p, vec2 halfSize, float radius, vec2 blend) {
    float expandedRadius = kContinuousCornerExpansion * radius;
    vec2 q = abs(p) - halfSize + expandedRadius;
    if (min(q.x, q.y) <= 0.0) {
        return max(q.x, q.y) - expandedRadius;
    }
    vec2 u = q / expandedRadius;
    float t = min(u.x, u.y) / max(u.x, u.y);
    float value = length(u) - 1.0 / (1.0 - t * t * continuousCornerQuartic(t));
    float axisWeight = (u.y > u.x) ? blend.x : blend.y;
    if (axisWeight > 0.0) {
        value = mix(value, continuousCornerCircularSignedOffset(u), axisWeight);
    }
    return expandedRadius * value;
}

float unevenCornerCoverage(vec2 q, RoundedClip clip, uint corner, vec2 signVec, vec2 pixelFootprint) {
    vec2 expandedRadius = kContinuousCornerExpansion * max(vec2(clip.radii[corner]), 0.5 * pixelFootprint);
    vec2 u = max((signVec * q - clip.bounds.zw + expandedRadius) / expandedRadius, vec2(0.0));
    float largest = max(u.x, u.y);
    float tau = (largest > 0.0) ? saturate(min(u.x, u.y) / largest) : 0.0;
    float continuous = (length(u) + 1.0) - 1.0 / (1.0 - tau * tau * continuousCornerQuartic(tau));
    float circular = continuousCornerCircularRadius(u);
    float axisWeight = (u.y > u.x) ? clip.blendX[corner] : clip.blendY[corner];
    float signedField = mix(continuous, circular, axisWeight) - 1.0;
    float footprint = max(fwidth(signedField + 1.0), 1e-4);
    return saturate(0.5 - signedField / footprint);
}

float unevenContinuousCoverage(vec2 q, RoundedClip clip) {
    vec2 pixelFootprint = fwidth(q);
    float coverage = unevenCornerCoverage(q, clip, 0u, vec2(-1.0, -1.0), pixelFootprint);
    coverage = min(coverage, unevenCornerCoverage(q, clip, 1u, vec2(-1.0, 1.0), pixelFootprint));
    coverage = min(coverage, unevenCornerCoverage(q, clip, 2u, vec2(1.0, 1.0), pixelFootprint));
    coverage = min(coverage, unevenCornerCoverage(q, clip, 3u, vec2(1.0, -1.0), pixelFootprint));
    return coverage;
}

bool insideMaskRegion(vec2 q, RoundedClip clip) {
    for (uint index = 0u; index < clip.maskRegionCount; index += 1u) {
        vec4 region = clip.maskRegions[index];
        if (all(greaterThanEqual(q, region.xy)) && all(lessThan(q, region.zw))) {
            return true;
        }
    }
    return false;
}

float roundedClipTerm(vec2 p, RoundedClip clip, bool allowsContinuous) {
    vec2 q = (p - clip.bounds.xy) * clip.scale;
    if (allowsContinuous && clip.continuous != 0u && any(notEqual(clip.radii, vec4(clip.radii.x)))) {
        float coverage = unevenContinuousCoverage(q, clip);
        if (insideMaskRegion(q, clip)) {
            return 1.0;
        }
        return coverage;
    }
    uint corner = (q.x > 0.0)
        ? ((q.y > 0.0) ? 2u : 3u)
        : ((q.y > 0.0) ? 1u : 0u);
    float radius = clip.radii[corner];
    vec2 blend = vec2(clip.blendX[corner], clip.blendY[corner]);
    bool continuous = allowsContinuous && clip.continuous != 0u && radius > 0.0 && !all(greaterThanEqual(blend, vec2(1.0)));
    float value = continuous
        ? continuousBoxValue(q, clip.bounds.zw, radius, blend)
        : boxDistance(q, clip.bounds.zw, vec4(radius));
    float footprint = max(fwidth(value), 1e-6);
    if (insideMaskRegion(q, clip)) {
        return 1.0;
    }
    return saturate(0.5 - value / footprint);
}

float roundedClipCoverage(vec2 p, uint offset, uint count) {
    float coverage = 1.0;
    for (uint index = 0u; index < count; index += 1u) {
        coverage *= roundedClipTerm(p, clips[offset + index], true);
    }
    return coverage;
}
