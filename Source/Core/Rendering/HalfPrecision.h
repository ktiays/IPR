//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include <cstdint>
#include <cstring>

namespace ipr::rendering {

// IEEE 754 binary16 conversions in portable C++. Core rounds colors and glass uniforms through
// half precision to match GPU half-float shaders. `_Float16` is a compiler extension some targets
// lack (WebAssembly), so the conversion is done on the bits, with the results of the hardware
// conversion `_Float16` compiles to on ARMv8.2-FP16 and x86 (F16C): round to nearest even, gradual
// underflow, overflow to infinity, NaN quieted with its upper payload bits kept. HalfPrecisionTests
// compares it with `_Float16` wherever the compiler has one.

/// The binary16 bits nearest `value`.
inline uint16_t halfBits(float value) {
    uint32_t bits;
    std::memcpy(&bits, &value, sizeof(bits));
    const uint32_t sign = bits & 0x80000000u;
    bits ^= sign;
    uint16_t result;
    if (bits >= (127u + 16u) << 23) {
        // At least 2^16: infinity, or a NaN quieted with its upper payload bits.
        result = bits > (255u << 23) ? static_cast<uint16_t>(0x7e00u | ((bits >> 13) & 0x3ffu)) : static_cast<uint16_t>(0x7c00u);
    } else if (bits < (113u << 23)) {
        // Below 2^-14, the smallest normal half: a subnormal or zero. Adding 0.5 aligns the ten
        // mantissa bits at the bottom of the float, and the float addition rounds to nearest even.
        const uint32_t magicBits = ((127u - 15u) + (23u - 10u) + 1u) << 23;
        float magic;
        std::memcpy(&magic, &magicBits, sizeof(magic));
        float magnitude;
        std::memcpy(&magnitude, &bits, sizeof(magnitude));
        const float aligned = magnitude + magic;
        uint32_t alignedBits;
        std::memcpy(&alignedBits, &aligned, sizeof(alignedBits));
        result = static_cast<uint16_t>(alignedBits - magicBits);
    } else {
        // Normal: rebias the exponent and round the 13 dropped bits to nearest even. A carry out of
        // the mantissa raises the exponent, up to infinity.
        const uint32_t odd = (bits >> 13) & 1u;
        bits += ((15u - 127u) << 23) + 0xfffu + odd;
        result = static_cast<uint16_t>(bits >> 13);
    }
    return static_cast<uint16_t>(result | (sign >> 16));
}

/// The float of binary16 `bits`, exactly.
inline float halfValue(uint16_t bits) {
    const uint32_t sign = static_cast<uint32_t>(bits & 0x8000u) << 16;
    const uint32_t exponent = (bits >> 10) & 0x1fu;
    const uint32_t mantissa = bits & 0x3ffu;
    uint32_t result;
    if (exponent == 0) {
        // Zero or a subnormal, mantissa × 2^-24, exact in a float.
        const float magnitude = static_cast<float>(mantissa) * 5.9604644775390625e-8f;
        std::memcpy(&result, &magnitude, sizeof(result));
        result |= sign;
    } else if (exponent == 0x1fu) {
        result = sign | 0x7f800000u | (mantissa << 13);
    } else {
        result = sign | ((exponent + 127u - 15u) << 23) | (mantissa << 13);
    }
    float value;
    std::memcpy(&value, &result, sizeof(value));
    return value;
}

} // namespace ipr::rendering
