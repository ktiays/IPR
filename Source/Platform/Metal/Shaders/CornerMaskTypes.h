//
//  Created by ktiays on 2026/10/8.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "ShaderTypes.h"

namespace ipr {
namespace shader {

struct CornerMaskVertex {
    Float2 position;
    Float2 coordinate;
    Float2 savedCoordinate;
};

struct CornerMaskParameters {
    Float2 blend;
    uint32_t continuous;
    /// When nonzero, clamps corner coordinates to [-1, 0] before evaluating coverage.
    uint32_t clampsCoordinates;
};

} // namespace shader
} // namespace ipr
