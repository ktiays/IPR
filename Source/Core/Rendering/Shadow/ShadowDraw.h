//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Diagnostics/Diagnostics.h"
#include "Rendering/Shadow/PathShadow.h"
#include "Rendering/Shadow/ShadowGeometry.h"
#include "Rendering/SurfaceRegistry.h"
#include "Scene/Layer.h"
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace ipr {
struct FrameMetrics;
}

namespace ipr::rendering {

enum class ShadowDrawKind : uint32_t {
    /// A solid part of the shadow (its interior or an inverted surround).
    solid = 0,
    /// The blurred path mask (`PathShadowRaster`).
    path = 1,
    /// The Gaussian lookup of a rectangle.
    rectangle = 2,
    /// The analytic rounded rectangle.
    rounded = 3,
};

/// A layer shadow part as its composite entry draws it (`FrameBuilder::appendShadowContents`). The
/// entry's surface is the primary input; these values apply to every instance that shares the draw.
/// Parts of one kind share one draw unless the shadow punches out its source.
struct ShadowDraw {
    /// The draw colour, each channel rounded to half, times the opacity, rounded to half again.
    std::array<float, 4> color{};
    std::array<float, 8> coefficients{};
    /// The punchout source's texture rectangle (min x, min y, max x, max y); zero without punchout.
    std::array<float, 4> sourceRect{};
    ShadowDrawKind kind = ShadowDrawKind::path;
    bool inverted = false;
    bool punchout = false;
    /// The analytic punchout source (`ShadowGeometry::sourceKind`).
    ShadowSourceKind sourceKind = ShadowSourceKind::None;
    std::array<float, 4> sourceParameters{};
    /// The unblurred path mask a path punchout samples; null otherwise.
    SurfaceRef source;
    /// The indexed mesh of an analytic punchout: vertices in the destination's points, and the mesh's own
    /// bounds there.
    std::vector<ShadowVertex> vertices;
    std::vector<uint16_t> indices;
    Rect meshFrame;
    /// The backend's encoding of the mesh, made once when it is first drawn. Core never reads it.
    mutable std::shared_ptr<void> encodedMesh;

    bool drawsMesh() const { return !indices.empty(); }
};

/// A path shadow's surfaces: the blurred mask and, for a punchout, the unblurred one.
struct PathShadowSurfaces {
    SurfaceRef blurred;
    SurfaceRef original;
};

/// What shadows need from the backend: their surfaces, made from Core's masks and lookup table.
class ShadowBackend {
public:
    virtual ~ShadowBackend() = default;
    /// The platform's monotonic clock in seconds, for the shadow cache's ages.
    virtual double clock() = 0;
    /// A sampled R8 surface of `width` x `height` holding `pixels`, top-down bytes: a path shadow's mask
    /// (`blurredPathShadowMask`, or the unblurred raster of a punchout). Null when it cannot be allocated.
    virtual SurfaceRef createMaskSurface(
        const std::vector<uint8_t> &pixels,
        int width,
        int height,
        FrameMetrics *metrics
    ) = 0;
    /// The rectangle shadow's Gaussian lookup surface; null when it cannot be allocated.
    virtual SurfaceRef createShadowLookupSurface(FrameMetrics *metrics) = 0;
    /// Encodes a punchout shadow mesh (`ShadowDraw::encodedMesh`) and reports allocation failures through `diagnostics`.
    virtual bool prepareShadowMesh(const ShadowDraw &draw, DiagnosticGate &diagnostics, FrameMetrics *metrics) = 0;
};

} // namespace ipr::rendering
