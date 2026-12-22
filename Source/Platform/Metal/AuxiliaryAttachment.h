//
//  Created by ktiays on 2026/10/10.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#import <Metal/Metal.h>

namespace ipr::metal {

MTLPixelFormat auxiliaryAttachmentFormat(id<MTLDevice> device);

/// Declares the auxiliary attachment on `descriptor`, unwritten, unless the descriptor already
/// declares attachment 1 itself.
void declareAuxiliaryAttachment(MTLRenderPipelineDescriptor *descriptor, id<MTLDevice> device);

/// Attaches a memoryless auxiliary texture of the pass's size to `pass`, neither loaded nor
/// stored; clears attachment 1 where the device has none.
void attachAuxiliaryAttachment(MTLRenderPassDescriptor *pass);

} // namespace ipr::metal
