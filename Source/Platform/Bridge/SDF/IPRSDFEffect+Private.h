//
//  Created by ktiays on 2026/10/6.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#import "include/IPRSDFEffect.h"
#include "Scene/SDFEffect.h"

NS_ASSUME_NONNULL_BEGIN

@interface IPRSDFEffect () {
@package
    /// The effect's parameters; the alternative is the one of the concrete class.
    ipr::SDFEffect _cppEffect;
}

/// A new object of the class matching `effect`'s alternative, holding its parameters.
+ (IPRSDFEffect *)_effectWithCppEffect:(const ipr::SDFEffect &)effect;
- (instancetype)_initWithCppEffect:(ipr::SDFEffect)effect NS_DESIGNATED_INITIALIZER;
- (const ipr::SDFEffect &)_cppEffect;

@end

NS_ASSUME_NONNULL_END
