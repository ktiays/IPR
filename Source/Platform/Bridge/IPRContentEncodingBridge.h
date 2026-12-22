//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#import "include/IPRContentEncoding.h"
#include "Rendering/ContentEncoding.h"

namespace ipr::bridge {

static_assert(static_cast<unsigned>(RenderContentKind::Color) == IPRRenderContentKindColor);
static_assert(static_cast<unsigned>(RenderContentKind::Field) == IPRRenderContentKindField);

inline ContentEncoding cppEncoding(IPRContentEncoding value) {
    return {static_cast<RenderContentKind>(value.kind), value.empty};
}

inline IPRContentEncoding objcEncoding(ContentEncoding value) {
    return {static_cast<IPRRenderContentKind>(value.kind), value.empty};
}

} // namespace ipr::bridge
