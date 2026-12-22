//
//  Created by ktiays on 2026/11/8.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/CompositeDraw.h"
#include "Rendering/DrawBatcher.h"

namespace ipr::rendering {

/// The Core batcher over composite instances, keyed by texture, sampling, variant and effect.
class CompositeBatcher : public DrawBatcher<CompositeDrawItem, CompositeBatchKey> {
public:
    /// `renderScale` is the target's pixels per point; `variants` false draws every entry as one
    /// general instance.
    explicit CompositeBatcher(double renderScale = 1, bool variants = true)
        : renderScale_(renderScale), variants_(variants) {}

    /// Appends an entry: its instances (one, or the pieces of a split) with their variants, each
    /// covering its part of the frame.
    void append(const std::shared_ptr<RenderContent> &content);

    /// Moves the batches to the end of `storage`, records where they are and the entry counts in
    /// `run`, and starts empty.
    void takeRun(CompositeRun &run, std::vector<CompositeBatch> &storage);

private:
    using Base = DrawBatcher<CompositeDrawItem, CompositeBatchKey>;

    double renderScale_;
    bool variants_;
    size_t splitEntries_ = 0;
    size_t solidEntries_ = 0;
    std::vector<CompositeInstance> instances_;
};

} // namespace ipr::rendering
