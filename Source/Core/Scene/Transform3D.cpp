//
//  Created by ktiays on 2026/11/24.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Scene/Transform3D.h"

#include <bit>
#include <cstdint>

#if !defined(__APPLE__) && (defined(__aarch64__) || defined(_M_ARM64))
#include <arm_neon.h>
#define IPR_TRANSFORM3D_NEON 1
#elif !defined(__APPLE__) && defined(__wasm_simd128__)
#include <wasm_simd128.h>
#define IPR_TRANSFORM3D_WASM_SIMD 1
#elif !defined(__APPLE__) && (defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2))
#include <emmintrin.h>
#define IPR_TRANSFORM3D_SSE2 1
#endif

namespace ipr {

namespace {

Transform3D invertCofactors(const Transform3D &m) {
    const double s0 = m.m11 * m.m22 - m.m21 * m.m12;
    const double s1 = m.m11 * m.m23 - m.m21 * m.m13;
    const double s2 = m.m11 * m.m24 - m.m21 * m.m14;
    const double s3 = m.m12 * m.m23 - m.m22 * m.m13;
    const double s4 = m.m12 * m.m24 - m.m22 * m.m14;
    const double s5 = m.m13 * m.m24 - m.m23 * m.m14;

    const double c5 = m.m33 * m.m44 - m.m43 * m.m34;
    const double c4 = m.m32 * m.m44 - m.m42 * m.m34;
    const double c3 = m.m32 * m.m43 - m.m42 * m.m33;
    const double c2 = m.m31 * m.m44 - m.m41 * m.m34;
    const double c1 = m.m31 * m.m43 - m.m41 * m.m33;
    const double c0 = m.m31 * m.m42 - m.m41 * m.m32;

    const double determinant = s0 * c5 - s1 * c4 + s2 * c3 + s3 * c2 - s4 * c1 + s5 * c0;
    if (determinant == 0 || !std::isfinite(determinant)) {
        return m;
    }
    const double inverseDeterminant = 1.0 / determinant;
    if (!std::isfinite(inverseDeterminant)) {
        return m;
    }

    const Transform3D result(
        (m.m22 * c5 - m.m23 * c4 + m.m24 * c3) * inverseDeterminant,
        (-m.m12 * c5 + m.m13 * c4 - m.m14 * c3) * inverseDeterminant,
        (m.m42 * s5 - m.m43 * s4 + m.m44 * s3) * inverseDeterminant,
        (-m.m32 * s5 + m.m33 * s4 - m.m34 * s3) * inverseDeterminant,
        (-m.m21 * c5 + m.m23 * c2 - m.m24 * c1) * inverseDeterminant,
        (m.m11 * c5 - m.m13 * c2 + m.m14 * c1) * inverseDeterminant,
        (-m.m41 * s5 + m.m43 * s2 - m.m44 * s1) * inverseDeterminant,
        (m.m31 * s5 - m.m33 * s2 + m.m34 * s1) * inverseDeterminant,
        (m.m21 * c4 - m.m22 * c2 + m.m24 * c0) * inverseDeterminant,
        (-m.m11 * c4 + m.m12 * c2 - m.m14 * c0) * inverseDeterminant,
        (m.m41 * s4 - m.m42 * s2 + m.m44 * s0) * inverseDeterminant,
        (-m.m31 * s4 + m.m32 * s2 - m.m34 * s0) * inverseDeterminant,
        (-m.m21 * c3 + m.m22 * c1 - m.m23 * c0) * inverseDeterminant,
        (m.m11 * c3 - m.m12 * c1 + m.m13 * c0) * inverseDeterminant,
        (-m.m41 * s3 + m.m42 * s1 - m.m43 * s0) * inverseDeterminant,
        (m.m31 * s3 - m.m32 * s1 + m.m33 * s0) * inverseDeterminant
    );
    if (!result.isFinite()) {
        return m;
    }
    return result;
}

} // namespace

const Transform3D Transform3D::identity{};

bool Transform3D::isFinite() const {
    #if defined(__APPLE__)
    constexpr uint64_t kExponentMask = 0x7ff0000000000000ULL;
    const simd_ulong4 mask = simd_make_ulong4(kExponentMask, kExponentMask, kExponentMask, kExponentMask);
    const simd_double4x4 m = double4x4();
    const auto c0 = std::bit_cast<simd_ulong4>(m.columns[0]);
    const auto c1 = std::bit_cast<simd_ulong4>(m.columns[1]);
    const auto c2 = std::bit_cast<simd_ulong4>(m.columns[2]);
    const auto c3 = std::bit_cast<simd_ulong4>(m.columns[3]);
    return simd_all((c0 & mask) != mask) && simd_all((c1 & mask) != mask) &&
        simd_all((c2 & mask) != mask) && simd_all((c3 & mask) != mask);
    #else
    for (double entry : values()) {
        if (!std::isfinite(entry)) {
            return false;
        }
    }
    return true;
    #endif
}

Transform3D Transform3D::translation(double tx, double ty, double tz) {
    Transform3D result;
    result.m41 = tx;
    result.m42 = ty;
    result.m43 = tz;
    return result;
}

Transform3D Transform3D::scale(double sx, double sy, double sz) {
    Transform3D result;
    result.m11 = sx;
    result.m22 = sy;
    result.m33 = sz;
    return result;
}

Transform3D Transform3D::rotation(double angle, double x, double y, double z) {
    const double lengthSquared = x * x + y * y + z * z;
    if (!(lengthSquared > 0) || !std::isfinite(lengthSquared)) {
        return {};
    }
    const double inverseLength = 1.0 / std::sqrt(lengthSquared);
    const double nx = x * inverseLength;
    const double ny = y * inverseLength;
    const double nz = z * inverseLength;
    const double cosine = std::cos(angle);
    const double sine = std::sin(angle);
    const double oneMinusCosine = 1.0 - cosine;

    return Transform3D(
        cosine + nx * nx * oneMinusCosine,
        nx * ny * oneMinusCosine + nz * sine,
        nx * nz * oneMinusCosine - ny * sine,
        0,
        ny * nx * oneMinusCosine - nz * sine,
        cosine + ny * ny * oneMinusCosine,
        ny * nz * oneMinusCosine + nx * sine,
        0,
        nz * nx * oneMinusCosine + ny * sine,
        nz * ny * oneMinusCosine - nx * sine,
        cosine + nz * nz * oneMinusCosine,
        0,
        0,
        0,
        0,
        1
    );
}

Transform3D Transform3D::translated(double tx, double ty, double tz) const {
    #if defined(__APPLE__)
    simd_double4x4 m = double4x4();
    m.columns[3] += tx * m.columns[0] + ty * m.columns[1] + tz * m.columns[2];
    return Transform3D(m);
    #elif defined(IPR_TRANSFORM3D_NEON)
    const double *src = &m11;
    float64x2_t r3Lo = vld1q_f64(src + 12);
    float64x2_t r3Hi = vld1q_f64(src + 14);
    r3Lo = vfmaq_n_f64(r3Lo, vld1q_f64(src + 0), tx);
    r3Hi = vfmaq_n_f64(r3Hi, vld1q_f64(src + 2), tx);
    r3Lo = vfmaq_n_f64(r3Lo, vld1q_f64(src + 4), ty);
    r3Hi = vfmaq_n_f64(r3Hi, vld1q_f64(src + 6), ty);
    r3Lo = vfmaq_n_f64(r3Lo, vld1q_f64(src + 8), tz);
    r3Hi = vfmaq_n_f64(r3Hi, vld1q_f64(src + 10), tz);
    Transform3D result = *this;
    vst1q_f64(&result.m41, r3Lo);
    vst1q_f64(&result.m43, r3Hi);
    return result;
    #elif defined(IPR_TRANSFORM3D_WASM_SIMD)
    const double *src = &m11;
    const v128_t vx = wasm_f64x2_splat(tx);
    const v128_t vy = wasm_f64x2_splat(ty);
    const v128_t vz = wasm_f64x2_splat(tz);
    v128_t r3Lo = wasm_v128_load(src + 12);
    v128_t r3Hi = wasm_v128_load(src + 14);
    r3Lo = wasm_f64x2_add(r3Lo, wasm_f64x2_mul(wasm_v128_load(src + 0), vx));
    r3Hi = wasm_f64x2_add(r3Hi, wasm_f64x2_mul(wasm_v128_load(src + 2), vx));
    r3Lo = wasm_f64x2_add(r3Lo, wasm_f64x2_mul(wasm_v128_load(src + 4), vy));
    r3Hi = wasm_f64x2_add(r3Hi, wasm_f64x2_mul(wasm_v128_load(src + 6), vy));
    r3Lo = wasm_f64x2_add(r3Lo, wasm_f64x2_mul(wasm_v128_load(src + 8), vz));
    r3Hi = wasm_f64x2_add(r3Hi, wasm_f64x2_mul(wasm_v128_load(src + 10), vz));
    Transform3D result = *this;
    wasm_v128_store(&result.m41, r3Lo);
    wasm_v128_store(&result.m43, r3Hi);
    return result;
    #elif defined(IPR_TRANSFORM3D_SSE2)
    const double *src = &m11;
    const __m128d vx = _mm_set1_pd(tx);
    const __m128d vy = _mm_set1_pd(ty);
    const __m128d vz = _mm_set1_pd(tz);
    __m128d r3Lo = _mm_loadu_pd(src + 12);
    __m128d r3Hi = _mm_loadu_pd(src + 14);
    r3Lo = _mm_add_pd(r3Lo, _mm_mul_pd(_mm_loadu_pd(src + 0), vx));
    r3Hi = _mm_add_pd(r3Hi, _mm_mul_pd(_mm_loadu_pd(src + 2), vx));
    r3Lo = _mm_add_pd(r3Lo, _mm_mul_pd(_mm_loadu_pd(src + 4), vy));
    r3Hi = _mm_add_pd(r3Hi, _mm_mul_pd(_mm_loadu_pd(src + 6), vy));
    r3Lo = _mm_add_pd(r3Lo, _mm_mul_pd(_mm_loadu_pd(src + 8), vz));
    r3Hi = _mm_add_pd(r3Hi, _mm_mul_pd(_mm_loadu_pd(src + 10), vz));
    Transform3D result = *this;
    _mm_storeu_pd(&result.m41, r3Lo);
    _mm_storeu_pd(&result.m43, r3Hi);
    return result;
    #else
    Transform3D result = *this;
    result.m41 += tx * m11 + ty * m21 + tz * m31;
    result.m42 += tx * m12 + ty * m22 + tz * m32;
    result.m43 += tx * m13 + ty * m23 + tz * m33;
    result.m44 += tx * m14 + ty * m24 + tz * m34;
    return result;
    #endif
}

Transform3D Transform3D::scaled(double sx, double sy, double sz) const {
    #if defined(__APPLE__)
    simd_double4x4 m = double4x4();
    m.columns[0] *= sx;
    m.columns[1] *= sy;
    m.columns[2] *= sz;
    return Transform3D(m);
    #elif defined(IPR_TRANSFORM3D_NEON)
    const double *src = &m11;
    Transform3D result;
    vst1q_f64(&result.m11, vmulq_n_f64(vld1q_f64(src + 0), sx));
    vst1q_f64(&result.m13, vmulq_n_f64(vld1q_f64(src + 2), sx));
    vst1q_f64(&result.m21, vmulq_n_f64(vld1q_f64(src + 4), sy));
    vst1q_f64(&result.m23, vmulq_n_f64(vld1q_f64(src + 6), sy));
    vst1q_f64(&result.m31, vmulq_n_f64(vld1q_f64(src + 8), sz));
    vst1q_f64(&result.m33, vmulq_n_f64(vld1q_f64(src + 10), sz));
    vst1q_f64(&result.m41, vld1q_f64(src + 12));
    vst1q_f64(&result.m43, vld1q_f64(src + 14));
    return result;
    #elif defined(IPR_TRANSFORM3D_WASM_SIMD)
    const double *src = &m11;
    const v128_t vx = wasm_f64x2_splat(sx);
    const v128_t vy = wasm_f64x2_splat(sy);
    const v128_t vz = wasm_f64x2_splat(sz);
    Transform3D result;
    wasm_v128_store(&result.m11, wasm_f64x2_mul(wasm_v128_load(src + 0), vx));
    wasm_v128_store(&result.m13, wasm_f64x2_mul(wasm_v128_load(src + 2), vx));
    wasm_v128_store(&result.m21, wasm_f64x2_mul(wasm_v128_load(src + 4), vy));
    wasm_v128_store(&result.m23, wasm_f64x2_mul(wasm_v128_load(src + 6), vy));
    wasm_v128_store(&result.m31, wasm_f64x2_mul(wasm_v128_load(src + 8), vz));
    wasm_v128_store(&result.m33, wasm_f64x2_mul(wasm_v128_load(src + 10), vz));
    wasm_v128_store(&result.m41, wasm_v128_load(src + 12));
    wasm_v128_store(&result.m43, wasm_v128_load(src + 14));
    return result;
    #elif defined(IPR_TRANSFORM3D_SSE2)
    const double *src = &m11;
    const __m128d vx = _mm_set1_pd(sx);
    const __m128d vy = _mm_set1_pd(sy);
    const __m128d vz = _mm_set1_pd(sz);
    Transform3D result;
    _mm_storeu_pd(&result.m11, _mm_mul_pd(_mm_loadu_pd(src + 0), vx));
    _mm_storeu_pd(&result.m13, _mm_mul_pd(_mm_loadu_pd(src + 2), vx));
    _mm_storeu_pd(&result.m21, _mm_mul_pd(_mm_loadu_pd(src + 4), vy));
    _mm_storeu_pd(&result.m23, _mm_mul_pd(_mm_loadu_pd(src + 6), vy));
    _mm_storeu_pd(&result.m31, _mm_mul_pd(_mm_loadu_pd(src + 8), vz));
    _mm_storeu_pd(&result.m33, _mm_mul_pd(_mm_loadu_pd(src + 10), vz));
    _mm_storeu_pd(&result.m41, _mm_loadu_pd(src + 12));
    _mm_storeu_pd(&result.m43, _mm_loadu_pd(src + 14));
    return result;
    #else
    return Transform3D(
        m11 * sx, m12 * sx, m13 * sx, m14 * sx,
        m21 * sy, m22 * sy, m23 * sy, m24 * sy,
        m31 * sz, m32 * sz, m33 * sz, m34 * sz,
        m41, m42, m43, m44
    );
    #endif
}

Transform3D Transform3D::rotated(double angle, double x, double y, double z) const {
    const double lengthSquared = x * x + y * y + z * z;
    if (!(lengthSquared > 0) || !std::isfinite(lengthSquared)) {
        return *this;
    }
    return rotation(angle, x, y, z).concatenated(*this);
}

Transform3D Transform3D::concatenated(const Transform3D &other) const {
    return concat(*this, other);
}

Transform3D Transform3D::inverted() const {
    #if defined(__APPLE__)
    const simd_double4x4 m = double4x4();
    const double determinant = simd_determinant(m);
    if (determinant == 0 || !std::isfinite(determinant) || !std::isfinite(1.0 / determinant)) {
        return *this;
    }
    const Transform3D result(simd_inverse(m));
    if (!result.isFinite()) {
        return *this;
    }
    return result;
    #else
    return invertCofactors(*this);
    #endif
}

Transform3D concat(const Transform3D &first, const Transform3D &second) {
    #if defined(__APPLE__)
    return Transform3D(simd_mul(second.double4x4(), first.double4x4()));
    #elif defined(IPR_TRANSFORM3D_NEON)
    const double *a = &first.m11;
    const double *b = &second.m11;
    const float64x2_t b0Lo = vld1q_f64(b + 0);
    const float64x2_t b0Hi = vld1q_f64(b + 2);
    const float64x2_t b1Lo = vld1q_f64(b + 4);
    const float64x2_t b1Hi = vld1q_f64(b + 6);
    const float64x2_t b2Lo = vld1q_f64(b + 8);
    const float64x2_t b2Hi = vld1q_f64(b + 10);
    const float64x2_t b3Lo = vld1q_f64(b + 12);
    const float64x2_t b3Hi = vld1q_f64(b + 14);
    Transform3D result;
    double *out = &result.m11;
    for (size_t row = 0; row < 4; ++row) {
        const double *ar = a + row * 4;
        float64x2_t lo = vmulq_n_f64(b0Lo, ar[0]);
        float64x2_t hi = vmulq_n_f64(b0Hi, ar[0]);
        lo = vfmaq_n_f64(lo, b1Lo, ar[1]);
        hi = vfmaq_n_f64(hi, b1Hi, ar[1]);
        lo = vfmaq_n_f64(lo, b2Lo, ar[2]);
        hi = vfmaq_n_f64(hi, b2Hi, ar[2]);
        lo = vfmaq_n_f64(lo, b3Lo, ar[3]);
        hi = vfmaq_n_f64(hi, b3Hi, ar[3]);
        vst1q_f64(out + row * 4, lo);
        vst1q_f64(out + row * 4 + 2, hi);
    }
    return result;
    #elif defined(IPR_TRANSFORM3D_WASM_SIMD)
    const double *a = &first.m11;
    const double *b = &second.m11;
    const v128_t b0Lo = wasm_v128_load(b + 0);
    const v128_t b0Hi = wasm_v128_load(b + 2);
    const v128_t b1Lo = wasm_v128_load(b + 4);
    const v128_t b1Hi = wasm_v128_load(b + 6);
    const v128_t b2Lo = wasm_v128_load(b + 8);
    const v128_t b2Hi = wasm_v128_load(b + 10);
    const v128_t b3Lo = wasm_v128_load(b + 12);
    const v128_t b3Hi = wasm_v128_load(b + 14);
    Transform3D result;
    double *out = &result.m11;
    for (size_t row = 0; row < 4; ++row) {
        const double *ar = a + row * 4;
        const v128_t a0 = wasm_f64x2_splat(ar[0]);
        const v128_t a1 = wasm_f64x2_splat(ar[1]);
        const v128_t a2 = wasm_f64x2_splat(ar[2]);
        const v128_t a3 = wasm_f64x2_splat(ar[3]);
        v128_t lo = wasm_f64x2_mul(b0Lo, a0);
        v128_t hi = wasm_f64x2_mul(b0Hi, a0);
        lo = wasm_f64x2_add(lo, wasm_f64x2_mul(b1Lo, a1));
        hi = wasm_f64x2_add(hi, wasm_f64x2_mul(b1Hi, a1));
        lo = wasm_f64x2_add(lo, wasm_f64x2_mul(b2Lo, a2));
        hi = wasm_f64x2_add(hi, wasm_f64x2_mul(b2Hi, a2));
        lo = wasm_f64x2_add(lo, wasm_f64x2_mul(b3Lo, a3));
        hi = wasm_f64x2_add(hi, wasm_f64x2_mul(b3Hi, a3));
        wasm_v128_store(out + row * 4, lo);
        wasm_v128_store(out + row * 4 + 2, hi);
    }
    return result;
    #elif defined(IPR_TRANSFORM3D_SSE2)
    const double *a = &first.m11;
    const double *b = &second.m11;
    const __m128d b0Lo = _mm_loadu_pd(b + 0);
    const __m128d b0Hi = _mm_loadu_pd(b + 2);
    const __m128d b1Lo = _mm_loadu_pd(b + 4);
    const __m128d b1Hi = _mm_loadu_pd(b + 6);
    const __m128d b2Lo = _mm_loadu_pd(b + 8);
    const __m128d b2Hi = _mm_loadu_pd(b + 10);
    const __m128d b3Lo = _mm_loadu_pd(b + 12);
    const __m128d b3Hi = _mm_loadu_pd(b + 14);
    Transform3D result;
    double *out = &result.m11;
    for (size_t row = 0; row < 4; ++row) {
        const double *ar = a + row * 4;
        const __m128d a0 = _mm_set1_pd(ar[0]);
        const __m128d a1 = _mm_set1_pd(ar[1]);
        const __m128d a2 = _mm_set1_pd(ar[2]);
        const __m128d a3 = _mm_set1_pd(ar[3]);
        __m128d lo = _mm_mul_pd(b0Lo, a0);
        __m128d hi = _mm_mul_pd(b0Hi, a0);
        lo = _mm_add_pd(lo, _mm_mul_pd(b1Lo, a1));
        hi = _mm_add_pd(hi, _mm_mul_pd(b1Hi, a1));
        lo = _mm_add_pd(lo, _mm_mul_pd(b2Lo, a2));
        hi = _mm_add_pd(hi, _mm_mul_pd(b2Hi, a2));
        lo = _mm_add_pd(lo, _mm_mul_pd(b3Lo, a3));
        hi = _mm_add_pd(hi, _mm_mul_pd(b3Hi, a3));
        _mm_storeu_pd(out + row * 4, lo);
        _mm_storeu_pd(out + row * 4 + 2, hi);
    }
    return result;
    #else
    const auto a = first.values();
    const auto b = second.values();
    std::array<double, 16> entries{};
    for (size_t row = 0; row < 4; ++row) {
        for (size_t column = 0; column < 4; ++column) {
            double sum = 0;
            for (size_t k = 0; k < 4; ++k) {
                sum += a[row * 4 + k] * b[k * 4 + column];
            }
            entries[row * 4 + column] = sum;
        }
    }
    return Transform3D::fromValues(entries);
    #endif
}

} // namespace ipr
