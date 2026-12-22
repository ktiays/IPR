//
//  Created by ktiays on 2026/11/14.
//  Copyright (c) 2026 ktiays. All rights reserved.
//


// Metal's `shader::LayerMaskUniforms`.
struct LayerMaskParameters {
    transform: vec4f,
    sampleRect: vec4f,
    inverts: u32,
}

@group(1) @binding(2) var maskTexture: texture_2d<f32>;
@group(1) @binding(3) var maskSampler: sampler;
@group(1) @binding(4) var<storage, read> layerMask: LayerMaskParameters;

@fragment
fn compositeMaskedFragment(in: VertexOut) -> @location(0) vec4f {
    let t = (in.position.xy - in.pixelMap.xy) * in.pixelMap.zw;
    let uv = mix(in.atlasRect.xy, in.atlasRect.zw, t);
    let textureSize = vec2f(textureDimensions(sourceTexture));
    let color = textureSample(sourceTexture, sourceSampler, clampUVToSampleRect(uv, in.sampleRect, textureSize));
    let maskSize = vec2f(textureDimensions(maskTexture));
    let maskUV = clampUVToSampleRect(uv * layerMask.transform.xy + layerMask.transform.zw, layerMask.sampleRect, maskSize);
    var alpha = textureSample(maskTexture, maskSampler, maskUV).a;
    if (layerMask.inverts != 0u) {
        alpha = 1.0 - alpha;
    }
    return color * (drawColor(in) * compositeCoverage(in, t)) * alpha;
}
