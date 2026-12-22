//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include <stdbool.h>
#import "IPRAPIAttributes.h"

/// A 4 x 5 row-major color matrix.
///
/// Row `i` produces output channel `i` (red, green, blue, alpha) from the straight (unpremultiplied)
/// input channels and a constant one: `out_i = m_i1 * r + m_i2 * g + m_i3 * b + m_i4 * a + m_i5`.
typedef struct IPR_SWIFT_NAME(ColorMatrix) IPRColorMatrix {
    float m11, m12, m13, m14, m15;
    float m21, m22, m23, m24, m25;
    float m31, m32, m33, m34, m35;
    float m41, m42, m43, m44, m45;
} IPRColorMatrix;

#ifdef __cplusplus
extern "C" {
#endif

/// The matrix that leaves every color unchanged.
extern const IPRColorMatrix IPRColorMatrixIdentity IPR_SWIFT_NAME(ColorMatrix.identity);

/// A saturation matrix (`0` = Rec. 709 grayscale, `1` = identity).
IPRColorMatrix IPRColorMatrixSaturation(float amount) IPR_SWIFT_NAME(ColorMatrix.saturation(_:));

/// A contrast matrix (`1` = identity): `amount` × each straight color
/// channel plus `0.5 − 0.5 × amount`.
IPRColorMatrix IPRColorMatrixContrast(float amount) IPR_SWIFT_NAME(ColorMatrix.contrast(_:));

#ifdef __cplusplus
}
#endif

static inline bool IPRColorMatrixEqualToMatrix(IPRColorMatrix a, IPRColorMatrix b) IPR_SWIFT_NAME(ColorMatrix.isEqual(self:to:)) {
    return a.m11 == b.m11 && a.m12 == b.m12 && a.m13 == b.m13 && a.m14 == b.m14 && a.m15 == b.m15 &&
        a.m21 == b.m21 && a.m22 == b.m22 && a.m23 == b.m23 && a.m24 == b.m24 && a.m25 == b.m25 &&
        a.m31 == b.m31 && a.m32 == b.m32 && a.m33 == b.m33 && a.m34 == b.m34 && a.m35 == b.m35 &&
        a.m41 == b.m41 && a.m42 == b.m42 && a.m43 == b.m43 && a.m44 == b.m44 && a.m45 == b.m45;
}
