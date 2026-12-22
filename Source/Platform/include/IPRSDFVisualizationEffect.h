//
//  Created by ktiays on 2026/10/6.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#import "IPRSDFEffect.h"

NS_ASSUME_NONNULL_BEGIN

/// Draws the field as a contour diagram. This is the default SDF effect.
NS_SWIFT_NAME(SDFVisualizationEffect)
@interface IPRSDFVisualizationEffect : IPRSDFEffect

- (instancetype)init;

@end

NS_ASSUME_NONNULL_END
