//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#import "include/IPRFilter.h"
#include "Scene/Filter.h"

namespace ipr::bridge {
/// The Core model of an Objective-C filter: a built-in filter's own model, otherwise a new
/// forwarding model over the external object.
std::shared_ptr<ipr::Filter> filter(id<IPRFilter> value);
/// The Objective-C object of a Core filter: the external object it forwards to, the live wrapper
/// of a built-in model, or a new wrapper; nil for a model with no Objective-C class.
id<IPRFilter> filterBridge(std::shared_ptr<ipr::Filter> value);
/// YES for the exact classes of the filters the engine ships; a subclass is an external filter.
bool isBuiltInFilter(id<IPRFilter> value);
void registerFilterBridge(id<IPRFilter> bridge, const ipr::Filter *value);
void unregisterFilterBridge(const ipr::Filter *value, id bridge);
} // namespace ipr::bridge
