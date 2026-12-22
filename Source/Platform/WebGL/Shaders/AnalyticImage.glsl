//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

// Analytic circle and supercircle coverage helpers.

#ifdef IPR_FRAGMENT

float circleImageCoverage(vec2 uv) {
    float radius = length(uv);
    return saturate((1.0 - radius) / max(fwidth(radius), 1e-4) + 0.5);
}

float supercircleImageCoverage(vec2 uv, vec2 blend) {
    vec2 p = abs(uv);
    float largest = max(p.x, p.y);
    float t = (largest > 0.0) ? saturate(min(p.x, p.y) / largest) : 0.0;
    float continuous = length(p) + 1.0 - 1.0 / (1.0 - t * t * continuousCornerQuartic(t));
    float circular = continuousCornerCircularRadius(p);
    float axisWeight = (p.y > p.x) ? blend.x : blend.y;
    float signedField = mix(continuous, circular, axisWeight) - 1.0;
    float footprint = max(fwidth(signedField + 1.0), 1e-4);
    return saturate(0.5 - signedField / footprint);
}

#endif
