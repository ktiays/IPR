//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/RectGeometry.h"
#include "RTree/RTree.h"
#include <deque>
#include <optional>
#include <utility>
#include <vector>

namespace ipr::rendering {

/// Batches a draw list into instanced draws while preserving painter's order.
///
/// Items arrive in painter's order. Each batch is one instanced draw with a single state key (for
/// the Metal renderer: texture and sampler); instances inside a batch are drawn in append order,
/// and the GPU blends them in that order, so items in one batch may overlap freely. An item joins
/// the nearest earlier batch with its key, but only if it overlaps nothing in the batches it would
/// be drawn before: walking back from the last batch, a batch with a foreign key that contains an
/// overlapping item stops the walk and the item opens a new batch at the end. Each batch keeps an
/// R-tree of its rects so that test is one spatial query. The look-back is capped; the cap only
/// forfeits merges.
template <class Item, class Key>
class DrawBatcher {
public:
    struct Batch {
        Key key;
        /// Indices into `items` of the rects with extent.
        RTree<size_t, double, 2> tree;
        /// Union of the rects with extent; a cheap reject before the tree query.
        std::optional<Rect> bounds;
        std::vector<Item> items;
        std::vector<Rect> rects;
    };

    static constexpr size_t kMaxLookBack = 16;

    /// Appends `item`, drawn with `key`, covering `rect` in the list's space.
    void append(const Item &item, const Key &key, Rect rect) {
        rect = standardized(rect);
        const bool extent = hasExtent(rect);
        size_t visited = 0;
        for (auto it = batches_.rbegin(); it != batches_.rend() && visited < kMaxLookBack; ++it, ++visited) {
            Batch &batch = *it;
            if (batch.key == key) {
                push(batch, item, rect, extent);
                return;
            }
            if (extent && overlapsBatch(batch, rect)) {
                break;
            }
        }
        batches_.emplace_back();
        batches_.back().key = key;
        push(batches_.back(), item, rect, extent);
    }

    /// Batches in draw order.
    const std::deque<Batch> &batches() const { return batches_; }

    /// A backdrop can execute before pending composites only when its complete
    /// pixel-aligned read domain is independent of every queued write.
    bool requiresFlushForRead(Rect region, double margin, double scale) const {
        const auto read = captureReadBounds(region, margin, scale);
        if (!read) {
            return true;
        }
        for (const auto &batch : batches_) {
            if (overlapsBatch(batch, *read)) {
                return true;
            }
        }
        return false;
    }

    void reset() { batches_.clear(); }

    /// Hands each batch's key and items to `take` in draw order, as rvalues, and starts empty.
    template <class Take>
    void takeBatches(Take take) {
        for (Batch &batch : batches_) {
            take(std::move(batch.key), std::move(batch.items));
        }
        batches_.clear();
    }

private:
    static void bounds(const Rect &rect, double *minOut, double *maxOut) {
        minOut[0] = rect.origin.x;
        minOut[1] = rect.origin.y;
        maxOut[0] = rect.origin.x + rect.size.width;
        maxOut[1] = rect.origin.y + rect.size.height;
    }

    static void push(Batch &batch, const Item &item, const Rect &rect, bool extent) {
        const size_t index = batch.items.size();
        batch.items.push_back(item);
        batch.rects.push_back(rect);
        if (extent) {
            double minBounds[2], maxBounds[2];
            bounds(rect, minBounds, maxBounds);
            batch.tree.Insert(minBounds, maxBounds, index);
            batch.bounds = united(batch.bounds, rect);
        }
    }

    static bool overlapsBatch(const Batch &batch, const Rect &rect) {
        if (!batch.bounds || !overlaps(rect, *batch.bounds)) {
            return false;
        }
        double minBounds[2], maxBounds[2];
        bounds(rect, minBounds, maxBounds);
        bool found = false;
        batch.tree.Search(minBounds, maxBounds, [&](const size_t &index) {
            if (overlaps(rect, batch.rects[index])) {
                found = true;
                return false;
            }
            return true;
        });
        return found;
    }

    std::deque<Batch> batches_;
};

} // namespace ipr::rendering
