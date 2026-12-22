//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

// Render-form backdrop capture copy (direct copy, 4-tap downsample, or 16-tap downsample),
// selected by `IPR_BACKDROP_DOWNSAMPLE_MODE`. Assembled after Common.glsl.

// Metal's `BackdropCopyUniforms`: the buffer's and the source's texture sizes and the downsample taps in source
// texels.
layout(std140) uniform BackdropCopyUniforms {
    vec2 targetSize;
    vec2 sourceSize;
    vec4 offsets[4];
    vec4 weights;
} u;

#ifdef IPR_VERTEX
layout(location = 0) in vec2 inPosition;
layout(location = 1) in vec2 inTexcoord;

out vec2 vTexcoord;

void main() {
    vec2 clip = inPosition / u.targetSize * 2.0 - 1.0;
    gl_Position = iprPosition(vec4(clip.x, -clip.y, 0.0, 1.0));
    vTexcoord = inTexcoord / u.sourceSize;
}
#endif

#ifdef IPR_FRAGMENT
uniform sampler2D source;
in vec2 vTexcoord;
layout(location = 0) out vec4 fragColor;

void main() {
    #if IPR_BACKDROP_DOWNSAMPLE_MODE == 0
        fragColor = textureLod(source, vTexcoord, 0.0);
    #elif IPR_BACKDROP_DOWNSAMPLE_MODE == 1
        vec2 texel = 1.0 / u.sourceSize;
        vec4 sum = vec4(0.0);
        for (int index = 0; index < 4; index++) {
            sum = fma(textureLod(source, vTexcoord + u.offsets[index].xy * texel, 0.0), vec4(u.weights[index]), sum);
        }
        fragColor = sum;
    #else
        // Sixteen-tap downsample: the four offsets, then each with y negated, then with x negated, then with
        // both.
        vec2 texel = 1.0 / u.sourceSize;
        vec2 signs[4] = vec2[4](vec2(1.0, 1.0), vec2(1.0, -1.0), vec2(-1.0, 1.0), vec2(-1.0, -1.0));
        vec4 sum = vec4(0.0);
        for (int sign = 0; sign < 4; sign++) {
            for (int index = 0; index < 4; index++) {
                vec2 offset = u.offsets[index].xy * signs[sign];
                sum = fma(textureLod(source, vTexcoord + offset * texel, 0.0), vec4(1.0 / 16.0), sum);
            }
        }
        fragColor = sum;
    #endif
}
#endif
