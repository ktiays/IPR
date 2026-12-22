//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#version 450

layout(set = 0, binding = 0) uniform sampler2D logicalSource;

layout(push_constant) uniform PresentConstants {
    uint transform;
    uint dstWidth;
    uint dstHeight;
} pc;

layout(location = 0) out vec4 outColor;

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    int w = int(pc.dstWidth);
    int h = int(pc.dstHeight);
    ivec2 srcCoord = p;

    // VkSurfaceTransformFlagBitsKHR bit values:
    //   0x001 = IDENTITY
    //   0x002 = ROTATE_90
    //   0x004 = ROTATE_180
    //   0x008 = ROTATE_270
    //   0x010 = HORIZONTAL_MIRROR
    //   0x020 = HORIZONTAL_MIRROR_ROTATE_90
    //   0x040 = HORIZONTAL_MIRROR_ROTATE_180
    //   0x080 = HORIZONTAL_MIRROR_ROTATE_270
    if (pc.transform == 0x002u) {
        srcCoord = ivec2(p.y, w - 1 - p.x);
    } else if (pc.transform == 0x004u) {
        srcCoord = ivec2(w - 1 - p.x, h - 1 - p.y);
    } else if (pc.transform == 0x008u) {
        srcCoord = ivec2(h - 1 - p.y, p.x);
    } else if (pc.transform == 0x010u) {
        srcCoord = ivec2(w - 1 - p.x, p.y);
    } else if (pc.transform == 0x020u) {
        srcCoord = ivec2(h - 1 - p.y, w - 1 - p.x);
    } else if (pc.transform == 0x040u) {
        srcCoord = ivec2(p.x, h - 1 - p.y);
    } else if (pc.transform == 0x080u) {
        srcCoord = ivec2(p.y, p.x);
    }

    ivec2 srcLimit = textureSize(logicalSource, 0) - ivec2(1);
    outColor = texelFetch(logicalSource, clamp(srcCoord, ivec2(0), srcLimit), 0);
}
