//
//  Created by ktiays on 2026/10/7.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Metal/Shadow/ShadowMaskTexture.h"

namespace ipr::metal {

id<MTLTexture> createMaskTexture(id<MTLDevice> device, const std::vector<uint8_t> &pixels, int width, int height) {
    if (!device || width <= 0 || height <= 0 || pixels.size() != size_t(width) * size_t(height)) {
        return nil;
    }
    MTLTextureDescriptor *descriptor =
        [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatR8Unorm
                                                           width:width
                                                          height:height
                                                       mipmapped:NO];
    descriptor.storageMode = MTLStorageModeShared;
    descriptor.usage = MTLTextureUsageShaderRead;
    id<MTLTexture> texture = [device newTextureWithDescriptor:descriptor];
    if (texture) {
        [texture replaceRegion:MTLRegionMake2D(0, 0, width, height)
                   mipmapLevel:0
                     withBytes:pixels.data()
                   bytesPerRow:width];
    }
    return texture;
}

} // namespace ipr::metal
