//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#include "Metal/Contents/ContentRasterizer.h"
#include <memory>

namespace ipr::metal {

/// Creates the rasterizer that executes one model content type.
struct ContentRasterizerFactory {
    bool (*matches)(const ipr::LayerContent &content);
    std::shared_ptr<ContentRasterizer> (*create)(const std::shared_ptr<ipr::LayerContent> &content);
    /// Whether the rasterizers read only the content they are created for, a render copy a
    /// commit updates, and no state another thread changes (a drawing callback reading the
    /// application's state does not). Built-in rows do; a render thread uses no other factory
    /// (`FrozenInput.h`).
    bool frozenInput = false;
};

template <typename Model>
bool matchesContent(const ipr::LayerContent &content) {
    return dynamic_cast<const Model *>(&content) != nullptr;
}

/// A new rasterizer for `content`: a built-in content's rasterizer, one from a registered factory,
/// or a rasterizer that reports the content as unsupported and never draws. Null for null content.
/// The renderer caches the rasterizer for the model's lifetime.
std::shared_ptr<ContentRasterizer> rasterizerForContent(const std::shared_ptr<ipr::LayerContent> &content);

/// Adds a factory for a model type the built-in table does not know. Registered factories follow
/// the built-in rows. Any thread.
void registerContentRasterizerFactory(ContentRasterizerFactory factory);

/// Whether every registered factory declares `frozenInput`.
bool registeredContentRasterizerFactoriesAcceptFrozenInput();

} // namespace ipr::metal
