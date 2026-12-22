//
//  Created by ktiays on 2026/9/6.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "include/IPRFilter.h"
#include "Metal/Filters/FilterInputs.h"
#import "Bridge/IPRContentEncodingBridge.h"

NS_ASSUME_NONNULL_BEGIN

@interface IPRFilterInputs () {
@package
    ipr::metal::FilterInputs _cppInputs;
}

- (ipr::metal::FilterInputs &)_cppFilterInputs;
- (instancetype)initWithResult:(IPRLayerRenderContent *)result;
- (void)_setSource:(IPRLayerRenderContent *)source forLayer:(IPRLayer *)layer;

@end

// An external filter's result keeps the texture it returned; the renderer registers it as a
// surface when the filter pass hands it back (`AppleFilterPass`).
@interface IPRFilterOutput () {
@package
    id<MTLTexture> _texture;
    ipr::ContentEncoding _encoding;
}
@end

NS_ASSUME_NONNULL_END
