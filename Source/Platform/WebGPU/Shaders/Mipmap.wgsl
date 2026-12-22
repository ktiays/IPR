//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

@group(0) @binding(0) var source: texture_2d<f32>;

// One triangle covering the target level.
@vertex
fn vertexMain(@builtin(vertex_index) index: u32) -> @builtin(position) vec4f {
    let corner = vec2f(f32((index << 1u) & 2u), f32(index & 2u));
    return vec4f(corner * 2.0 - 1.0, 0.0, 1.0);
}

// The mean of the 2 x 2 block of the level above, clamped at its last row and column.
@fragment
fn fragmentMain(@builtin(position) position: vec4f) -> @location(0) vec4f {
    let last = vec2i(textureDimensions(source)) - 1;
    let base = vec2i(position.xy) * 2;
    let sum = textureLoad(source, min(base, last), 0) +
        textureLoad(source, min(base + vec2i(1, 0), last), 0) +
        textureLoad(source, min(base + vec2i(0, 1), last), 0) +
        textureLoad(source, min(base + vec2i(1, 1), last), 0);
    return sum * 0.25;
}
