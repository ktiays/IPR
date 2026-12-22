//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#version 450

struct ShadowParameters {
    vec4 color;
    vec4 coefficients[2];
    vec4 sourceRect;
    uint kind;
    uint inverted;
    uint punchout;
    uint sourceKind;
    vec4 sourceParameters;
    vec4 meshTransform;
};

layout(std430, set = 1, binding = 3) readonly buffer ShadowBuffer {
    ShadowParameters shadow;
};

layout(location = 4) in vec4 inPixelMap;
layout(location = 5) in vec4 inEdgeCoverage;
layout(location = 7) in vec2 inLocalSize;
layout(location = 8) in float inOpacity;
layout(location = 9) in uint inClipOffset;
layout(location = 10) in uint inClipCount;
layout(location = 11) in vec2 inMeshPosition;
layout(location = 12) in vec2 inMeshPrimary;
layout(location = 13) in vec2 inMeshSource;

layout(location = 0) out vec2 vPrimary;
layout(location = 1) out vec2 vSource;
layout(location = 2) flat out vec4 vEdgeCoverage;
layout(location = 3) flat out vec4 vPixelMap;
layout(location = 4) flat out vec2 vLocalSize;
layout(location = 5) flat out float vOpacity;
layout(location = 6) flat out uint vClipOffset;
layout(location = 7) flat out uint vClipCount;

void main() {
    vec2 clipPos = inMeshPosition * shadow.meshTransform.xy + shadow.meshTransform.zw;
    gl_Position = vec4(clipPos.x, -clipPos.y, 0.0, 1.0);
    vPrimary = inMeshPrimary;
    vSource = inMeshSource;
    vEdgeCoverage = inEdgeCoverage;
    vPixelMap = inPixelMap;
    vLocalSize = inLocalSize;
    vOpacity = inOpacity;
    vClipOffset = inClipOffset;
    vClipCount = inClipCount;
}
