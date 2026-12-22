//
//  Created by ktiays on 2026/10/7.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#import <Metal/Metal.h>
#include <cstdint>
#include <vector>

namespace ipr::metal {

/// A shared, shader-read R8Unorm texture of `width` x `height` holding `pixels` (top-down bytes): a
/// path shadow's mask as Core computes it (`rendering::blurredPathShadowMask`). Nil when the extent does
/// not match the bytes or the texture cannot be allocated.
id<MTLTexture> createMaskTexture(id<MTLDevice> device, const std::vector<uint8_t> &pixels, int width, int height);

} // namespace ipr::metal
