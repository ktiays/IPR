//
//  Created by ktiays on 2026/9/27.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/RectGeometry.h"
#include <span>
#include <vector>

namespace ipr::rendering {

/// One entry of a draw list into one target, as occlusion culling sees it. Frames are in the
/// target's pixels.
struct OcclusionEntry {
    /// Every pixel the entry can change lies in this rectangle: for an entry with edge
    /// antialiasing, its frame already covers the pixels those edges touch.
    Rect frame;
    /// The entry replaces every pixel whose center lies in `frame` with an opaque color: an opaque
    /// solid fill at opacity 1, composited source-over, with no clip and no edge antialiasing.
    bool covers = false;
    /// Something observes the target at this point of the list (a backdrop capture, an output
    /// reference) or the entry's execution is not a plain composite: no occlusion crosses it.
    bool barrier = false;
};

/// Whether `cover` hides every pixel `entry` can change. The cover writes the pixels whose centers
/// its frame contains. Pixel-aligned bounds permit exact containment; fractional bounds retain
/// a one-pixel inset to contain every pixel that meets the entry's frame.
bool coversEntry(const Rect &cover, const Rect &entry);

/// For each entry, whether a later cover in the same list, with no barrier between them, hides
/// it: drawing the entry changes no pixel of the list's result, since each pixel it writes is
/// later replaced by the cover's opaque color (`src + dst * (1 - 1) = src`). Barriers and the
/// covers themselves are never hidden by a cover drawn after a barrier. At most `maxCovers` covers
/// are tracked, the most recent ones, which keeps the pass linear.
std::vector<bool> occludedEntries(std::span<const OcclusionEntry> entries, size_t maxCovers = 8);

/// Whether draw lists skip hidden entries. On unless `IPR_OCCLUSION_CULL=0`; tests compare both.
bool occlusionCullingEnabled();

void setOcclusionCullingEnabled(bool enabled);

} // namespace ipr::rendering
