//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/HalfPrecision.h"
#include "Support/TestSupport.h"
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>

using namespace ipr::rendering;

namespace {

float floatFromBits(uint32_t bits) {
    float value;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

uint32_t bitsFromFloat(float value) {
    uint32_t bits;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

void testKnownValues() {
    CHECK_EQUAL(halfBits(0.0f), 0x0000u);
    CHECK_EQUAL(halfBits(-0.0f), 0x8000u);
    CHECK_EQUAL(halfBits(1.0f), 0x3c00u);
    CHECK_EQUAL(halfBits(-2.0f), 0xc000u);
    CHECK_EQUAL(halfBits(65504.0f), 0x7bffu);
    // Halfway between 65504 and 65536 rounds to even, which is infinity.
    CHECK_EQUAL(halfBits(65520.0f), 0x7c00u);
    CHECK_EQUAL(halfBits(65519.996f), 0x7bffu);
    CHECK_EQUAL(halfBits(std::numeric_limits<float>::infinity()), 0x7c00u);
    // The smallest subnormal half, 2^-24, and half of it, which rounds to even (zero).
    CHECK_EQUAL(halfBits(5.9604644775390625e-8f), 0x0001u);
    CHECK_EQUAL(halfBits(2.98023223876953125e-8f), 0x0000u);
    CHECK_EQUAL(halfBits(4.4703483581542969e-8f), 0x0001u);
    // 1 + 2^-11 is halfway between 1 and the next half: to even, 1.
    CHECK_EQUAL(halfBits(1.00048828125f), 0x3c00u);
    CHECK_EQUAL(halfBits(1.00146484375f), 0x3c02u);
    CHECK(std::isnan(halfValue(halfBits(std::numeric_limits<float>::quiet_NaN()))));
    CHECK_EQUAL(halfValue(0x3555u), 0.333251953125f);
    CHECK_EQUAL(halfValue(0x0001u), 5.9604644775390625e-8f);
    CHECK_EQUAL(halfValue(0xfc00u), -std::numeric_limits<float>::infinity());
}

void testEveryHalfRoundTrips() {
    for (uint32_t bits = 0; bits <= 0xffffu; ++bits) {
        const float value = halfValue(static_cast<uint16_t>(bits));
        if (std::isnan(value)) {
            // A NaN keeps its payload and comes back quiet.
            CHECK_EQUAL(halfBits(value), static_cast<uint16_t>(bits | 0x0200u));
        } else {
            CHECK_EQUAL(halfBits(value), static_cast<uint16_t>(bits));
        }
    }
}

#if defined(__FLT16_MAX__)
/// The hardware conversion the portable one replaces.
uint16_t nativeHalfBits(float value) {
    const _Float16 half = static_cast<_Float16>(value);
    uint16_t bits;
    std::memcpy(&bits, &half, sizeof(bits));
    return bits;
}

void testMatchesNativeConversion() {
    uint64_t compared = 0;
    const auto compare = [&](uint32_t bits) {
        const float value = floatFromBits(bits);
        if (halfBits(value) != nativeHalfBits(value)) {
            std::fprintf(stderr, "float 0x%08x: portable 0x%04x, native 0x%04x\n", bits, halfBits(value), nativeHalfBits(value));
            iprtest::require(false, "the portable conversion differs from _Float16");
        }
        ++compared;
    };
    // Every float with a prime stride, both signs.
    for (uint64_t bits = 0; bits <= 0xffffffffu; bits += 251) {
        compare(static_cast<uint32_t>(bits));
    }
    // Every float near the rounding boundaries: the subnormal and normal ranges' edges, the halfway
    // points of the lowest mantissa bits, and the overflow threshold.
    for (const float center : {5.9604644775390625e-8f, 6.103515625e-5f, 1.0f, 2048.0f, 65504.0f, 65520.0f}) {
        const uint32_t middle = bitsFromFloat(center);
        for (uint32_t offset = 0; offset < (1u << 16); ++offset) {
            compare(middle - (1u << 15) + offset);
            compare((middle - (1u << 15) + offset) | 0x80000000u);
        }
    }
    // Every half's exact float and its two neighbours, which must not move across the rounding.
    for (uint32_t bits = 0; bits <= 0xffffu; ++bits) {
        const uint32_t exact = bitsFromFloat(halfValue(static_cast<uint16_t>(bits)));
        compare(exact);
        compare(exact + 1);
        compare(exact - 1);
    }
    CHECK_GREATER(compared, 17000000u);
}

void testValuesMatchNativeConversion() {
    for (uint32_t bits = 0; bits <= 0xffffu; ++bits) {
        uint16_t half = static_cast<uint16_t>(bits);
        _Float16 native;
        std::memcpy(&native, &half, sizeof(native));
        const float expected = static_cast<float>(native);
        const float actual = halfValue(half);
        CHECK(bitsFromFloat(actual) == bitsFromFloat(expected) || (std::isnan(actual) && std::isnan(expected)));
    }
}
#endif

} // namespace

int main() {
    return iprtest::runTests({
        {"KnownValues", testKnownValues},
        {"EveryHalfRoundTrips", testEveryHalfRoundTrips},
        #if defined(__FLT16_MAX__)
        {"MatchesNativeConversion", testMatchesNativeConversion},
        {"ValuesMatchNativeConversion", testValuesMatchNativeConversion},
        #endif
    });
}
