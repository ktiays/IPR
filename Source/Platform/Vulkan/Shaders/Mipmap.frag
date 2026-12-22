//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#version 450

layout(set = 0, binding = 0) uniform sampler2D source;
layout(location = 0) out vec4 outColor;

void main() {
    ivec2 last = textureSize(source, 0) - ivec2(1);
    ivec2 base = ivec2(gl_FragCoord.xy) * 2;
    vec4 sum = texelFetch(source, min(base, last), 0) +
        texelFetch(source, min(base + ivec2(1, 0), last), 0) +
        texelFetch(source, min(base + ivec2(0, 1), last), 0) +
        texelFetch(source, min(base + ivec2(1, 1), last), 0);
    outColor = sum * 0.25;
}
