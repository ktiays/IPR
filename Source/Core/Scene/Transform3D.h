//
//  Created by ktiays on 2026/11/24.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include <array>
#include <cmath>

#if defined(__APPLE__)
#include <simd/simd.h>
#endif

#if defined(__has_attribute)
#if __has_attribute(swift_name)
#define IPR_TRANSFORM3D_SWIFT_NAME(_name) __attribute__((swift_name(#_name)))
#endif
#endif
#ifndef IPR_TRANSFORM3D_SWIFT_NAME
#define IPR_TRANSFORM3D_SWIFT_NAME(_name)
#endif

namespace ipr {

/// A 2D affine transform: a point `(x, y)` maps to `(a * x + c * y + tx, b * x + d * y + ty)`.
struct AffineTransform {
    double a = 1;
    double b = 0;
    double c = 0;
    double d = 1;
    double tx = 0;
    double ty = 0;

    bool operator==(const AffineTransform &) const = default;
};

/// A homogeneous 3D transform in row-major order, applied to row vectors `[x, y, z, 1]`.
struct Transform3D {
    double m11 = 1;
    double m12 = 0;
    double m13 = 0;
    double m14 = 0;
    double m21 = 0;
    double m22 = 1;
    double m23 = 0;
    double m24 = 0;
    double m31 = 0;
    double m32 = 0;
    double m33 = 1;
    double m34 = 0;
    double m41 = 0;
    double m42 = 0;
    double m43 = 0;
    double m44 = 1;

    constexpr Transform3D() = default;

    constexpr Transform3D(
        double m11,
        double m12,
        double m13,
        double m14,
        double m21,
        double m22,
        double m23,
        double m24,
        double m31,
        double m32,
        double m33,
        double m34,
        double m41,
        double m42,
        double m43,
        double m44
    ) IPR_TRANSFORM3D_SWIFT_NAME(init(m11:m12:m13:m14:m21:m22:m23:m24:m31:m32:m33:m34:m41:m42:m43:m44:)) :
        m11(m11), m12(m12), m13(m13), m14(m14),
        m21(m21), m22(m22), m23(m23), m24(m24),
        m31(m31), m32(m32), m33(m33), m34(m34),
        m41(m41), m42(m42), m43(m43), m44(m44) {}

    #if defined(__APPLE__)
    /// Constructs a transform from a column-major `simd_float4x4` matrix.
    explicit Transform3D(simd_float4x4 matrix) IPR_TRANSFORM3D_SWIFT_NAME(init(_:)) :
        m11(matrix.columns[0].x), m12(matrix.columns[0].y), m13(matrix.columns[0].z), m14(matrix.columns[0].w),
        m21(matrix.columns[1].x), m22(matrix.columns[1].y), m23(matrix.columns[1].z), m24(matrix.columns[1].w),
        m31(matrix.columns[2].x), m32(matrix.columns[2].y), m33(matrix.columns[2].z), m34(matrix.columns[2].w),
        m41(matrix.columns[3].x), m42(matrix.columns[3].y), m43(matrix.columns[3].z), m44(matrix.columns[3].w) {}

    /// Constructs a transform from a column-major `simd_double4x4` matrix.
    explicit Transform3D(simd_double4x4 matrix) IPR_TRANSFORM3D_SWIFT_NAME(init(_:)) :
        m11(matrix.columns[0].x), m12(matrix.columns[0].y), m13(matrix.columns[0].z), m14(matrix.columns[0].w),
        m21(matrix.columns[1].x), m22(matrix.columns[1].y), m23(matrix.columns[1].z), m24(matrix.columns[1].w),
        m31(matrix.columns[2].x), m32(matrix.columns[2].y), m33(matrix.columns[2].z), m34(matrix.columns[2].w),
        m41(matrix.columns[3].x), m42(matrix.columns[3].y), m43(matrix.columns[3].z), m44(matrix.columns[3].w) {}

    simd_float4x4 float4x4() const {
        return simd_matrix(
            simd_make_float4(static_cast<float>(m11), static_cast<float>(m12), static_cast<float>(m13), static_cast<float>(m14)),
            simd_make_float4(static_cast<float>(m21), static_cast<float>(m22), static_cast<float>(m23), static_cast<float>(m24)),
            simd_make_float4(static_cast<float>(m31), static_cast<float>(m32), static_cast<float>(m33), static_cast<float>(m34)),
            simd_make_float4(static_cast<float>(m41), static_cast<float>(m42), static_cast<float>(m43), static_cast<float>(m44))
        );
    }

    simd_double4x4 double4x4() const {
        return simd_matrix(
            simd_make_double4(m11, m12, m13, m14),
            simd_make_double4(m21, m22, m23, m24),
            simd_make_double4(m31, m32, m33, m34),
            simd_make_double4(m41, m42, m43, m44)
        );
    }
    #endif

    bool operator==(const Transform3D &) const = default;

    static const Transform3D identity;

    /// All 16 components in row-major order (`m11` through `m44`).
    constexpr std::array<double, 16> values() const {
        return {m11, m12, m13, m14, m21, m22, m23, m24, m31, m32, m33, m34, m41, m42, m43, m44};
    }

    static constexpr Transform3D fromValues(const std::array<double, 16> &entries) {
        return Transform3D(
            entries[0], entries[1], entries[2], entries[3],
            entries[4], entries[5], entries[6], entries[7],
            entries[8], entries[9], entries[10], entries[11],
            entries[12], entries[13], entries[14], entries[15]
        );
    }

    bool isIdentity() const {
        return *this == Transform3D{};
    }

    bool isFinite() const;

    /// Whether the transform can be represented exactly by a 2D `AffineTransform`.
    bool isAffine() const {
        return m13 == 0 && m14 == 0 && m23 == 0 && m24 == 0 && m31 == 0 && m32 == 0 &&
            m33 == 1 && m34 == 0 && m43 == 0 && m44 == 1;
    }

    /// The 2D affine components `(m11, m12, m21, m22, m41, m42)`.
    AffineTransform affineTransform() const {
        return {m11, m12, m21, m22, m41, m42};
    }

    /// Lifts a 2D `AffineTransform` into a 3D transform in the z = 0 plane.
    static constexpr Transform3D affine(const AffineTransform &transform) {
        return Transform3D(
            transform.a, transform.b, 0, 0,
            transform.c, transform.d, 0, 0,
            0, 0, 1, 0,
            transform.tx, transform.ty, 0, 1
        );
    }

    /// Translation by `(tx, ty, tz)`.
    static Transform3D translation(double tx, double ty, double tz = 0);

    /// Scale by `(sx, sy, sz)`.
    static Transform3D scale(double sx, double sy, double sz = 1);

    /// Rotation by `angle` radians about `(x, y, z)`.
    /// A zero-length axis returns the identity transform.
    static Transform3D rotation(double angle, double x, double y, double z);

    /// Pre-multiplies `translation(tx, ty, tz)` before `*this`.
    Transform3D translated(double tx, double ty, double tz = 0) const;

    /// Pre-multiplies `scale(sx, sy, sz)` before `*this`.
    Transform3D scaled(double sx, double sy, double sz = 1) const;

    /// Pre-multiplies `rotation(angle, x, y, z)` before `*this`.
    Transform3D rotated(double angle, double x, double y, double z) const;

    /// Row-vector product `*this * other`.
    Transform3D concatenated(const Transform3D &other) const;

    /// Matrix inverse, or `*this` unchanged when singular.
    Transform3D inverted() const;
};

Transform3D concat(const Transform3D &first, const Transform3D &second);

} // namespace ipr

#undef IPR_TRANSFORM3D_SWIFT_NAME
