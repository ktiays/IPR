//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "include/IPRColorAddFilter.h"
#import "Bridge/Filters/IPRBuiltInFilter+Private.h"
#import "Bridge/IPRValueBridge.h"
#include "Scene/ColorAddFilter.h"

@implementation IPRColorAddFilter

- (instancetype)init {
    return [self _initWithCppFilter:std::make_shared<ipr::ColorAddFilter>()];
}

- (ipr::ColorAddFilter &)_colorAdd {
    return static_cast<ipr::ColorAddFilter &>([self _model]);
}

- (IPRColor)color {
    return ipr::bridge::objcColor([self _colorAdd].color());
}

- (void)setColor:(IPRColor)value {
    [self _colorAdd].setColor(ipr::bridge::cppColor(value));
}

@end
