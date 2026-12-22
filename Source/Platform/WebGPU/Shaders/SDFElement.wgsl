//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

const kSDFCornerExpansion: f32 = 1.516390;
const kSDFCornerInset: f32 = kSDFCornerExpansion - 1.0;
const kSDFCornerInverseExpansion: f32 = 1.0 / kSDFCornerExpansion;
const kSDFCornerCircularOffset: f32 = 1.0 - kSDFCornerInverseExpansion;
const kSDFCornerBlendScale: f32 = 1.0 / kSDFCornerInset;

fn sdfCornerQuartic(t: f32) -> f32 {
    return (((-0.5398552 * t + 1.8142069) * t - 1.9336953) * t + 0.3369532) * t + 0.4460091;
}

fn sdfCornerCircularRadius(u: vec2f) -> f32 {
    let circular = max(kSDFCornerExpansion * u - kSDFCornerInset, vec2f(0.0));
    return kSDFCornerInverseExpansion * length(circular) + kSDFCornerCircularOffset;
}

struct SDFFieldInput {
    atlasRectPx: vec4f,
    sampleRectPx: vec4f,
    frameMin: vec2f,
    frameMax: vec2f,
    elementMatrix: vec4f,
    elementOffset: vec2f,
    halfSize: vec2f,
    radii: vec4f,
    gradientMatrix: vec4f,
    blend: vec2f,
    ovalization: f32,
    perCorner: i32,
    inlined: i32,
    present: i32,
}

fn sdfCorner(p: vec2f, halfSize: vec2f, radius: f32, blend: vec2f) -> vec3f {
    let absRadius = abs(radius);
    let extent = absRadius * kSDFCornerExpansion;
    let inset = mix(extent, absRadius, max(blend.x, blend.y));
    let q = p - halfSize + inset;
    let u = abs(max(vec2f(0.0), (p - halfSize + extent) / extent));
    let magnitude = length(u);
    let hi = max(u.x, u.y);
    let lo = min(u.x, u.y);
    let t = select(0.0, saturate(lo / hi), hi > 0.0);
    let continuous = magnitude + 1.0 - 1.0 / (1.0 - t * t * saturate(magnitude) * sdfCornerQuartic(t));
    let circular = sdfCornerCircularRadius(u);
    let alongX = mix(continuous, circular, blend.x);
    let alongY = mix(continuous, circular, blend.y);
    let axisSign = select(-1.0, 1.0, u.y > u.x);
    let contourOffset = mix(alongX, alongY, saturate(0.5 - axisSign + axisSign * t)) - 1.0;

    let outside = max(vec2f(0.0), q);
    let squared = dot(outside, outside);
    var gradient = select(vec2f(0.0, 1.0), vec2f(1.0, 0.0), q.x > q.y);
    if (squared > 0.0) {
        let normal = outside / sqrt(squared);
        if (normal.x + normal.y > 0.0) {
            gradient = normal;
        }
    }
    let distance = min(max(q.x, q.y), 0.0) + extent * contourOffset;
    return vec3f(distance, gradient);
}

fn sdfBox(p: vec2f, halfSize: vec2f) -> vec3f {
    let q = abs(p) - halfSize;
    let signs = vec2f(select(-1.0, 1.0, p.x >= 0.0), select(-1.0, 1.0, p.y >= 0.0));
    let axis = select(vec2f(0.0, 1.0), vec2f(1.0, 0.0), q.x > q.y);
    return vec3f(max(q.x, q.y), axis * signs);
}

fn sdfPerCornerShape(p: vec2f, halfSize: vec2f, radii: vec4f) -> vec3f {
    let means = (vec4f(radii.x, radii.y, radii.w, radii.x) + vec4f(radii.y, radii.w, radii.z, radii.z)) * 0.5;
    let sides = select(
        vec4f(1.0),
        saturate((kSDFCornerExpansion + vec4f(halfSize, halfSize) / means) * kSDFCornerBlendScale),
        means < vec4f(0.0)
    );
    let quadrantSigns = array<vec2f, 4>(
        vec2f(1.0, 1.0),
        vec2f(-1.0, 1.0),
        vec2f(1.0, -1.0),
        vec2f(-1.0, -1.0)
    );
    let cornerBlends = array<vec2f, 4>(
        vec2f(sides.x, sides.w),
        vec2f(sides.x, sides.y),
        vec2f(sides.z, sides.w),
        vec2f(sides.z, sides.y)
    );
    var best = sdfCorner(p, halfSize, radii.x, cornerBlends[0]);
    for (var index = 1u; index < 4u; index += 1u) {
        let signVec = quadrantSigns[index];
        let candidate = sdfCorner(p * signVec, halfSize, radii[index], cornerBlends[index]);
        if (candidate.x > best.x) {
            best = vec3f(candidate.x, candidate.yz * signVec);
        }
    }
    return best;
}

