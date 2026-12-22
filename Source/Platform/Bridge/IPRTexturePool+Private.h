//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#import "include/IPRTexturePool.h"

@interface IPRTexturePool ()
/// Transfer a checked-out texture to a persistent owner. It will not be reused by endFrame.
- (BOOL)_removeTextureForPersistentUse:(id<MTLTexture>)texture;
@end
