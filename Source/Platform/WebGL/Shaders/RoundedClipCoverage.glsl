//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

// Rounded clip coverage backed by a GL_RGBA32F data texture (`clipData`, nine texels per clip).

#ifdef IPR_FRAGMENT

uniform highp sampler2D clipData;

const int kClipTexels = 9;
const int kClipTextureWidth = 1024;

struct RoundedClip {
    vec4 bounds;
    vec4 radii;
    vec4 blendX;
    vec4 blendY;
    uint index;
    bool continuous;
    uint maskRegionCount;
    vec2 scale;
};

vec4 clipTexel(uint index, int texel) {
    int t = int(index) * kClipTexels + texel;
    return texelFetch(clipData, ivec2(t % kClipTextureWidth, t / kClipTextureWidth), 0);
}

RoundedClip loadClip(uint index) {
    RoundedClip clip;
    clip.bounds = clipTexel(index, 0);
    clip.radii = clipTexel(index, 1);
    clip.blendX = clipTexel(index, 2);
    clip.blendY = clipTexel(index, 3);
    vec4 last = clipTexel(index, 8);
    clip.index = index;
    clip.continuous = last.x != 0.0;
    clip.maskRegionCount = uint(last.y);
    clip.scale = last.zw;
    return clip;
}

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

float unevenCornerCoverage(vec2 q, RoundedClip clip, int corner, vec2 signVec, vec2 pixelFootprint) {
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
    float coverage = unevenCornerCoverage(q, clip, 0, vec2(-1.0, -1.0), pixelFootprint);
    coverage = min(coverage, unevenCornerCoverage(q, clip, 1, vec2(-1.0, 1.0), pixelFootprint));
    coverage = min(coverage, unevenCornerCoverage(q, clip, 2, vec2(1.0, 1.0), pixelFootprint));
    coverage = min(coverage, unevenCornerCoverage(q, clip, 3, vec2(1.0, -1.0), pixelFootprint));
    return coverage;
}

bool insideMaskRegion(vec2 q, RoundedClip clip) {
    for (uint region = 0u; region < clip.maskRegionCount; region += 1u) {
        vec4 bounds = clipTexel(clip.index, 4 + int(region));
        if (all(greaterThanEqual(q, bounds.xy)) && all(lessThan(q, bounds.zw))) {
            return true;
        }
    }
    return false;
}

float roundedClipTerm(vec2 p, RoundedClip clip, bool allowsContinuous) {
    vec2 q = (p - clip.bounds.xy) * clip.scale;
    if (allowsContinuous && clip.continuous && any(notEqual(clip.radii, vec4(clip.radii.x)))) {
        float coverage = unevenContinuousCoverage(q, clip);
        if (insideMaskRegion(q, clip)) {
            return 1.0;
        }
        return coverage;
    }
    int corner = (q.x > 0.0) ? ((q.y > 0.0) ? 2 : 3) : ((q.y > 0.0) ? 1 : 0);
    float radius = clip.radii[corner];
    vec2 blend = vec2(clip.blendX[corner], clip.blendY[corner]);
    bool continuous = allowsContinuous && clip.continuous && radius > 0.0 && !all(greaterThanEqual(blend, vec2(1.0)));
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
        coverage *= roundedClipTerm(p, loadClip(offset + index), true);
    }
    return coverage;
}

#endif
