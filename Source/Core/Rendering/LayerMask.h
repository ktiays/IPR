//
//  Created by ktiays on 2026/11/14.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/SurfaceRegistry.h"
#include "Scene/Layer.h"
#include <array>
#include <optional>

namespace ipr::rendering {

struct RenderContent;

struct LayerMaskDraw {
    /// The mask surface: the mask's subtree drawn over the part of the layer's raster the entry can cover.
    SurfaceRef surface;
    /// The entry's texture coordinates (u, v) to the mask surface's: `u * transform[0] + transform[2]`,
    /// `v * transform[1] + transform[3]`.
    std::array<double, 4> transform{1, 1, 0, 0};
    /// The mask surface's drawn texels, normalised; sampling is clamped to their centres.
    Rect sampleRect{0, 0, 1, 1};
    /// The entry is multiplied by one minus the mask's alpha (`Layer::invertsMask`).
    bool inverts = false;
    /// The mask surface is a transient pool texture of this frame, returned once the pass compositing the
    /// entry is encoded (`FrameBuilder::releasesConsumedMask`).
    bool pooled = false;
};

/// The map from texture coordinates of an entry (its `frame` and `atlasRect`) to those of a mask entry placed in
/// the same point space (`maskFrame`, `maskAtlasRect`): both rects map linearly onto their frames.
std::array<double, 4> layerMaskTransform(const Rect &frame, const Rect &atlasRect, const Rect &maskFrame, const Rect &maskAtlasRect);

/// The pixels (min x, min y, max x, max y) a mask surface covers in its raster: the mask's drawn extent
/// `extent` (its entries' union, in the raster's points) within `coverage`, the part of the raster the layer's
/// entry can cover, both rounded outward at `renderScale`; all of `coverage` for an inverted mask, which
/// leaves the layer unchanged where the mask draws nothing. Nothing when no pixel remains, or for a mask that
/// draws nothing (`extent` empty) and is not inverted.
std::optional<std::array<double, 4>>
layerMaskPixelBounds(const std::optional<Rect> &extent, const Rect &coverage, double renderScale, bool inverts);

/// Applies `mask`, the mask surface's entry placed as the layer's entry `entry` is (cropped and mapped as
/// `entryCompositing` places the layer's result), to `entry`: an ordinary mask crops the entry to the mask's
/// frame and samples it; an inverted one samples it over the whole entry. A null `mask` is a mask that draws
/// nothing where the entry lies. Returns false when the entry draws nothing.
bool applyLayerMask(RenderContent &entry, const RenderContent *mask, bool inverts);

} // namespace ipr::rendering
