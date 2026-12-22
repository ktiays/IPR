//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "include/IPRColorBrightnessFilter.h"
#import "Bridge/Filters/IPRBuiltInFilter+Private.h"
#include "Scene/ColorBrightnessFilter.h"

@implementation IPRColorBrightnessFilter

- (instancetype)init {
    return [self _initWithCppFilter:std::make_shared<ipr::ColorBrightnessFilter>()];
}

- (ipr::ColorBrightnessFilter &)_brightness {
    return static_cast<ipr::ColorBrightnessFilter &>([self _model]);
}

- (CGFloat)amount {
    return [self _brightness].amount();
}

- (void)setAmount:(CGFloat)value {
    [self _brightness].setAmount(value);
}

@end
