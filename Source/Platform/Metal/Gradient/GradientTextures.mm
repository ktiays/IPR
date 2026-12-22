//
//  Created by ktiays on 2026/11/14.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Metal/Gradient/GradientTextures.h"

namespace ipr::metal {

namespace {

id<MTLTexture> createSampledTexture(
    id<MTLDevice> device,
    MTLPixelFormat format,
    NSUInteger width,
    NSUInteger height,
    const void *bytes,
    NSUInteger bytesPerRow
) {
    if (!device) {
        return nil;
    }
    MTLTextureDescriptor *descriptor =
        [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format width:width height:height mipmapped:NO];
    descriptor.storageMode = MTLStorageModeShared;
    descriptor.usage = MTLTextureUsageShaderRead;
    id<MTLTexture> texture = [device newTextureWithDescriptor:descriptor];
    if (texture) {
        [texture replaceRegion:MTLRegionMake2D(0, 0, width, height) mipmapLevel:0 withBytes:bytes bytesPerRow:bytesPerRow];
    }
    return texture;
}

} // namespace

id<MTLTexture> createGradientColorMapTexture(id<MTLDevice> device, const ipr::rendering::GradientColorMap &map) {
    using ipr::rendering::kGradientColorMapWidth;
    return createSampledTexture(device, MTLPixelFormatRGBA16Float, kGradientColorMapWidth, 1, map.texels.data(),
        kGradientColorMapWidth * 4 * sizeof(uint16_t));
}

id<MTLTexture> createColorMapTexture(id<MTLDevice> device, uint32_t width, uint32_t height, std::span<const uint8_t> pixels) {
    if (width == 0 || height == 0) {
        return nil;
    }
    const size_t rowBytes = static_cast<size_t>(width) * 4;
    if (pixels.size() < rowBytes * static_cast<size_t>(height)) {
        return nil;
    }
    return createSampledTexture(device, MTLPixelFormatBGRA8Unorm, width, height, pixels.data(), rowBytes);
}

id<MTLTexture> createGradientNoiseTexture(id<MTLDevice> device) {
    using ipr::rendering::kGradientNoiseWidth;
    const auto &noise = ipr::rendering::gradientNoiseTexels();
    return createSampledTexture(device, MTLPixelFormatBGRA8Unorm, kGradientNoiseWidth, kGradientNoiseWidth,
        noise.data(), kGradientNoiseWidth * 4);
}

} // namespace ipr::metal
