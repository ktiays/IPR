//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//


// Metal's `shader::ColorMatrixDrawUniforms`.
struct ColorMatrixDrawParameters {
    columns: array<vec4f, 5>,
    operation: u32,
}

@group(1) @binding(2) var<storage, read> colorMatrix: ColorMatrixDrawParameters;

@fragment
fn compositeColorMatrixFragment(in: VertexOut) -> @location(0) vec4f {
    let t = (in.position.xy - in.pixelMap.xy) * in.pixelMap.zw;
    let textureSize = vec2f(textureDimensions(sourceTexture));
    let uv = clampUVToSampleRect(mix(in.atlasRect.xy, in.atlasRect.zw, t), in.sampleRect, textureSize);
    let sample = textureSample(sourceTexture, sourceSampler, uv);
    let result = colorOperation(sample, colorMatrix.columns, colorMatrix.operation) * drawColor(in);
    return result * compositeCoverage(in, t);
}
