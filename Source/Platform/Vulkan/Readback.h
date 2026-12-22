//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Vulkan/Device.h"
#include "Vulkan/Image.h"
#include <cstdint>
#include <vector>

namespace ipr::vulkan {

/// Synchronously copies level 0 of `image` into tightly packed host bytes (`width * height * bytesPerPixel`).
bool readImage(Device &device, Image &image, std::vector<uint8_t> &outBytes);

/// Synchronously copies level 0 of an 8-bit normalized `image` (`BGRA8` or `RGBA8`) into `outRGBA` as RGBA8.
bool readImageRGBA8(Device &device, Image &image, std::vector<uint8_t> &outRGBA);

} // namespace ipr::vulkan
