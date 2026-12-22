//
//  Created by ktiays on 2026/10/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#import <Metal/Metal.h>
#include "Rendering/BackdropGroup.h"
#include <simd/simd.h>
#include <array>

namespace ipr::metal {

/// A backdrop group's retained capture and its glass chain are Core records
/// (`rendering::BackdropBuffer`, `rendering::BackdropChain`); their surfaces resolve to textures
/// through `metal::texture`.
using ipr::rendering::BackdropBuffer;
using ipr::rendering::BackdropChain;

/// A Core pair of floats as a SIMD vector, and back, for the encoding arithmetic.
inline simd_float2 simdFloat2(const std::array<float, 2> &value) {
    return simd_make_float2(value[0], value[1]);
}

inline std::array<float, 2> floatPair(simd_float2 value) {
    return {value.x, value.y};
}

} // namespace ipr::metal
