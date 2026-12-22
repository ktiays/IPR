//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

// One level of a mipmap chain (Mipmap.wgsl): the mean of the 2 x 2 block of the level above, clamped at its
// last row and column. The level above is the texture's base level while the pass runs, so `texelFetch` reads
// it at level 0. Assembled after Common.glsl.

#ifdef IPR_VERTEX
// One triangle covering the target level.
void main() {
    vec2 corner = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
    gl_Position = iprPosition(vec4(corner * 2.0 - 1.0, 0.0, 1.0));
}
#endif

#ifdef IPR_FRAGMENT
uniform sampler2D source;
layout(location = 0) out vec4 fragColor;

void main() {
    ivec2 last = textureSize(source, 0) - 1;
    ivec2 base = ivec2(gl_FragCoord.xy) * 2;
    vec4 sum = texelFetch(source, min(base, last), 0) + texelFetch(source, min(base + ivec2(1, 0), last), 0) +
        texelFetch(source, min(base + ivec2(0, 1), last), 0) + texelFetch(source, min(base + ivec2(1, 1), last), 0);
    fragColor = sum * 0.25;
}
#endif
