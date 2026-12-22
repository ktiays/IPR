//
//  Created by ktiays on 2026/9/15.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "include/IPRDisplacementMapFilter.h"
#import "Bridge/Filters/IPRBuiltInFilter+Private.h"
#import "Bridge/IPRLayer+Private.h"
#include "Scene/DisplacementMapFilter.h"

@implementation IPRDisplacementMapFilter {
    IPRLayer *_mapBridge;
}

- (instancetype)init {
    return [self _initWithCppFilter:std::make_shared<ipr::DisplacementMapFilter>()];
}

- (ipr::DisplacementMapFilter &)_displacement {
    return static_cast<ipr::DisplacementMapFilter &>([self _model]);
}

- (CGFloat)amount {
    return [self _displacement].amount();
}

- (void)setAmount:(CGFloat)value {
    [self _displacement].setAmount(value);
}

- (CGPoint)offset {
    const auto offset = [self _displacement].offset();
    return CGPointMake(offset.x, offset.y);
}

- (void)setOffset:(CGPoint)value {
    [self _displacement].setOffset({value.x, value.y});
}

- (IPRLayer *)map {
    const auto map = [self _displacement].map();
    if (!map) {
        _mapBridge = nil;
    } else if ([_mapBridge _cppLayer] != map) {
        _mapBridge = [IPRLayer _bridgeForCppLayer:map];
    }
    return _mapBridge;
}

- (void)setMap:(IPRLayer *)value {
    if ([self _displacement].setMap(value ? [value _cppLayer] : nullptr)) {
        _mapBridge = value;
    }
}

@end
