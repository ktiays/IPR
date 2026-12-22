//
//  Created by ktiays on 2026/10/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#include "Rendering/GlassBackgroundRender.h"
#include "Scene/GlassForegroundInputs.h"
#include <array>
#include <cstddef>

namespace ipr::rendering {

/// Unified 16-byte-aligned uniform payload for the glass foreground optical shader.
/// Identical layout across C++, Metal, Vulkan (std430), WebGPU (storage), and WebGL (std140).
struct alignas(16) GlassForegroundParams {
    /// Linear mapping from shape-space normal to source UV offset: [m00, m01, m10, m11].
    std::array<float, 4> uvMatrix{};
    /// Refraction bevel parameters: [amount, height, offset, 0].
    std::array<float, 4> refraction{};
    /// Spectral dispersion bevel parameters: [amount, height, offset, 0].
    std::array<float, 4> dispersion{};
    /// Precomputed 2D rotation vectors: [refractCos, refractSin, disperseCos, disperseSin].
    std::array<float, 4> directions{};
    /// Edge mask fade ramp: [edgeStart, edgeEnd, opacityStart, opacityEnd].
    std::array<float, 4> edgeFade{};
};

static_assert(sizeof(GlassForegroundParams) == 5 * 16);

struct GlassForegroundContext {
    GlassLinearTransform transform;
    float sourceScale = 1;
    int sourceWidth = 1;
    int sourceHeight = 1;
};

GlassForegroundParams
glassForegroundRender(const GlassForegroundInputs &inputs, const GlassForegroundContext &context);

double glassForegroundOutset(const GlassForegroundInputs &inputs);

} // namespace ipr::rendering
