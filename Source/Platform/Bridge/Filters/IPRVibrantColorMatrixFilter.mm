//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "include/IPRVibrantColorMatrixFilter.h"
#import "Bridge/Filters/IPRBuiltInFilter+Private.h"
#import "Bridge/IPRValueBridge.h"
#include "Scene/VibrantColorMatrixFilter.h"

@implementation IPRVibrantColorMatrixFilter

- (instancetype)init {
    return [self _initWithCppFilter:std::make_shared<ipr::VibrantColorMatrixFilter>()];
}

- (ipr::VibrantColorMatrixFilter &)_vibrant {
    return static_cast<ipr::VibrantColorMatrixFilter &>([self _model]);
}

- (IPRColorMatrix)colorMatrix {
    return ipr::bridge::objcColorMatrix([self _vibrant].colorMatrix());
}

- (void)setColorMatrix:(IPRColorMatrix)value {
    [self _vibrant].setColorMatrix(ipr::bridge::cppColorMatrix(value));
}

- (CGFloat)clampLimit {
    return [self _vibrant].clampLimit();
}

- (void)setClampLimit:(CGFloat)value {
    [self _vibrant].setClampLimit(value);
}

- (BOOL)preservesHue {
    return [self _vibrant].preservesHue();
}

- (void)setPreservesHue:(BOOL)value {
    [self _vibrant].setPreservesHue(value);
}

- (BOOL)backdropAware {
    return [self _vibrant].backdropAware();
}

- (void)setBackdropAware:(BOOL)value {
    [self _vibrant].setBackdropAware(value);
}

@end
