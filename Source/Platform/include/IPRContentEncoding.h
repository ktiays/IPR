//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#include <stdint.h>
#include <stdbool.h>
#import "IPRAPIAttributes.h"

#ifdef __cplusplus
extern "C" {
#endif

/// What a texture region holds.
typedef enum IPR_OPEN_ENUM IPR_SWIFT_NAME(RenderContentKind) IPRRenderContentKind : uint8_t {
    /// Premultiplied color.
    IPRRenderContentKindColor = 0,
    /// The signed distance field of an `IPRSDFLayer`: RGBA16Float texels of (distance in the SDF
    /// layer's points, the unit gradient in its orientation, 1 where an element wrote and 0
    /// elsewhere).
    IPRRenderContentKindField = 1,
} IPRRenderContentKind;

/// What travels with every texture region: its kind, and whether a field holds no element.
typedef struct {
    IPRRenderContentKind kind;
    /// YES when the field contains no element at all (still a typed field). Unused for color.
    bool empty;
} IPRContentEncoding IPR_SWIFT_NAME(ContentEncoding);

/// The encoding of a plain color region.
static inline IPRContentEncoding IPRContentEncodingMakeColor(void) IPR_SWIFT_NAME(ContentEncoding.color()) {
    IPRContentEncoding encoding = {IPRRenderContentKindColor, false};
    return encoding;
}

/// The encoding of a field region; `empty` when it holds no element.
static inline IPRContentEncoding IPRContentEncodingMakeField(bool empty) IPR_SWIFT_NAME(ContentEncoding.field(empty:)) {
    IPRContentEncoding encoding = {IPRRenderContentKindField, empty};
    return encoding;
}

#ifdef __cplusplus
}
#endif
