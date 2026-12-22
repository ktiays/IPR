//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

// An SDF effect drawn in the destination's composite pass (CompositeSDFEffect.wgsl), one program per effect
// kind (`IPR_SDF_EFFECT_KIND`). Assembled after Composite.glsl, SDFElement.glsl and SDFEffect.glsl. The field
// is `sourceTexture`, read nearest.

#ifdef IPR_FRAGMENT

// Metal's `inputSize`: the effect's input in pixels.
layout(std140) uniform SDFInputSize {
    vec2 sdfInputSize;
};

void main() {
    vec2 t = compositePosition();
    // The field's pixel the destination pixel reads: the quad's position mapped through the entry's atlas rect
    // onto the input's pixels.
    vec2 pixel = mix(vAtlasRect.xy, vAtlasRect.zw, t) * sdfInputSize;
    // Metal's `compositeCoverage`: the clips' and edges' coverage times the opacity.
    float coverage = vOpacity * compositeCoverage(t);
    vec4 color = IPR_SDF_EFFECT_COLOR(effectTexel(effect.field, sourceTexture, pixel));
    // The effect's colour times the draw colour's tint (one unless a fold tints the layer's node colour) and the
    // coverage.
    fragColor = color * (vec4(vTint.rgb, 1.0) * coverage);
}

#endif
