//
//  Created by ktiays on 2026/10/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#include "Rendering/BackdropGroup.h"
#include "Rendering/Projection.h"
#include <array>
#include <cstdint>
#include <optional>
#include <vector>

namespace ipr::rendering {

/// Snap each edge to floor(float(edge) + 0.5). Treat a rectangle as infinite once its larger side reaches 2³⁰ − 4.
PixelBounds rasterRoundRect(const Rect &rect);

/// Keep the whole pixels on each axis. An axis shorter than two keeps the pixel at the floor of its origin.
Rect roundInwardsClamped(Rect rect);

/// Round the origin down and the far edge up. A rectangle without area returns the zero rectangle.
PixelBounds exteriorOf(const Rect &rect);

/// Compute the capture geometry in the first drawn member's coordinate space.
/// `bufferTransform` maps that layer to destination pixels. The other members' corners are
/// mapped to the same space. `axisScale` scales the filter's reach along each destination axis.
/// The capturing layer can supply edge bounds or select exterior rounding for vibrant coverage.
/// A capturing member without an item returns no geometry.
std::optional<BackdropCaptureGeometry> backdropCaptureGeometry(
    const BackdropGroup &group,
    const BackdropState &capturing,
    const PixelBounds &clip,
    std::array<double, 2> axisScale,
    const std::vector<std::shared_ptr<Filter>> &filters,
    std::optional<ProjectionMatrix> bufferTransform = std::nullopt,
    const Layer *capturingLayer = nullptr
);

/// One quad of a capture's copy draw: its positions in buffer texels on the buffer's grid, and its
/// texture coordinates in source pixels from the source's origin.
struct BackdropCopyQuad {
    float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    /// The texture coordinates at (x0, y0), (x1, y0), (x1, y1) and (x0, y1).
    std::array<std::array<float, 2>, 4> texcoords{};
};

/// Build copy quads in destination pixels. At scales other than one, add a one-texel strip along each coincident edge and pin the sample half a source pixel inside it.
void appendBackdropCopyQuads(
    const PixelBounds &rect,
    const PixelBounds &source,
    float scale,
    const Rect &unscaledRect,
    std::vector<BackdropCopyQuad> &quads
);

/// Select a compute copy or a render copy for the capture.
enum class BackdropCopyForm {
    Compute,
    Render,
};

/// Conditions that require a render copy.
struct BackdropComputeExclusions {
    bool glassEdgeReplication = false;
    /// Captures with bounded, unnormalized edges use the render copy to write the replication strips.
    bool boundedEdgeReplication = false;
    /// The device lacks image-block support.
    bool noImageBlocks = false;

    BackdropCopyForm form() const {
        return glassEdgeReplication || boundedEdgeReplication || noImageBlocks ? BackdropCopyForm::Render
                                                                               : BackdropCopyForm::Compute;
    }
};

/// Generate edge and corner replication strips of width int(16 / scale + 1), clipped to the valid region.
void appendBackdropEdgeStrips(
    const PixelBounds &rect,
    const std::vector<PixelBounds> &valid,
    const PixelBounds &source,
    float scale,
    std::vector<BackdropCopyQuad> &quads
);

/// Replicate edges when glass displaces its samples and the source falls short of the capture rectangle.
bool replicatesBackdropEdges(float displacement, const PixelBounds &source, const Rect &unscaledRect);

/// The compute form's exclusions for a capture from the source whose pixels cover `source`, on a
/// device with or without image blocks.
BackdropComputeExclusions backdropComputeExclusions(
    const BackdropCaptureGeometry &geometry, const PixelBounds &source, bool imageBlocks
);

/// Use one tap at scales of at least one half, four at one quarter or above, and sixteen below one quarter.
enum class BackdropDownsampleMode : uint32_t {
    None = 0,
    FourTaps = 1,
    SixteenTaps = 2,
};

BackdropDownsampleMode backdropDownsampleMode(float scale);

/// Maximum distance in source pixels from a scaled capture edge to a contributing texel.
int32_t backdropSamplingOutset(float scale);

/// Tap offsets and weights in source texels. Four taps use (±d, ±d), where
/// d = √min(2 − 4s, 1), and each weighs one quarter. Sixteen taps mirror
/// (e, e), (e, 3e), (3e, e), and (3e, 3e), where e = ½ + ½√min(2 − 8s, 1).
struct BackdropDownsampleTaps {
    std::array<std::array<float, 2>, 4> offsets{};
    std::array<float, 4> weights{};
};

BackdropDownsampleTaps backdropDownsampleTaps(BackdropDownsampleMode mode, float scale);

/// A compute copy record contains the source coordinate of the first destination texel, the step per texel, source clamp bounds, and the destination write region.
struct BackdropComputeQuad {
    std::array<float, 2> src{};
    std::array<float, 2> delta{};
    /// minX, minY, maxX, maxY in source pixels.
    std::array<float, 4> clamp{};
    /// x0, y0, x1, y1 in destination texels, the far edges exclusive.
    std::array<uint32_t, 4> region{};
    std::array<uint32_t, 4> inner{};
    uint32_t clearsEdges = 0;
};

void appendBackdropComputeQuads(
    const PixelBounds &rect,
    const PixelBounds &source,
    std::array<uint32_t, 2> sourceTextureSize,
    float scale,
    const Rect &unscaledRect,
    std::array<int32_t, 2> destinationOrigin,
    std::array<uint32_t, 2> destinationSize,
    std::vector<BackdropComputeQuad> &quads
);

/// Compute dispatch bounds: the union of the copy quads' regions rounded out to 32-texel tiles, or
/// the full destination rounded up to 32-texel tiles when clearing. Returns nullopt when neither applies.
struct BackdropComputeDispatch {
    uint32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;
};

std::optional<BackdropComputeDispatch> backdropComputeDispatch(
    const std::vector<BackdropComputeQuad> &quads, bool clears, std::array<uint32_t, 2> destinationSize
);

} // namespace ipr::rendering
