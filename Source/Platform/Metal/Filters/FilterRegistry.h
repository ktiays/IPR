//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#include "Metal/Filters/FilterPass.h"
#include <memory>

namespace ipr::metal {

/// Creates the pass that executes one model filter type.
struct FilterPassFactory {
    bool (*matches)(const ipr::Filter &filter);
    std::unique_ptr<FilterPass> (*create)(const ipr::Filter &filter);
    /// Whether the passes read only the filter they are created for, a render copy a commit
    /// updates, and no state another thread changes. Built-in rows do; a render thread uses no
    /// other factory (`FrozenInput.h`).
    bool frozenInput = false;
};

template <typename Model>
bool matchesFilter(const ipr::Filter &filter) {
    return dynamic_cast<const Model *>(&filter) != nullptr;
}

/// A new pass for `filter`: a built-in filter's pass, or one from a registered factory. Null when
/// no factory accepts the filter. The renderer caches the pass for the model's lifetime.
std::unique_ptr<FilterPass> filterPassForFilter(const ipr::Filter &filter);

/// Adds a factory for a model type the built-in table does not know: the Objective-C bridge's
/// external filters, or a native client's own filters. Registered factories follow the built-in rows.
/// Any thread.
void registerFilterPassFactory(FilterPassFactory factory);

/// Whether every registered factory declares `frozenInput`.
bool registeredFilterPassFactoriesAcceptFrozenInput();

} // namespace ipr::metal
