//
//  Created by ktiays on 2026/10/7.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "ShaderTypes.h"

namespace ipr {
namespace shader {

enum LayerShadowKind : uint32_t {
    LayerShadowSolid = 0,
    LayerShadowPath = 1,
    LayerShadowRectangle = 2,
    LayerShadowRounded = 3,
};

enum LayerShadowSourceKind : uint32_t {
    LayerShadowSourceNone = 0,
    LayerShadowSourceRectangle = 1,
    LayerShadowSourceCircular = 2,
    LayerShadowSourceContinuous = 3,
};

/// A native shadow mesh part, drawn in the current destination pass. Geometry
/// and primary UVs belong to the composite instance; these values are immutable
/// for the part. The source rect maps its independent, unoffset punchout input.
struct LayerShadowUniforms {
    Float4 color;
    Float4 coefficients[2];
    Float4 sourceRect;
    uint32_t kind;
    uint32_t inverted;
    uint32_t punchout;
    uint32_t sourceKind;
    Float4 sourceParameters;
};

} // namespace shader
} // namespace ipr
