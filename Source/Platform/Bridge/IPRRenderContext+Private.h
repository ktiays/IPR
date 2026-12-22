//
//  Created by ktiays on 2025/11/8.
//  Copyright (c) 2025 ktiays. All rights reserved.
//

#include <memory>
#include "Metal/RenderContext.h"

#import "include/IPRRenderContext.h"


NS_ASSUME_NONNULL_BEGIN

@interface IPRRenderContext ()
/// A wrapper holding a copy of `context`; callbacks read their result back through `_cppRenderContext`.
+ (instancetype)_contextWithCppContext:(const ipr::metal::RenderContext &)context;
- (ipr::metal::RenderContext &)_cppRenderContext;

@end

NS_ASSUME_NONNULL_END
