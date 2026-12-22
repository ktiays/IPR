//
//  Created by ktiays on 2026/10/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include <metal_stdlib>

#include "ShaderTypes.h"

namespace ipr {
namespace shader {

constant constexpr uint kColorOperationModulate = 0;
constant constexpr uint kColorOperationMatrix3x3 = 1;
constant constexpr uint kColorOperationMatrix3x3Bias = 2;
constant constexpr uint kColorOperationMatrix3x3BiasAlphaScale = 3;
constant constexpr uint kColorOperationMatrix4x4Bias = 4;
constant constexpr uint kColorOperationMatrix4x4BiasPremultiplied = 5;

template <typename T>
static inline T colorOperationAlphaFloor() {
    return sizeof(T) == 2 ? T(1e-4f) : T(1e-6f);
}

template <typename T>
static inline metal::vec<T, 3> multiplyColorMatrix3x3(
    metal::vec<T, 3> rgb,
    metal::vec<T, 4> c0,
    metal::vec<T, 4> c1,
    metal::vec<T, 4> c2
) {
    return c0.rgb * rgb.r + c1.rgb * rgb.g + c2.rgb * rgb.b;
}

template <typename T>
static inline metal::vec<T, 4> multiplyColorMatrix4x4(
    metal::vec<T, 4> rgba,
    metal::vec<T, 4> c0,
    metal::vec<T, 4> c1,
    metal::vec<T, 4> c2,
    metal::vec<T, 4> c3,
    metal::vec<T, 4> bias
) {
    return c0 * rgba.r + c1 * rgba.g + c2 * rgba.b + c3 * rgba.a + bias;
}

// Applies a color matrix operation (3x3, 3x3+bias, straight 4x4+bias, or premultiplied 4x4+bias)
// to premultiplied input `color` in precision `T`.
template <typename T>
static inline metal::vec<T, 4> colorOperation(metal::vec<T, 4> color, constant Float4 *columns, uint operation) {
    using T3 = metal::vec<T, 3>;
    using T4 = metal::vec<T, 4>;
    const T4 c0 = T4(columns[0]);
    const T4 c1 = T4(columns[1]);
    const T4 c2 = T4(columns[2]);
    const T4 c3 = T4(columns[3]);
    const T4 c4 = T4(columns[4]);
    switch (operation) {
        case kColorOperationMatrix3x3:
            return T4(multiplyColorMatrix3x3(color.rgb, c0, c1, c2), color.a);
        case kColorOperationMatrix3x3Bias:
        case kColorOperationMatrix3x3BiasAlphaScale:
            return T4(multiplyColorMatrix3x3(color.rgb, c0, c1, c2) + c4.rgb * color.a, color.a);
        case kColorOperationMatrix4x4Bias: {
            const T3 straight = color.rgb / metal::max(color.a, colorOperationAlphaFloor<T>());
            const T4 mapped = multiplyColorMatrix4x4(T4(straight, color.a), c0, c1, c2, c3, c4);
            const T alpha = metal::saturate(mapped.a);
            return T4(mapped.rgb * alpha, alpha);
        }
        case kColorOperationMatrix4x4BiasPremultiplied: {
            const T4 mapped = multiplyColorMatrix4x4(color, c0, c1, c2, c3, c4);
            return T4(mapped.rgb, metal::saturate(mapped.a));
        }
        default:
            return color;
    }
}

} // namespace shader
} // namespace ipr
