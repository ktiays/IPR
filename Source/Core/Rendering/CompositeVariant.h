//
//  Created by ktiays on 2026/9/27.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/RenderContentGeometry.h"
#include <array>
#include <cstdint>
#include <optional>
#include <vector>

namespace ipr::rendering {

/// The fragment function a composite instance runs. Each variant evaluates a subset of the
/// general composite's coverage terms; it is selected only for instances whose omitted terms are
/// exactly 1, so it writes the same bytes as `General` would.
enum class CompositeVariant : uint8_t {
    /// Sampling scaled by opacity: no clip and no edge antialiasing.
    Plain,
    /// Edge antialiasing and no clip.
    EdgeAntialiased,
    /// One circular rounded clip and no edge antialiasing.
    CircularClip,
    /// One continuous rounded clip and no edge antialiasing.
    ContinuousClip,
    /// Every clip and edge antialiasing: the original composite.
    General,
};

inline constexpr size_t kCompositeVariantCount = 5;

/// Whether a Plain composite's source and opacity produce alpha one. The executor vouches
/// for an opaque color texture only after verifying its texels and excluding field expressions.
/// Coverage selection remains separate: clipped or antialiased pieces must still blend.
inline bool compositeSourceIsOpaque(const RenderContentGeometry &content, bool opaqueColorTexture) {
    if (content.compositingMode != CompositingMode::SourceOver || content.colorMatrix || content.sdfElement ||
        float(content.opacity) != 1.f) {
        return false;
    }
    if (const auto &color = content.solidColor) {
        return float((*color)[3]) == 1.f;
    }
    return opaqueColorTexture && content.encoding.kind == RenderContentKind::Color;
}

/// Clips beyond this index are always evaluated; only the first ones can be omitted.
inline constexpr size_t kMaxOmittableClips = 32;

const char *compositeVariantName(CompositeVariant variant);

/// One instance of an entry's composite draw.
struct CompositeInstance {
    /// The part of the entry's quad the instance rasterizes as (minX, minY, maxX, maxY), normalized
    /// to the quad. Fragments map to local and texture coordinates through the whole quad, so the
    /// pieces of a split entry shade the pixels the whole quad would, with the same values; pieces
    /// that meet share the edge value exactly.
    std::array<double, 4> piece{0, 0, 1, 1};
    /// Bit `i` is set when the instance evaluates the entry's clip `i` (`i < kMaxOmittableClips`);
    /// later clips are always evaluated.
    uint32_t clips = 0;
    CompositeVariant variant = CompositeVariant::General;
};

/// The coverage terms of one entry's composite, in its local space: points from the frame's
/// origin, the space `RoundedClip::center` is expressed in.
struct CompositeCoverage {
    Size localSize;
    const std::vector<RoundedClip> *clips = nullptr;
    bool edgeAntialiased = false;
    /// Target pixels per local point on both axes. The composite draws an axis-aligned quad, so
    /// the content-to-target transform is this scale and a translation.
    double scale = 1;
};

/// Whether the shader's coverage of `clip`, `saturate(0.5 - value / max(fwidth(value), 1e-6))`, is
/// exactly 1 at every fragment `region` can shade.
///
/// The proof: in the straight-edge part of a clip, away from every corner's curved square, both
/// clip functions the shader selects between (`sdgBox` with the corner's radius, and
/// `continuousBoxValue` with the expanded radius `kContinuousCornerExpansion * r`) return exactly the straight-edge
/// distance `max(|p.x| - h.x, |p.y| - h.y)`: `sdgBox` because at most one component of
/// `|p| - (h - r)` is positive there, and `continuousBoxValue` because it returns
/// `max(q) - expandedRadius` whenever `min(q) <= 0`, before the blend is read. That distance changes
/// by at most one pixel's length per pixel step, so `fwidth(value) <= 2 / scale`. The region is
/// admitted when, grown by one pixel (the neighbors of its derivative quads), it stays out of
/// every curved square, and when it lies at least `2 / scale` inside the straight edges: then
/// `value / fwidth(value) <= -1` and the saturated term is 1 with a margin of half a unit. A clip
/// with a `scale` is proven in its own space, where a pixel step moves the point at most the longer
/// of the two axes' pixel lengths, so the proof runs with that length on both axes.
bool clipIsOpaqueOver(const RoundedClip &clip, const Rect &region, double scale);

/// The rectangle within which every region satisfies `clipIsOpaqueOver`: the clip inset from each
/// straight edge by the larger of the edge distance the proof needs and the curved extent of the
/// corners on that edge. Null when nothing remains.
std::optional<Rect> clipOpaqueInterior(const RoundedClip &clip, double scale);

/// The variant for an instance that evaluates `clips` (a mask over `allClips`) with or without
/// edge antialiasing.
CompositeVariant compositeVariant(const std::vector<RoundedClip> &allClips, uint32_t clips, bool edgeAntialiased);

/// Appends the instances that draw one entry. Clips proven opaque over the whole quad are
/// omitted. When the remaining clips leave a large enough interior, the quad is split into that
/// interior, drawn without clips, and the four bands around it (the nine-part split with the
/// pieces of the top and bottom rows joined), each of which keeps only the clips it needs. With
/// `enabled` false, or a scale or size the proof does not cover, the entry is one `General`
/// instance evaluating every clip.
void appendCompositeInstances(const CompositeCoverage &coverage, bool enabled, std::vector<CompositeInstance> &instances);

} // namespace ipr::rendering
