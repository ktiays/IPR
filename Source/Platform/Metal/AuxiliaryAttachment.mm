//
//  Created by ktiays on 2026/10/10.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Metal/AuxiliaryAttachment.h"
#import <TargetConditionals.h>
#include <map>
#include <utility>

namespace ipr::metal {

MTLPixelFormat auxiliaryAttachmentFormat(id<MTLDevice> device) {
    #if TARGET_OS_SIMULATOR
    (void)device;
    return MTLPixelFormatInvalid;
    #else
    return device && [device supportsFamily:MTLGPUFamilyApple1] ? MTLPixelFormatRGBA16Float : MTLPixelFormatInvalid;
    #endif
}

void declareAuxiliaryAttachment(MTLRenderPipelineDescriptor *descriptor, id<MTLDevice> device) {
    const MTLPixelFormat format = auxiliaryAttachmentFormat(device);
    MTLRenderPipelineColorAttachmentDescriptor *attachment = descriptor.colorAttachments[1];
    if (format == MTLPixelFormatInvalid || attachment.pixelFormat != MTLPixelFormatInvalid) {
        return;
    }
    attachment.pixelFormat = format;
    attachment.writeMask = MTLColorWriteMaskNone;
}

void attachAuxiliaryAttachment(MTLRenderPassDescriptor *pass) {
    MTLRenderPassColorAttachmentDescriptor *auxiliary = pass.colorAttachments[1];
    auxiliary.texture = nil;
    id<MTLTexture> target = pass.colorAttachments[0].texture;
    const MTLPixelFormat format = auxiliaryAttachmentFormat(target.device);
    if (!target || format == MTLPixelFormatInvalid) {
        return;
    }
    // Memoryless textures hold no memory; one per size serves every pass of that size. Encoding
    // is single-threaded.
    static std::map<std::pair<NSUInteger, NSUInteger>, id<MTLTexture>> textures;
    const auto key = std::make_pair(target.width, target.height);
    auto found = textures.find(key);
    if (found == textures.end() || found->second.device != target.device) {
        if (textures.size() >= 256) {
            textures.clear();
        }
        MTLTextureDescriptor *descriptor = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format
                                                                                              width:target.width
                                                                                             height:target.height
                                                                                          mipmapped:NO];
        descriptor.storageMode = MTLStorageModeMemoryless;
        descriptor.usage = MTLTextureUsageRenderTarget;
        id<MTLTexture> texture = [target.device newTextureWithDescriptor:descriptor];
        if (!texture) {
            return;
        }
        found = textures.insert_or_assign(key, texture).first;
    }
    auxiliary.texture = found->second;
    auxiliary.loadAction = MTLLoadActionDontCare;
    auxiliary.storeAction = MTLStoreActionDontCare;
}

} // namespace ipr::metal
