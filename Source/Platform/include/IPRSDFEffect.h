//
//  Created by ktiays on 2026/10/6.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

/// Selects what an IPRSDFLayer draws from its field. The concrete effects visualize the field,
/// expose it as an output, displace samples, or light the contour. Layers copy the effect on
/// assignment. Reassign it to apply subsequent changes. Equality compares class and parameters.
NS_SWIFT_NAME(SDFEffect)
@interface IPRSDFEffect : NSObject <NSCopying>

/// Unavailable: the concrete classes provide the initializers.
- (instancetype)init NS_UNAVAILABLE;

@end

NS_ASSUME_NONNULL_END