fn sdfElementTexel(
    p: vec2f,
    halfSize: vec2f,
    radii: vec4f,
    blend: vec2f,
    perCorner: bool,
    ovalization: f32,
    gradientMatrix: vec4f,
    box: bool
) -> vec4f {
    var shape: vec3f;
    if (box) {
        shape = sdfBox(p, halfSize);
    } else if (!perCorner) {
        shape = sdfCorner(abs(p), halfSize, radii.x, blend);
        shape = vec3f(shape.x, shape.yz * vec2f(select(-1.0, 1.0, p.x >= 0.0), select(-1.0, 1.0, p.y >= 0.0)));
    } else {
        shape = sdfPerCornerShape(p, halfSize, radii);
    }
    let ellipse = vec2f(p.x, halfSize.x * p.y / max(halfSize.y, 1e-6));
    let ellipseSquared = dot(ellipse, ellipse);
    let radial = select(shape.yz, ellipse * inverseSqrt(ellipseSquared), ellipseSquared > 0.0);
    let mixed = mix(shape.yz, radial, ovalization);
    let mixedSquared = dot(mixed, mixed);
    let normalized = select(shape.yz, mixed * inverseSqrt(mixedSquared), mixedSquared > 0.0);
    let gradient = vec2f(
        gradientMatrix.x * normalized.x + gradientMatrix.y * normalized.y,
        gradientMatrix.z * normalized.x + gradientMatrix.w * normalized.y
    );
    return vec4f(shape.x, gradient, 1.0);
}

// C^2 cubic polynomial smooth-min modulated by chord-based normal opposition sin^2(theta / 2),
// calibrated with k = 1.5 * k_eff so the bridge depth at d_a == d_b equals k_eff / 4.
fn sdfUnion(source: vec4f, destination: vec4f, smoothness: f32) -> vec4f {
    if (destination.w < 0.5) {
        return vec4f(source.xyz, 1.0);
    }
    let normalDiff = source.yz - destination.yz;
    let opposition = min(1.0, 0.25 * dot(normalDiff, normalDiff));
    let k = 1.5 * smoothness * opposition;
    if (k <= 1e-5) {
        return select(vec4f(destination.xyz, 1.0), vec4f(source.xyz, 1.0), source.x <= destination.x);
    }
    let h = max(k - abs(source.x - destination.x), 0.0) / k;
    let distance = min(source.x, destination.x) - (1.0 / 6.0) * k * h * h * h;
    let halfH2 = 0.5 * h * h;
    let sourceWeight = select(halfH2, 1.0 - halfH2, source.x <= destination.x);
    return vec4f(distance, mix(destination.yz, source.yz, sourceWeight), 1.0);
}

// C^2 cubic polynomial smooth-max for subtraction modulated by opposing normal alignment.
fn sdfSubtraction(source: vec4f, destination: vec4f, smoothness: f32) -> vec4f {
    if (destination.w < 0.5) {
        return vec4f(0.0);
    }
    let cutDist = -source.x;
    let cutGrad = -source.yz;
    let normalSum = source.yz + destination.yz;
    let opposition = min(1.0, 0.25 * dot(normalSum, normalSum));
    let k = 1.5 * smoothness * opposition;
    if (k <= 1e-5) {
        return select(vec4f(cutDist, cutGrad, 1.0), vec4f(destination.xyz, 1.0), destination.x >= cutDist);
    }
    let h = max(k - abs(destination.x - cutDist), 0.0) / k;
    let distance = max(destination.x, cutDist) + (1.0 / 6.0) * k * h * h * h;
    let halfH2 = 0.5 * h * h;
    let destWeight = select(halfH2, 1.0 - halfH2, destination.x >= cutDist);
    return vec4f(distance, mix(cutGrad, destination.yz, destWeight), 1.0);
}

fn sdfFieldTexel(field: SDFFieldInput, surface: texture_2d<f32>, fieldSampler: sampler, pixel: vec2f) -> vec4f {
    if (field.inlined != 0) {
        let p = vec2f(dot(field.elementMatrix.xz, pixel), dot(field.elementMatrix.yw, pixel)) + field.elementOffset;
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
    let position = mix(field.atlasRectPx.xy, field.atlasRectPx.zw, (pixel - field.frameMin) / (field.frameMax - field.frameMin));
    let size = vec2f(textureDimensions(surface));
    let clamped = clamp(position, field.sampleRectPx.xy + 0.5, field.sampleRectPx.zw - 0.5);
    return textureSample(surface, fieldSampler, clamped / size);
}
