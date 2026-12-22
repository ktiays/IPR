//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

// The mesh draw (`rendering::MeshDraw`, MeshDraw.wgsl): each homogeneous position is mapped by the draw's
// matrix, the texture coordinate interpolates perspective-correctly over the face's projective weights, is
// clamped to the draw's texels and samples the group with the layer's filters. Pixels outside the layer's
// bounds clip planes write nothing (transparent, which the source-over blend leaves unchanged): the sample
// stays in uniform control flow. Assembled after Common.glsl.

// Metal's `shader::MeshUniforms` (`webgl::MeshParameters`).
layout(std140) uniform MeshParameters {
    vec4 matrix[4];
    vec4 textureClamp;
    vec4 clipPlanes[4];
    uint clipPlaneCount;
} u;

#ifdef IPR_VERTEX

// Metal's `shader::MeshVertex`.
layout(location = 0) in vec4 inPosition;
layout(location = 1) in vec2 inTexcoord;

out vec2 vTexcoord;

void main() {
    mat4 matrix = mat4(u.matrix[0], u.matrix[1], u.matrix[2], u.matrix[3]);
    gl_Position = iprPosition(matrix * inPosition);
    vTexcoord = inTexcoord;
}

#endif

#ifdef IPR_FRAGMENT

in vec2 vTexcoord;
uniform sampler2D sourceTexture;
layout(location = 0) out vec4 fragColor;

void main() {
    vec2 texcoord = clamp(vTexcoord, u.textureClamp.xy, u.textureClamp.zw);
    vec4 value = texture(sourceTexture, texcoord);
    bool inside = true;
    for (uint index = 0u; index < u.clipPlaneCount; index++) {
        vec4 plane = u.clipPlanes[index];
        inside = inside && plane.x * gl_FragCoord.x + plane.y * gl_FragCoord.y + plane.z >= 0.0;
    }
    fragColor = inside ? value : vec4(0.0);
}

#endif
