//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

// Gradient layer fill assembled after Composite.glsl. The color map is `sourceTexture`
// and the dither noise tile is `noiseTexture` at unit 2.

layout(std140) uniform GradientDrawParameters {
    vec4 coordinates;
    uint function;
    float noiseScale;
} gradient;

#ifdef IPR_FRAGMENT

const uint kGradientRadial = 1u;
const uint kGradientConic = 2u;
const float kHalfPi = 1.57079632679;
const float kInverseTwoPi = 0.15915494309;

uniform sampler2D noiseTexture;

void main() {
    vec2 t = compositePosition();
    vec2 unit = mix(vAtlasRect.xy, vAtlasRect.zw, t);
    vec4 c = gradient.coordinates;
    float x = dot(unit - c.xy, c.zw);
    if (gradient.function == kGradientRadial) {
        vec2 point = mix(c.xy, c.zw, unit);
        x = sqrt(dot(point, point) + 1e-6);
    } else if (gradient.function == kGradientConic) {
        float a = mix(-1.0, 1.0, unit.x) - c.z;
        float b = mix(1.0, -1.0, unit.y) + c.w;
        vec2 point = vec2(c.x * a - c.y * b, c.y * a + c.x * b);
        float angle = (point.x == 0.0) ? ((point.y < 0.0) ? -kHalfPi : kHalfPi) : atan(point.y, point.x);
        x = 0.5 - angle * kInverseTwoPi;
    }
    vec4 color = textureLod(sourceTexture, vec2(x, 0.5), 0.0);
    vec4 result = color * (drawColor() * compositeCoverage(t));
    if (gradient.noiseScale != 0.0) {
        uvec2 pixel = uvec2(gl_FragCoord.xy);
        vec4 n = (texelFetch(noiseTexture, ivec2(pixel % uvec2(32u)), 0) - vec4(0.5)) * gradient.noiseScale;
        vec3 rgb = n.rgb * result.a + result.rgb;
        float alpha = saturate(((result.a > 0.0 && result.a < 1.0) ? n.a : 0.0) + result.a);
        bool inSDR = all(greaterThanEqual(result.rgb, vec3(0.0))) && all(lessThanEqual(result.rgb, vec3(result.a)));
        result = vec4(inSDR ? clamp(rgb, vec3(0.0), vec3(alpha)) : max(rgb, vec3(0.0)), alpha);
    }
    fragColor = result;
}

#endif
