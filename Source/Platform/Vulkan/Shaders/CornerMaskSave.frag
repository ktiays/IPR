//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#version 450

struct SavedRegion {
    vec4 clipRect;
    ivec2 offset;
    ivec2 padding;
};

layout(set = 0, binding = 0) uniform sampler2D destination;

layout(std430, set = 0, binding = 1) readonly buffer SavedRegionsBuffer {
    SavedRegion regions[];
};

layout(location = 0) flat in uint inRegion;
layout(location = 0) out vec4 outColor;

void main() {
    outColor = texelFetch(destination, ivec2(gl_FragCoord.xy) - regions[inRegion].offset, 0);
}
