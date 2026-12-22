//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#import "include/IPRBuiltInFilter.h"
#include "Scene/Filter.h"
#include <memory>

NS_ASSUME_NONNULL_BEGIN

@interface IPRBuiltInFilter ()

/// Wraps `filter`, registers the wrapper for `ipr::bridge::filterBridge` and relays the model's
/// change notifications. Subclasses pass their concrete model.
- (instancetype)_initWithCppFilter:(std::shared_ptr<ipr::Filter>)filter NS_DESIGNATED_INITIALIZER;
- (std::shared_ptr<ipr::Filter>)_cppFilter;
/// The model the wrapper owns; subclasses cast it to their concrete type.
- (ipr::Filter &)_model;

@end

NS_ASSUME_NONNULL_END
