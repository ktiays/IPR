//
//  ExactInt.h
//  A portable signed 128-bit integer for compilers without __int128 (MSVC).
//

#pragma once

#include <cstdint>

namespace ipr::exact {

/// Two's-complement signed 128-bit integer covering the operations the exact path predicates use:
/// construction from a 64-bit integer, +, -, unary -, wrapping *, and signed comparisons.
class Int128 {
public:
    constexpr Int128() = default;

    constexpr Int128(int64_t value)
        : lo_(static_cast<uint64_t>(value)), hi_(value < 0 ? ~uint64_t(0) : uint64_t(0)) {}

    static constexpr Int128 fromBits(uint64_t lo, uint64_t hi) {
        Int128 value;
        value.lo_ = lo;
        value.hi_ = hi;
        return value;
    }

    constexpr int sign() const {
        if ((hi_ >> 63) != 0) {
            return -1;
        }
        return (lo_ | hi_) != 0 ? 1 : 0;
    }

    friend constexpr Int128 operator+(Int128 a, Int128 b) {
        const uint64_t lo = a.lo_ + b.lo_;
        const uint64_t carry = lo < a.lo_ ? 1 : 0;
        return fromBits(lo, a.hi_ + b.hi_ + carry);
    }

    friend constexpr Int128 operator-(Int128 a, Int128 b) {
        const uint64_t lo = a.lo_ - b.lo_;
        const uint64_t borrow = a.lo_ < b.lo_ ? 1 : 0;
        return fromBits(lo, a.hi_ - b.hi_ - borrow);
    }

    friend constexpr Int128 operator-(Int128 a) {
        return Int128(0) - a;
    }

    friend constexpr Int128 operator*(Int128 a, Int128 b) {
        uint64_t productHi = 0;
        uint64_t productLo = 0;
        multiply64(a.lo_, b.lo_, productHi, productLo);
        const uint64_t hi = productHi + a.lo_ * b.hi_ + a.hi_ * b.lo_;
        return fromBits(productLo, hi);
    }

    Int128 &operator+=(Int128 other) {
        *this = *this + other;
        return *this;
    }

    Int128 &operator-=(Int128 other) {
        *this = *this - other;
        return *this;
    }

    friend constexpr bool operator==(Int128 a, Int128 b) {
        return a.lo_ == b.lo_ && a.hi_ == b.hi_;
    }

    friend constexpr bool operator!=(Int128 a, Int128 b) {
        return !(a == b);
    }

    friend constexpr bool operator<(Int128 a, Int128 b) {
        const bool aNegative = (a.hi_ >> 63) != 0;
        const bool bNegative = (b.hi_ >> 63) != 0;
        if (aNegative != bNegative) {
            return aNegative;
        }
        if (a.hi_ != b.hi_) {
            return a.hi_ < b.hi_;
        }
        return a.lo_ < b.lo_;
    }

    friend constexpr bool operator>(Int128 a, Int128 b) {
        return b < a;
    }

    friend constexpr bool operator<=(Int128 a, Int128 b) {
        return !(b < a);
    }

    friend constexpr bool operator>=(Int128 a, Int128 b) {
        return !(a < b);
    }

private:
    static constexpr void multiply64(uint64_t a, uint64_t b, uint64_t &hi, uint64_t &lo) {
        const uint64_t a0 = a & 0xffffffffu;
        const uint64_t a1 = a >> 32;
        const uint64_t b0 = b & 0xffffffffu;
        const uint64_t b1 = b >> 32;
        const uint64_t p00 = a0 * b0;
        const uint64_t p01 = a0 * b1;
        const uint64_t p10 = a1 * b0;
        const uint64_t p11 = a1 * b1;
        const uint64_t mid = (p00 >> 32) + (p01 & 0xffffffffu) + (p10 & 0xffffffffu);
        lo = (p00 & 0xffffffffu) | (mid << 32);
        hi = p11 + (p01 >> 32) + (p10 >> 32) + (mid >> 32);
    }

    uint64_t lo_ = 0;
    uint64_t hi_ = 0;
};

} // namespace ipr::exact
