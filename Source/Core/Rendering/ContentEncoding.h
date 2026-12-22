//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#include <cstdint>

namespace ipr {

/// What a texture region holds.
enum class RenderContentKind : uint8_t {
    /// Premultiplied color.
    Color = 0,
    Field = 1,
};

/// What travels with every texture region: its kind, and whether a field holds no element.
struct ContentEncoding {
    RenderContentKind kind;
    /// True when the field contains no element at all (still a typed field).
    bool empty;
};

/// The encoding used for plain color regions.
static inline ContentEncoding colorEncoding(void) {
    return {RenderContentKind::Color, false};
}

/// The encoding of a field region.
static inline ContentEncoding fieldEncoding(bool empty = false) {
    return {RenderContentKind::Field, empty};
}

} // namespace ipr
