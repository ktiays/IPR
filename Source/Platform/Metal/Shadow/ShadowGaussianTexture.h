//
//  Created by ktiays on 2026/10/7.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#import <Metal/Metal.h>

namespace ipr::metal {

id<MTLTexture> createShadowGaussianTexture(id<MTLDevice> device);

} // namespace ipr::metal
