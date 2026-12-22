//
//  Created by ktiays on 2026/9/7.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "include/IPRPath.h"

#include "Path/PathGeometry.h"
#include "Path/Path.h"
#include "Path/PathStroke.h"
#include "Path/PathTopology.h"

NS_ASSUME_NONNULL_BEGIN

@interface IPRPath ()

+ (instancetype)_pathWithCppPath:(ipr::Path)path;
+ (instancetype)_pathWithData:(const ipr::path::Data &)data;

/// The verb and point storage.
- (const ipr::path::Data &)_data;

@end

@interface IPRPathStrokeStyle ()

- (ipr::path::StrokeStyle)_style;

@end

/// Conversions.
static inline ipr::path::FillRule IPRFillRuleFromPublic(IPRPathFillRule rule) {
    return rule == IPRPathFillRuleEvenOdd ? ipr::path::FillRule::EvenOdd : ipr::path::FillRule::NonZero;
}

NS_ASSUME_NONNULL_END
