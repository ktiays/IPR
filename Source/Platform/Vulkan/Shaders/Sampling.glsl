//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

vec2 clampUVToSampleRect(vec2 uv, vec4 sampleRect, vec2 texSize) {
    vec2 halfTexel = 0.5 / texSize;
    vec2 lo = sampleRect.xy + halfTexel;
    vec2 hi = sampleRect.zw - halfTexel;
    return clamp(uv, min(lo, hi), max(lo, hi));
}
