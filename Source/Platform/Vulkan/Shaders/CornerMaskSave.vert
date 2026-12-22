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

layout(std430, set = 0, binding = 1) readonly buffer SavedRegionsBuffer {
    SavedRegion regions[];
};

layout(location = 0) flat out uint outRegion;

void main() {
    vec2 corner = vec2(float(gl_VertexIndex & 1), float((gl_VertexIndex >> 1) & 1));
    uint region = uint(gl_InstanceIndex);
    vec4 rect = regions[region].clipRect;
    gl_Position = vec4(mix(rect.xy, rect.zw, corner), 0.0, 1.0);
    outRegion = region;
}
