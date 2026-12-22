//
//  Created by ktiays on 2026/11/8.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/CompositeBatcher.h"
#include "Rendering/Shadow/ShadowDraw.h"

namespace ipr::rendering {

void CompositeBatcher::append(const std::shared_ptr<RenderContent> &content) {
    instances_.clear();
    appendCompositeInstances(
        {content->frame.size, &content->roundedClips, hasEdgeCoverage(content->edgeCoverage), renderScale_},
        variants_ && !content->sdfEffect && !content->shadowDraw && !content->colorMatrixDraw && !content->gradientDraw &&
            !content->maskDraw,
        instances_
    );
    const bool solid = content->solidColor.has_value();
    const bool opaqueEntry = compositeEntryIsOpaque(*content);
    const Rect frame = standardized(content->frame);
    for (const auto &instance : instances_) {
        const auto &piece = instance.piece;
        const Rect covered{frame.origin.x + piece[0] * frame.size.width, frame.origin.y + piece[1] * frame.size.height,
            (piece[2] - piece[0]) * frame.size.width, (piece[3] - piece[1]) * frame.size.height};
        CompositeBatchKey key;
        if (!solid && content->surface) {
            key.texture = content->surface->backendObject();
        }
        key.mipmapped = !solid && content->mipmapped;
        key.compositingMode = content->compositingMode;
        key.minificationFilter = content->minificationFilter;
        key.magnificationFilter = content->magnificationFilter;
        key.variant = instance.variant;
        key.solid = solid;
        key.opaque = opaqueEntry && instance.variant == CompositeVariant::Plain;
        key.sdfEffectDraw = content->sdfEffectDraw;
        key.shadowDraw = content->shadowDraw;
        key.shadowMeshEntry = content->shadowDraw && content->shadowDraw->drawsMesh() ? content.get() : nullptr;
        key.colorMatrixDraw = content->colorMatrixDraw;
        key.gradientDraw = content->gradientDraw;
        key.maskDraw = content->maskDraw;
        Base::append(CompositeDrawItem{content, instance}, key, covered);
    }
    splitEntries_ += instances_.size() > 1 ? 1 : 0;
    solidEntries_ += solid ? 1 : 0;
}

void CompositeBatcher::takeRun(CompositeRun &run, std::vector<CompositeBatch> &storage) {
    run.firstBatch = storage.size();
    run.batchCount = batches().size();
    takeBatches([&](CompositeBatchKey &&key, std::vector<CompositeDrawItem> &&items) {
        storage.push_back(CompositeBatch{std::move(key), std::move(items)});
    });
    run.splitEntries += splitEntries_;
    run.solidEntries += solidEntries_;
    splitEntries_ = 0;
    solidEntries_ = 0;
}

} // namespace ipr::rendering
