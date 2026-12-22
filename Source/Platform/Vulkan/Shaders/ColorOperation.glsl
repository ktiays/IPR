//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

// Color matrix operations. Requires `Common.glsl` and `AnalyticImage.glsl`.

const uint kColorOperationModulate = 0u;
const uint kColorOperationMatrix3x3 = 1u;
const uint kColorOperationMatrix3x3Bias = 2u;
const uint kColorOperationMatrix3x3BiasAlphaScale = 3u;
const uint kColorOperationMatrix4x4Bias = 4u;
const uint kColorOperationMatrix4x4BiasPremultiplied = 5u;
const float kColorOperationMinimumAlpha = 1e-4;

vec3 multiplyColorMatrix3x3(vec3 inputRGB, vec4 c0, vec4 c1, vec4 c2) {
    return c0.rgb * inputRGB.r + c1.rgb * inputRGB.g + c2.rgb * inputRGB.b;
}

vec4 multiplyColorMatrix4x4(vec4 inputColor, vec4 c0, vec4 c1, vec4 c2, vec4 c3, vec4 c4) {
    return c0 * inputColor.r + c1 * inputColor.g + c2 * inputColor.b + c3 * inputColor.a + c4;
}

vec4 colorOperation(vec4 color, vec4 columns[5], uint operation) {
    vec4 c0 = columns[0];
    vec4 c1 = columns[1];
    vec4 c2 = columns[2];
    vec4 c3 = columns[3];
    vec4 c4 = columns[4];
    switch (operation) {
        case kColorOperationMatrix3x3: {
            return vec4(multiplyColorMatrix3x3(color.rgb, c0, c1, c2), color.a);
        }
        case kColorOperationMatrix3x3Bias:
        case kColorOperationMatrix3x3BiasAlphaScale: {
            vec3 rgb = multiplyColorMatrix3x3(color.rgb, c0, c1, c2) + c4.rgb * color.a;
            return vec4(rgb, color.a);
        }
        case kColorOperationMatrix4x4Bias: {
            vec3 straight = color.rgb / max(color.a, kColorOperationMinimumAlpha);
            vec4 mapped = multiplyColorMatrix4x4(vec4(straight, color.a), c0, c1, c2, c3, c4);
            float alpha = saturate(mapped.a);
            return vec4(mapped.rgb * alpha, alpha);
        }
        case kColorOperationMatrix4x4BiasPremultiplied: {
            vec4 mapped = multiplyColorMatrix4x4(color, c0, c1, c2, c3, c4);
            return vec4(mapped.rgb, saturate(mapped.a));
        }
        default: {
            return color;
        }
    }
}
