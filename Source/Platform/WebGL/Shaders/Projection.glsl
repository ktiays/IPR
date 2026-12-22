//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

// The projection draw (`rendering::ProjectionDraw`, Projection.wgsl): every pixel of the target is mapped back
// through the inverse homography into the source, sampled with the UV's own derivatives so a perspective keeps
// its level of detail, and covered by the source's rounded clips. Assembled after Common.glsl,
// RoundedClipCoverage.glsl and Sampling.glsl; the source's clips are rows of the frame's clip table from
// `clipOffset`.

// Metal's `shader::ProjectionUniforms` (`webgl::ProjectionParameters`).
layout(std140) uniform ProjectionParameters {
    uint roundedClipCount;
    uint clipOffset;
    vec4 inverseX;
    vec4 inverseY;
    vec4 inverseW;
    vec4 sourceFrame;
    vec4 atlasRect;
    vec4 sampleRect;
    vec4 clipRect;
    vec2 drawableSize;
} u;

#ifdef IPR_VERTEX
// A four-vertex triangle strip over the whole target.
void main() {
    gl_Position = iprPosition(vec4(stripCorner(gl_VertexID) * 2.0 - 1.0, 0.0, 1.0));
}
#endif

#ifdef IPR_FRAGMENT

uniform sampler2D sourceTexture;
layout(location = 0) out vec4 fragColor;

// Metal's `projectSample`: the source UV of pixel `p`, and whether `p` lies on the source.
bool projectSample(vec2 p, out vec2 uv) {
    vec3 pixel = vec3(p, 1.0);
    float w = dot(u.inverseW.xyz, pixel);
    vec2 local = vec2(dot(u.inverseX.xyz, pixel), dot(u.inverseY.xyz, pixel)) / w;
    uv = mix(u.atlasRect.xy, u.atlasRect.zw, (local - u.sourceFrame.xy) / (u.sourceFrame.zw - u.sourceFrame.xy));
    // Color sampling evaluates derivatives outside coverage too; never send a NaN UV to it.
    if (!finite2(uv)) {
        uv = u.atlasRect.xy;
    }
    return w > 0.0 && w <= 1e6 && finite2(local) && all(lessThan(p, u.drawableSize)) && all(greaterThanEqual(p, u.clipRect.xy)) &&
        all(lessThan(p, u.clipRect.zw)) && all(greaterThanEqual(local, u.sourceFrame.xy)) && all(lessThan(local, u.sourceFrame.zw));
}

void main() {
    vec2 position = gl_FragCoord.xy;
    vec2 uv;
    bool valid = projectSample(position, uv);
    // Derivatives before divergent coverage; the UV's derivatives preserve the perspective's level of detail.
    vec2 dx = dFdx(uv);
    vec2 dy = dFdy(uv);
    uv = clampUVToSampleRect(uv, u.sampleRect, vec2(textureSize(sourceTexture, 0)));
    vec4 value = textureGrad(sourceTexture, uv, dx, dy);
    vec3 pixel = vec3(position, 1.0);
    float divisor = dot(u.inverseW.xyz, pixel);
    vec2 local = vec2(dot(u.inverseX.xyz, pixel), dot(u.inverseY.xyz, pixel)) / divisor - u.sourceFrame.xy;
    // Invalid projected neighbours must not inject NaNs into a valid pixel's derivatives.
    vec2 extent = u.sourceFrame.zw - u.sourceFrame.xy;
    local = finite2(local) ? clamp(local, -extent, 2.0 * extent) : vec2(0.0);
    float coverage = roundedClipCoverage(local, u.clipOffset, u.roundedClipCount);
    fragColor = valid ? value * coverage : vec4(0.0);
}

#endif
