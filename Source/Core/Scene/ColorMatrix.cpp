//
//  Created by ktiays on 2026/10/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Scene/ColorMatrix.h"
#include <array>
#include <bit>

namespace ipr {

ColorMatrix concat(const ColorMatrix &incoming, const ColorMatrix &existing) {
    static_assert(sizeof(ColorMatrix) == 20 * sizeof(float));
    const auto a = std::bit_cast<std::array<float, 20>>(incoming);
    const auto b = std::bit_cast<std::array<float, 20>>(existing);
    std::array<float, 20> out{};
    for (size_t row = 0; row < 4; ++row) {
        const float *ai = &a[5 * row];
        for (size_t column = 0; column < 4; ++column) {
            float sum = 0.0f;
            for (size_t k = 0; k < 4; ++k) {
                sum += ai[k] * b[5 * k + column];
            }
            out[5 * row + column] = sum;
        }
        float bias = ai[4];
        for (size_t k = 0; k < 4; ++k) {
            bias += ai[k] * b[5 * k + 4];
        }
        out[5 * row + 4] = bias;
    }
    return std::bit_cast<ColorMatrix>(out);
}

ColorMatrix ColorMatrix::saturation(float amount) {
    if (amount == 1.0f) {
        return ColorMatrix{};
    }
    constexpr float kRec709Red = 0.2126f;
    constexpr float kRec709Green = 0.7152f;
    constexpr float kRec709Blue = 0.0722f;
    const float s = std::fmax(amount, 0.0f);
    const float invS = 1.0f - s;
    const float r = kRec709Red * invS;
    const float g = kRec709Green * invS;
    const float b = kRec709Blue * invS;
    ColorMatrix matrix{};
    matrix.m11 = r + s;
    matrix.m12 = g;
    matrix.m13 = b;
    matrix.m21 = r;
    matrix.m22 = g + s;
    matrix.m23 = b;
    matrix.m31 = r;
    matrix.m32 = g;
    matrix.m33 = b + s;
    matrix.m44 = 1.0f;
    return matrix;
}

ColorMatrix ColorMatrix::contrast(float amount) {
    if (amount == 1.0f) {
        return ColorMatrix{};
    }
    const float bias = 0.5f * (1.0f - amount);
    ColorMatrix matrix{};
    matrix.m11 = amount;
    matrix.m22 = amount;
    matrix.m33 = amount;
    matrix.m15 = bias;
    matrix.m25 = bias;
    matrix.m35 = bias;
    return matrix;
}

} // namespace ipr
