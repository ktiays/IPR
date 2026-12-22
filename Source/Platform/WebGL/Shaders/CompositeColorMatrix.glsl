//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

// A batch whose entries end in a color matrix drawn into the destination (CompositeColorMatrix.wgsl).
// Assembled after Composite.glsl and ColorOperation.glsl.

// Metal's `shader::ColorMatrixDrawUniforms`.
layout(std140) uniform ColorMatrixDrawParameters {
    vec4 columns[5];
    uint operation;
} colorMatrix;

#ifdef IPR_FRAGMENT
void main() {
    vec2 t = compositePosition();
    vec2 size = vec2(textureSize(sourceTexture, 0));
    vec2 uv = clampUVToSampleRect(mix(vAtlasRect.xy, vAtlasRect.zw, t), vSampleRect, size);
    vec4 color = texture(sourceTexture, uv);
    vec4 result = colorOperation(color, colorMatrix.columns, colorMatrix.operation) * drawColor();
    fragColor = result * compositeCoverage(t);
}
#endif
