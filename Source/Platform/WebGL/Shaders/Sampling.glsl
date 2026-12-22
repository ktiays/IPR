//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

// ShaderTypes.h `clampUVToSampleRect` (Sampling.wgsl): linear filtering never reads outside the
// initialized texels.
#ifdef IPR_FRAGMENT

vec2 clampUVToSampleRect(vec2 uv, vec4 sampleRect, vec2 textureSize) {
    vec2 halfTexel = 0.5 / textureSize;
    vec2 lo = sampleRect.xy + halfTexel;
    vec2 hi = sampleRect.zw - halfTexel;
    return clamp(uv, min(lo, hi), max(lo, hi));
}

#endif
