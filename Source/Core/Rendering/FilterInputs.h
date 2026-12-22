//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/RenderContent.h"
#include <memory>
#include <unordered_map>

namespace ipr::rendering {

/// What one filter application reads: the chain's current value and the entries of the source layers
/// its filter names, placed in the chain's space.
struct FilterInputs {
    std::shared_ptr<RenderContent> result;
    // Owning keys preserve source identity for the duration of a filter application.
    std::unordered_map<std::shared_ptr<Layer>, std::shared_ptr<RenderContent>> sources;
    /// The rendered subtree of a layer that draws a vibrant colour matrix over its coverage, placed
    /// in the filter's target: the source whose alpha scales the mapped backdrop.
    std::shared_ptr<RenderContent> coverage;
    /// Valid domain of `result` in the chain's points when smaller than an expanded offscreen
    /// raster. None where `result`'s frame is its domain (such as a backdrop buffer).
    std::optional<Rect> domain;

    void setSource(std::shared_ptr<RenderContent> source, std::shared_ptr<Layer> layer) {
        if (!source) {
            sources.erase(layer);
            return;
        }
        sources[std::move(layer)] = std::move(source);
    }

    std::shared_ptr<RenderContent> sourceForLayer(const std::shared_ptr<Layer> &layer) const {
        const auto found = sources.find(layer);
        return found == sources.end() ? nullptr : found->second;
    }
};

/// A filter's result: the surface it produced (a surface of its input when it passes the input
/// through) and its encoding.
struct FilterOutput {
    SurfaceRef surface;
    ipr::ContentEncoding encoding = ipr::colorEncoding();
    /// The producer wrote transparent black outside the logical drawable, including allocation padding.
    bool hasClearPadding = false;
};

} // namespace ipr::rendering
