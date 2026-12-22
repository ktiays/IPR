//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

// The reduction of a captured backdrop's colour for its luminance (BackdropLuma.wgsl's sums, as fragment
// passes): each output texel is the sum of an 8 × 8 block of the input from `origin`, within `bounds`. The first
// pass reads the backdrop; later passes read the previous pass's RGBA32F sums, until one texel remains.
// Assembled after Common.glsl.

layout(std140) uniform BackdropLumaUniforms {
    ivec2 origin;
    ivec2 bounds;
} u;

#ifdef IPR_VERTEX
void main() {
    gl_Position = iprPosition(vec4(stripCorner(gl_VertexID) * 2.0 - 1.0, 0.0, 1.0));
}
#endif

#ifdef IPR_FRAGMENT
uniform sampler2D source;
layout(location = 0) out vec4 fragColor;

void main() {
    ivec2 base = u.origin + ivec2(gl_FragCoord.xy) * 8;
    vec4 sum = vec4(0.0);
    for (int y = 0; y < 8; y++) {
        for (int x = 0; x < 8; x++) {
            ivec2 position = base + ivec2(x, y);
            if (all(lessThan(position, u.bounds))) {
                sum += texelFetch(source, position, 0);
            }
        }
    }
    fragColor = sum;
}
#endif
