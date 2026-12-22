//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "include/IPRAlphaSmoothThresholdFilter.h"
#import "Bridge/Filters/IPRBuiltInFilter+Private.h"
#import "Bridge/IPRValueBridge.h"
#include "Scene/AlphaSmoothThresholdFilter.h"

@implementation IPRAlphaSmoothThresholdFilter

- (instancetype)init {
    return [self _initWithCppFilter:std::make_shared<ipr::AlphaSmoothThresholdFilter>()];
}

- (ipr::AlphaSmoothThresholdFilter &)_threshold {
    return static_cast<ipr::AlphaSmoothThresholdFilter &>([self _model]);
}

- (CGFloat)start {
    return [self _threshold].start();
}

- (void)setStart:(CGFloat)value {
    [self _threshold].setStart(value);
}

- (CGFloat)end {
    return [self _threshold].end();
}

- (void)setEnd:(CGFloat)value {
    [self _threshold].setEnd(value);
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
