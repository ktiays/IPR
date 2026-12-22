//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "include/IPRMultiplyColorFilter.h"
#import "Bridge/Filters/IPRBuiltInFilter+Private.h"
#import "Bridge/IPRValueBridge.h"
#include "Scene/MultiplyColorFilter.h"

@implementation IPRMultiplyColorFilter

- (instancetype)init {
    return [self _initWithCppFilter:std::make_shared<ipr::MultiplyColorFilter>()];
}

- (ipr::MultiplyColorFilter &)_multiply {
    return static_cast<ipr::MultiplyColorFilter &>([self _model]);
}

- (IPRColor)color {
    return ipr::bridge::objcColor([self _multiply].color());
}

- (void)setColor:(IPRColor)value {
    [self _multiply].setColor(ipr::bridge::cppColor(value));
}

@end
