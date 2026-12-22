//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#include <cmath>
#include <cstdint>

namespace ipr {

enum class ColorMatrixMode : uint8_t {
    Unpremultiplied,
    Premultiplied,
};

struct ColorMatrix {
    float m11 = 1, m12 = 0, m13 = 0, m14 = 0, m15 = 0;
    float m21 = 0, m22 = 1, m23 = 0, m24 = 0, m25 = 0;
    float m31 = 0, m32 = 0, m33 = 1, m34 = 0, m35 = 0;
    float m41 = 0, m42 = 0, m43 = 0, m44 = 1, m45 = 0;
    bool operator==(const ColorMatrix &) const = default;
    bool isIdentity() const { return *this == ColorMatrix{}; }
    bool isFinite() const {
        const float entries[] = {m11, m12, m13, m14, m15, m21, m22, m23, m24, m25,
            m31, m32, m33, m34, m35, m41, m42, m43, m44, m45};
        for (float entry : entries) {
            if (!std::isfinite(entry)) {
                return false;
            }
        }
        return true;
    }
    bool isDiagonal() const {
        return m12 == 0 && m13 == 0 && m14 == 0 && m15 == 0 && m21 == 0 && m23 == 0 && m24 == 0 && m25 == 0 &&
               m31 == 0 && m32 == 0 && m34 == 0 && m35 == 0 && m41 == 0 && m42 == 0 && m43 == 0 && m45 == 0;
    }
    bool isAlphaScale() const {
        return m14 == 0 && m24 == 0 && m34 == 0 && m41 == 0 && m42 == 0 && m43 == 0 && m45 == 0;
    }
    bool isAlphaIdentity() const {
        return isAlphaScale() && m44 == 1;
    }
    bool isOpaqueIdentity() const {
        return m14 == 0 && m24 == 0 && m34 == 0 && m41 == 0 && m42 == 0 && m43 == 0 && m44 + m45 == 1;
    }

    static ColorMatrix saturation(float amount);

    /// Applies contrast to straight color. One is the identity. Alpha is preserved.
    static ColorMatrix contrast(float amount);
};

ColorMatrix concat(const ColorMatrix &incoming, const ColorMatrix &existing);

} // namespace ipr
