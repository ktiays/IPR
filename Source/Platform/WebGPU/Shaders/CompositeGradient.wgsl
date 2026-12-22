//
//  Created by ktiays on 2026/11/14.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

const kGradientRadial: u32 = 1u;
const kGradientConic: u32 = 2u;
const kHalfPi: f32 = 1.57079632679;
const kInverseTwoPi: f32 = 0.15915494309;

struct GradientDrawParameters {
    coordinates: vec4f,
    function: u32,
    noiseScale: f32,
}

@group(1) @binding(2) var noiseTexture: texture_2d<f32>;
@group(1) @binding(3) var<storage, read> gradient: GradientDrawParameters;

@fragment
fn compositeGradientFragment(in: VertexOut) -> @location(0) vec4f {
    let t = (in.position.xy - in.pixelMap.xy) * in.pixelMap.zw;
    let unit = mix(in.atlasRect.xy, in.atlasRect.zw, t);
    let c = gradient.coordinates;
    var x = dot(unit - c.xy, c.zw);
    if (gradient.function == kGradientRadial) {
        let point = mix(c.xy, c.zw, unit);
        x = sqrt(dot(point, point) + 1e-6);
    } else if (gradient.function == kGradientConic) {
        let a = mix(-1.0, 1.0, unit.x) - c.z;
        let b = mix(1.0, -1.0, unit.y) + c.w;
        let point = vec2f(c.x * a - c.y * b, c.y * a + c.x * b);
        let halfPi = select(kHalfPi, -kHalfPi, point.y < 0.0);
        let angle = select(atan2(point.y, point.x), halfPi, point.x == 0.0);
        x = 0.5 - angle * kInverseTwoPi;
    }
    let sample = textureSampleLevel(sourceTexture, sourceSampler, vec2f(x, 0.5), 0.0);
    var result = sample * (drawColor(in) * compositeCoverage(in, t));
    if (gradient.noiseScale != 0.0) {
        let pixel = vec2u(in.position.xy);
        let n = (textureLoad(noiseTexture, vec2i(pixel % vec2u(32u)), 0) - vec4f(0.5)) * gradient.noiseScale;
        let rgb = n.rgb * result.a + result.rgb;
        let alpha = saturate(select(0.0, n.a, result.a > 0.0 && result.a < 1.0) + result.a);
        let inSDR = all(result.rgb >= vec3f(0.0)) && all(result.rgb <= vec3f(result.a));
        let ditheredRGB = select(max(rgb, vec3f(0.0)), clamp(rgb, vec3f(0.0), vec3f(alpha)), inSDR);
        result = vec4f(ditheredRGB, alpha);
    }
    return result;
}
