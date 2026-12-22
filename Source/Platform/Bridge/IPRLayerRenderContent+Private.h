//
//  Created by ktiays on 2025/11/8.
//  Copyright (c) 2025 ktiays. All rights reserved.
//

#include <simd/simd.h>
#include "Metal/RenderContent.h"
#import "Bridge/IPRContentEncodingBridge.h"

#import "include/IPRLayerRenderContent.h"
#import "include/IPRLayer.h"
#import "Bridge/IPRRenderState.h"

NS_ASSUME_NONNULL_BEGIN

/// A render content expressed for a filter pass: frame in target pixels, source rects in source
/// texels, and the source-to-target pixel scale per axis. Both `framePixel*` and `sourcePixel*`
/// shrink by the same factor under clip cropping, so the scale is invariant under cropping and
/// independent of texture allocation sizes.
using IPRSubcontentRegion = ipr::metal::SubcontentRegion;

@interface IPRLayerRenderContent () {
@package
    std::shared_ptr<ipr::metal::RenderContent> _cppContent;
}

- (instancetype)_initWithCppContent:(std::shared_ptr<ipr::metal::RenderContent>)content;
- (void)_setLayer:(IPRLayer *)layer;
- (std::shared_ptr<ipr::metal::RenderContent>)_cppRenderContent;
- (IPRSubcontentRegion)regionWithRenderScale:(CGFloat)renderScale;

@end

NS_ASSUME_NONNULL_END
