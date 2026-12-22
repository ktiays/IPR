//
//  Created by ktiays on 2026/11/8.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/CompositeVariant.h"
#include "Rendering/RenderContent.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace ipr::rendering {

/// The composite draws of a draw list as Core values: the entries are batched into instanced draws in painter's order, and each run of
/// batches a list flushes into its pass is one `CompositeRun`, which a backend turns into its
/// pipelines, instance data and draws.

/// The state one instanced composite draw shares: the texture it samples (by the backend object's
/// identity, so two references to one texture share a draw), its sampling, its compositing and
/// variant, and the effect it runs.
struct CompositeBatchKey {
    /// The backend object of the surface sampled (every item's `content->surface`, which keeps it
    /// alive); null for a solid fill. Two references to one texture share a draw. The key holds no
    /// reference of its own, so building one per instance costs no reference counting.
    const void *texture = nullptr;
    bool mipmapped = false;
    CompositingMode compositingMode = CompositingMode::SourceOver;
    ContentFilter minificationFilter = ContentFilter::Linear;
    ContentFilter magnificationFilter = ContentFilter::Linear;
    CompositeVariant variant = CompositeVariant::General;
    /// Solid fills read no texture; any number of them share a draw.
    bool solid = false;
    /// Every fragment the instances write has alpha 1 (`compositeEntryIsOpaque`, `Plain` instances
    /// only), so they draw without blending and the GPU's hidden-surface removal can discard what
    /// they cover. The result is the same bytes: source-over of an alpha-1 source is the source.
    bool opaque = false;
    /// The SDF effect draw and the shadow draw (`RenderContent::sdfEffectDraw`,
    /// `RenderContent::shadowDraw`), compared by identity.
    std::shared_ptr<const SDFEffectDraw> sdfEffectDraw;
    std::shared_ptr<const ShadowDraw> shadowDraw;
    /// The entry whose shadow mesh the batch draws: a mesh is drawn for one entry's geometry.
    const RenderContent *shadowMeshEntry = nullptr;
    /// The color-matrix draw the instances run (`RenderContent::colorMatrixDraw`): entries share a
    /// draw only with an equal matrix draw.
    std::shared_ptr<const ColorMatrixDraw> colorMatrixDraw;
    /// The gradient fill the instances draw (`RenderContent::gradientDraw`), compared by identity: each
    /// gradient layer's entry draws its own.
    std::shared_ptr<const GradientDraw> gradientDraw;
    /// The mask the instances are multiplied by (`RenderContent::maskDraw`), compared by identity: each
    /// masked entry samples its own.
    std::shared_ptr<const LayerMaskDraw> maskDraw;

    bool operator==(const CompositeBatchKey &other) const {
        return texture == other.texture && mipmapped == other.mipmapped && compositingMode == other.compositingMode &&
            minificationFilter == other.minificationFilter && magnificationFilter == other.magnificationFilter &&
            variant == other.variant && solid == other.solid && opaque == other.opaque &&
            sdfEffectDraw == other.sdfEffectDraw && shadowDraw == other.shadowDraw &&
            shadowMeshEntry == other.shadowMeshEntry && gradientDraw == other.gradientDraw && maskDraw == other.maskDraw &&
            (colorMatrixDraw == other.colorMatrixDraw ||
                (colorMatrixDraw && other.colorMatrixDraw && *colorMatrixDraw == *other.colorMatrixDraw));
    }
};

/// Whether an entry draws edge antialiasing on any edge (`RenderContent::edgeCoverage`).
inline bool hasEdgeCoverage(const std::array<float, 4> &coverage) {
    return coverage[0] >= 0 || coverage[1] >= 0 || coverage[2] >= 0 || coverage[3] >= 0;
}

/// Whether an entry's `Plain` instances write alpha 1 at every fragment: the plain fragments return
/// `color * opacity` with no coverage term, so this holds when the source's alpha and the opacity
/// are 1 as the instance data carries them (as floats) and the mode is source-over. A texture
/// vouches for its texels only through `opaqueSurface`.
inline bool compositeEntryIsOpaque(const RenderContent &content) {
    return !content.colorMatrixDraw && !content.maskDraw && compositeSourceIsOpaque(content, content.samplesOpaqueSurface());
}

/// One instance of a composite draw: an entry and the part of it the instance draws.
struct CompositeDrawItem {
    std::shared_ptr<RenderContent> content;
    CompositeInstance instance;

    const RenderContent *operator->() const { return content.get(); }
};

/// One instanced draw of a run: its key and its instances in draw order.
struct CompositeBatch {
    CompositeBatchKey key;
    std::vector<CompositeDrawItem> items;
};

/// The composite draws one flush of a draw list adds to its pass, and the placement they are drawn
/// with. Its batches are `batchCount` consecutive entries from `firstBatch` of the batch storage the
/// run was taken into (`FrameDescription::compositeBatches` for a recorded pass), so a frame's runs
/// share one array whose capacity serves the next frame. A backend prepares its draw from the run when
/// the run is recorded, reading the entries then.
struct CompositeRun {
    size_t firstBatch = 0;
    size_t batchCount = 0;
    /// The list's translation in points, the target's pixels per point, the target's extent in
    /// pixels the clip space is computed against, and the origin of a group surface the list draws
    /// into (the destination pixel at its texel (0, 0)).
    Point translation;
    double renderScale = 1;
    Size targetPixelSize;
    double surfaceOriginX = 0;
    double surfaceOriginY = 0;
    /// The scissor the run restores: the whole target texture.
    uint32_t scissorWidth = 0;
    uint32_t scissorHeight = 0;
    /// Entries of the run split into pieces, and entries drawn from their color.
    size_t splitEntries = 0;
    size_t solidEntries = 0;
};

/// The batches of `run` in `storage`, the batch storage it was taken into.
inline std::span<const CompositeBatch> compositeRunBatches(const std::vector<CompositeBatch> &storage, const CompositeRun &run) {
    return std::span<const CompositeBatch>(storage.data() + run.firstBatch, run.batchCount);
}

} // namespace ipr::rendering
