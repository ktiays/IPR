//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

// A masked layer's entry (CompositeMask.wgsl). Assembled after Composite.glsl. The mask is `maskTexture`
// at unit 2 with linear sampling.

// Metal's `shader::LayerMaskUniforms`.
layout(std140) uniform LayerMaskParameters {
    vec4 transform;
    vec4 sampleRect;
    uint inverts;
} layerMask;

#ifdef IPR_FRAGMENT

uniform sampler2D maskTexture;

void main() {
    vec2 t = compositePosition();
    vec2 uv = mix(vAtlasRect.xy, vAtlasRect.zw, t);
    vec2 size = vec2(textureSize(sourceTexture, 0));
    vec4 color = texture(sourceTexture, clampUVToSampleRect(uv, vSampleRect, size));
    vec2 maskSize = vec2(textureSize(maskTexture, 0));
    vec2 maskUV = clampUVToSampleRect(uv * layerMask.transform.xy + layerMask.transform.zw, layerMask.sampleRect, maskSize);
    float alpha = texture(maskTexture, maskUV).a;
    if (layerMask.inverts != 0u) {
        alpha = 1.0 - alpha;
    }
    fragColor = color * (drawColor() * compositeCoverage(t)) * alpha;
}

#endif
