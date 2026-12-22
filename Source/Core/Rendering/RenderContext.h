//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#include <array>

#include "Scene/Layer.h"
#include "Rendering/ContextMapping.h"
#include "Rendering/FrameMetrics.h"
#include "Rendering/RenderContentGeometry.h"
#include "Rendering/SurfaceRegistry.h"
#include <memory>
#include <cstdint>
#include <optional>
#include <vector>

namespace ipr {
namespace rendering {
struct RasterRect;
}

// Coordinate state is copied per pass; the frame record is shared. The platform layer extends
// it with the resources of one pass.
struct RenderContext {
    size_t instance = 0;
    void clipToLayer(const Layer &layer, bool rasterizesRoundedBounds = false);
    /// This filter input preserves the owner's overflow until the completed filter output is clipped.
    bool defersInputClip(const Layer &layer) const;
    /// A backdrop retains the enclosing bounds even when an ordinary filter reads owner overflow.
    std::optional<Rect> backdropBounds(Rect sourceBounds) const;
    std::weak_ptr<const Layer> deferredInputClip_;
    /// The deferred owner bounds in target points, independent of descendant mappings.
    std::optional<Rect> deferredInputBounds_;
    /// An unfiltered surface applies its bounds coverage to the completed group. Its intrinsic
    /// background must not apply that same fractional coverage inside the surface as well.
    bool defersRoundedClip(const Layer &layer) const;
    std::weak_ptr<const Layer> deferredBoundsClip;
    // The caller supplies a validated raster extent; allocation remains in the backend.
    void configureOffscreen(const Layer &layer, const rendering::RasterRect &raster);
    // Layer points to target points: a translation and a scale per axis.
    rendering::ContextMapping mapping;
    // Target points to the drawable's points: a translation, unless the target is a raster laid
    // out in a layer's space under a scale. Filter sources drawn in other targets are placed
    // through it.
    rendering::ContextMapping targetMapping;
    Size targetSize;
    // Exact integral allocation extent; never recompute from targetSize * renderScale.
    Size drawablePixelSize;
    // No rectangle means unbounded clipping; an empty rectangle clips all content.
    std::optional<Rect> clipRect;
    // The target's extent in this context's points, where it is known: the root's bounds and an
    // offscreen raster. None under a projection, whose target is sized after its contents are drawn.
    std::optional<Rect> targetBounds;
    // What a draw in this context can show: the clip cut to the target's extent. Nothing outside
    // it reaches the target, so only this part of a large raster needs to exist.
    std::optional<Rect> visibleBounds() const;
    std::array<int32_t, 2> targetPixelGridAnchor() const;
    double renderScale = 1;
    double opacity = 1;
    /// Per-channel RGB tint inherited by draws in this context (with premultiplied draw color
    /// `(tint * opacity, opacity)`): `{1, 1, 1}` unless folded by `FilterChain::foldedColors`.
    std::array<float, 3> tint{1, 1, 1};
    std::shared_ptr<FrameMetrics> frameMetrics;
    /// Origin of a filter chain's drawable space in target points (zero, or a scaled capture's
    /// buffer origin). Through `targetMapping` it aligns the chain to the target's pixel grid.
    Point filterOrigin{};
    /// Scale of the buffer a filter chain runs in relative to its target (1, or a scaled capture's scale).
    double filterBufferScale = 1;
    /// The backdrop group capture surface draws go into, if any: passes on it keep the destination's clip space through a viewport placed at minus
    /// `groupSurfaceOrigin`, so they rasterize as they would in the destination, and values compared
    /// with a fragment's position move by the origin, an integer.
    rendering::SurfaceRef groupSurface;
    std::array<int32_t, 2> groupSurfaceOrigin{0, 0};
    /// The destination's pixel extent, the viewport's size.
    std::array<int32_t, 2> groupSurfaceDestinationSize{0, 0};
    /// The rounded clips a backdrop stage composited in place applies, centered in the target's
    /// points, and the scale from those points to the target's texels.
    std::vector<rendering::RoundedClip> compositeClips;
    double compositeClipScale = 1;
};

} // namespace ipr
