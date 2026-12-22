//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "include/IPRAlphaThresholdFilter.h"
#import "Bridge/Filters/IPRBuiltInFilter+Private.h"
#import "Bridge/IPRValueBridge.h"
#include "Scene/AlphaThresholdFilter.h"

@implementation IPRAlphaThresholdFilter

- (instancetype)init {
    return [self _initWithCppFilter:std::make_shared<ipr::AlphaThresholdFilter>()];
}

- (ipr::AlphaThresholdFilter &)_threshold {
    return static_cast<ipr::AlphaThresholdFilter &>([self _model]);
}

- (CGFloat)amount {
    return [self _threshold].amount();
}

- (void)setAmount:(CGFloat)value {
    [self _threshold].setAmount(value);
}

- (IPRColor)color {
    return ipr::bridge::objcColor([self _threshold].color());
}

- (void)setColor:(IPRColor)value {
    [self _threshold].setColor(ipr::bridge::cppColor(value));
}

@end
