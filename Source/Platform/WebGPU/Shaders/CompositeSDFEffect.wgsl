//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//


@group(1) @binding(2) var<storage, read> compositeGlassDisplacement: SDFGlassDisplacementUniforms;
@group(1) @binding(3) var<storage, read> compositeKeyFillHighlight: SDFKeyFillHighlightUniforms;
@group(1) @binding(4) var<storage, read> compositeDiffuseKeyFillHighlight: SDFDiffuseKeyFillHighlightUniforms;
@group(1) @binding(5) var<storage, read> compositeVisualization: SDFVisualizationUniforms;
// Metal's `inputSize`: the effect's input in pixels.
@group(1) @binding(6) var<storage, read> sdfInputSize: vec2f;

// The field's pixel the destination pixel reads: the quad's position mapped through the entry's atlas rect onto
// the input's pixels.
fn compositeSDFPixel(in: VertexOut, t: vec2f) -> vec2f {
    return mix(in.atlasRect.xy, in.atlasRect.zw, t) * sdfInputSize;
}

// Metal's `compositeCoverage`: the clips' and edges' coverage times the opacity.
fn compositeSDFCoverage(in: VertexOut, t: vec2f) -> f32 {
    return in.opacity * compositeCoverage(in, t);
}

// The effect's colour times the draw colour's tint (one unless a fold tints the layer's node colour) and the
// coverage.
fn compositeSDFResult(in: VertexOut, color: vec4f, coverage: f32) -> vec4f {
    return color * (vec4f(in.tint.rgb, 1.0) * coverage);
}

// `sdfGlassDisplacementFragmentComposite`.
@fragment
fn compositeSDFGlassDisplacementFragment(in: VertexOut) -> @location(0) vec4f {
    let t = (in.position.xy - in.pixelMap.xy) * in.pixelMap.zw;
    let pixel = compositeSDFPixel(in, t);
    let coverage = compositeSDFCoverage(in, t);
    let u = compositeGlassDisplacement;
    let color = sdfGlassDisplacementColor(effectTexel(u.field, sourceTexture, sourceSampler, pixel), u);
    return compositeSDFResult(in, color, coverage);
}

// `sdfKeyFillHighlightFragmentComposite`.
@fragment
fn compositeSDFKeyFillHighlightFragment(in: VertexOut) -> @location(0) vec4f {
    let t = (in.position.xy - in.pixelMap.xy) * in.pixelMap.zw;
    let pixel = compositeSDFPixel(in, t);
    let coverage = compositeSDFCoverage(in, t);
    let u = compositeKeyFillHighlight;
    let color = sdfKeyFillHighlightColor(effectTexel(u.field, sourceTexture, sourceSampler, pixel), u);
    return compositeSDFResult(in, color, coverage);
}

// `sdfDiffuseKeyFillHighlightFragmentComposite`.
@fragment
fn compositeSDFDiffuseKeyFillHighlightFragment(in: VertexOut) -> @location(0) vec4f {
    let t = (in.position.xy - in.pixelMap.xy) * in.pixelMap.zw;
    let pixel = compositeSDFPixel(in, t);
    let coverage = compositeSDFCoverage(in, t);
    let u = compositeDiffuseKeyFillHighlight;
    let color = sdfDiffuseKeyFillHighlightColor(effectTexel(u.field, sourceTexture, sourceSampler, pixel), u);
    return compositeSDFResult(in, color, coverage);
}

// `sdfVisualizationFragmentComposite`.
@fragment
fn compositeSDFVisualizationFragment(in: VertexOut) -> @location(0) vec4f {
    let t = (in.position.xy - in.pixelMap.xy) * in.pixelMap.zw;
    let pixel = compositeSDFPixel(in, t);
    let coverage = compositeSDFCoverage(in, t);
    let u = compositeVisualization;
    let color = sdfVisualizationColor(effectTexel(u.field, sourceTexture, sourceSampler, pixel), u);
    return compositeSDFResult(in, color, coverage);
}
