//
//  Created by ktiays on 2026/9/22.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#import "IPRBuiltInFilter.h"

NS_ASSUME_NONNULL_BEGIN

/// Compensates the lower copy of two identical images composed with
/// source-over. For premultiplied RGBA C and alpha a, outputs C * (1 - amount)
/// / (1 - amount * a). The upper copy uses ordinary opacity = amount. Their
/// overlap retains the original RGBA. Values above 1 - 0.5 / 255 (after float
/// conversion) produce transparent output. Accepts color input
/// only, preserves its extent, and works in the stored RGB working space.
NS_SWIFT_NAME(OpacityPairFilter)
@interface IPROpacityPairFilter : IPRBuiltInFilter

- (instancetype)init;

/// Default: 0 (identity). Finite values clamp to [0, 1]; non-finite assignments
/// are ignored.
@property(nonatomic, assign) CGFloat amount;

@end

NS_ASSUME_NONNULL_END
