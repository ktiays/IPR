//
//  Created by ktiays on 2026/9/18.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/RectGeometry.h"
#include <span>
#include <cstddef>
#include <vector>

namespace ipr::rendering {

/// Nodes are execution instances, not model identities. Each list contains the inputs that
/// must complete before that instance. Declaration order breaks ties deterministically.
struct RenderDependencies {
    std::vector<std::vector<size_t>> inputs;
};

struct DependencyOrder {
    std::vector<size_t> executionOrder;
    std::vector<bool> failed;
    /// Each cycle includes its first node again as its final entry, for diagnostics.
    std::vector<std::vector<size_t>> cycles;
};

/// Target access for one compositor entry. Unknown or context-dependent work is a barrier.
struct CompositeAccess {
    Rect write;
    std::optional<Rect> read;
    bool barrier = false;
};

inline constexpr size_t kMaxCompositeAccesses = 256;

/// Group independent stages without changing overlapping read/write ordering.
/// Require at least two captures per dependency level on average to amortize regrouping.
/// An empty result means unchanged declaration order. Lists above 256 entries return empty
/// to bound per-frame analysis cost; callers keep normal painter-order optimizations.
std::vector<size_t> orderCompositeAccesses(std::span<const CompositeAccess> accesses);

/// Reject cycles and their dependent outputs without suppressing independent branches.
/// Invalid input indices fail their consumer. No GPU work occurs during ordering.
DependencyOrder orderRenderDependencies(const RenderDependencies &dependencies);

} // namespace ipr::rendering
