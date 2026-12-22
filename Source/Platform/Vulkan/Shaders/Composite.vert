//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#version 450

layout(location = 0) in vec4 inAtlasRect;
layout(location = 1) in vec4 inSampleRect;
layout(location = 2) in vec4 inPositionRect;
layout(location = 3) in vec4 inPieceRect;
layout(location = 4) in vec4 inPixelMap;
layout(location = 5) in vec4 inEdgeCoverage;
layout(location = 6) in vec4 inTint;
layout(location = 7) in vec2 inLocalSize;
layout(location = 8) in float inOpacity;
layout(location = 9) in uint inClipOffset;
layout(location = 10) in uint inClipCount;

layout(location = 0) flat out vec4 vAtlasRect;
layout(location = 1) flat out vec4 vSampleRect;
layout(location = 2) flat out vec4 vPixelMap;
layout(location = 3) flat out vec4 vEdgeCoverage;
layout(location = 4) flat out vec4 vTint;
layout(location = 5) flat out vec2 vLocalSize;
layout(location = 6) flat out float vOpacity;
layout(location = 7) flat out uint vClipOffset;
layout(location = 8) flat out uint vClipCount;

void main() {
    vec2 corner = vec2(float(gl_VertexIndex & 1), float((gl_VertexIndex >> 1) & 1));
    vec2 t = vec2(
        (corner.x > 0.5) ? inPieceRect.z : inPieceRect.x,
        (corner.y > 0.5) ? inPieceRect.w : inPieceRect.y
    );
    vec2 clipPos = mix(inPositionRect.xy, inPositionRect.zw, t);
    gl_Position = vec4(clipPos.x, -clipPos.y, 0.0, 1.0);
    vAtlasRect = inAtlasRect;
    vSampleRect = inSampleRect;
    vPixelMap = inPixelMap;
    vEdgeCoverage = inEdgeCoverage;
    vTint = inTint;
    vLocalSize = inLocalSize;
    vOpacity = inOpacity;
    vClipOffset = inClipOffset;
    vClipCount = inClipCount;
}
