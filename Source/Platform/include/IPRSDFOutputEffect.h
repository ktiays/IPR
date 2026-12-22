//
//  Created by ktiays on 2026/10/6.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#import <CoreGraphics/CoreGraphics.h>
#import "IPRSDFEffect.h"

NS_ASSUME_NONNULL_BEGIN

/// Exposes the SDF field as content for filters that bind the layer as a source. The effect draws no color.
NS_SWIFT_NAME(SDFOutputEffect)
@interface IPRSDFOutputEffect : IPRSDFEffect

- (instancetype)init;

/// The smallest distance the field keeps, in the SDF layer's points. Default: -10000.
@property (nonatomic) CGFloat minimum;

/// The largest distance the field keeps, in the SDF layer's points. Default: 100.
@property (nonatomic) CGFloat maximum;

@end

NS_ASSUME_NONNULL_END
