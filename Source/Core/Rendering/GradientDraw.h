//
//  Created by ktiays on 2026/11/14.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/TextureDescriptor.h"
#include "Scene/GradientLayer.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace ipr::rendering {


inline constexpr uint32_t kGradientColorMapWidth = 256;

struct GradientColorMap {
    /// Red, green, blue and alpha of each texel as binary16 bits, the colour premultiplied by alpha.
    std::array<uint16_t, 4 * kGradientColorMapWidth> texels{};
};

std::shared_ptr<const GradientColorMap> createGradientColorMap(
    const std::vector<Color> &colors,
    const std::optional<std::vector<double>> &locations,
    const std::optional<std::vector<GradientInterpolation>> &interpolations,
    bool premultiplied
);

/// The colour map of `layer`.
std::shared_ptr<const GradientColorMap> createGradientColorMap(const GradientLayer &layer);

/// 32 x 32 BGRA8 dither noise tile (top-down rows), uploaded as BGRA8Unorm with repeat addressing.
inline constexpr uint32_t kGradientNoiseWidth = 32;
const std::array<uint8_t, 4 * kGradientNoiseWidth * kGradientNoiseWidth> &gradientNoiseTexels();

float gradientNoiseStep(PixelFormat format);

/// Coordinate function used by a gradient fill to sample its 1D color map.
enum class GradientCoordinateFunction : uint32_t {
    /// Axial linear projection along the gradient axis.
    axial = 0,
    /// Radial distance, `sqrt(|t|^2 + 1e-6)`.
    radial = 1,
    /// Conic angle `0.5 - atan2(y, x) / (2 * pi)`, sampled with repeat addressing.
    conic = 2,
};

/// A gradient layer's fill as its composite entry draws it. The entry's surface is the colour map; its
/// texture rect is the layer's bounds in unit coordinates, (0, 0) to (1, 1), so a fragment at unit
/// coordinates (u, v) of the bounds evaluates the coordinate function there.
///
/// - axial: `coordinates` = (start x, start y, kx, ky); the map coordinate is
///   `dot((u, v) - (start x, start y), (kx, ky))`.
/// - radial: `coordinates` = texture coordinates at the bounds' minimum and maximum corners
///   (near x, near y, far x, far y); t = mix(near, far, (u, v)).
/// - conic: `coordinates` = (direction x, direction y, centre x, centre y); with s = mix(-1, 1, u) and
///   t = mix(1, -1, v), a = s - centre x and b = t + centre y, the point is
///   (dx*a - dy*b, dy*a + dx*b).
///
/// Shaders evaluate these affine coordinate functions per fragment.
struct GradientDraw {
    GradientCoordinateFunction function = GradientCoordinateFunction::axial;
    std::array<float, 4> coordinates{};
    /// Dither noise amplitude (zero for uniform gradients), scaled by `gradientNoiseStep`.
    float noiseAmplitude = 0;
    /// The colour map the entry's surface holds, kept for the backend's diagnostics and tests.
    std::shared_ptr<const GradientColorMap> colorMap;
};

/// The fill of `layer` over bounds of `boundsSize`, without its map.
GradientDraw gradientDraw(const GradientLayer &layer, Size boundsSize);

} // namespace ipr::rendering
