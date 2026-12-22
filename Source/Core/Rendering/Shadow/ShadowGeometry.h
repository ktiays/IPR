//
//  Created by ktiays on 2026/10/7.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Path/Path.h"
#include "Rendering/Shadow/ShadowPart.h"
#include <array>

namespace ipr::rendering {

enum class ShadowGeometryKind { Path, RectangleLookup, RoundedAnalytic };

enum class ShadowSourceKind : uint32_t {
    None = 0,
    Rectangle = 1,
    Circular = 2,
    Continuous = 3,
};

struct ShadowGeometry {
    ShadowGeometryKind kind = ShadowGeometryKind::Path;
    Rect unoffsetBounds;
    std::array<double, 4> x{};
    std::array<double, 4> y{};
    std::array<float, 4> u{};
    std::array<float, 4> v{};
    std::array<float, 8> coefficients{};
    Path path;
    // Analytic punchout source in unoffset layer coordinates.
    ShadowSourceKind sourceKind = ShadowSourceKind::None;
    std::array<double, 4> sourceX{};
    std::array<double, 4> sourceY{};
    std::array<float, 4> sourceU{};
    std::array<float, 4> sourceV{};
    std::array<float, 4> sourceParameters{};
};

struct ShadowVertex {
    float x, y;
    float u, v;
    float sourceU, sourceV;
};

bool shadowSourceFiltered(Point destinationOrigin, bool rectilinear = true);

struct ShadowMesh {
    std::vector<ShadowVertex> vertices;
    std::vector<uint16_t> indices;
};

ShadowMesh shadowAnalyticMesh(const ShadowGeometry &geometry, bool filtered);

ShadowMesh shadowRectangleMesh(Rect bounds, Point offset, float radius);

/// Nine-part or merged analytic shadow mesh. The caller adds the inverted surround
/// with appendShadowSurround and supplies the transform-filter decision.
std::vector<ShadowPart>
shadowAnalyticParts(const ShadowGeometry &geometry, bool inverted, bool punchout, bool filtered = false);

Path shadowBoundsPath(Rect bounds, CornerRadii radii, CornerCurve curve);

ShadowGeometry shadowGeometry(
    Rect bounds,
    CornerRadii radii,
    CornerCurve curve,
    float radius,
    Point offset,
    bool supportsRoundedAnalytic = true,
    bool preparePunchout = false
);

} // namespace ipr::rendering
