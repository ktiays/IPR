//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "include/IPRColorMatrixFilter.h"
#import "Bridge/Filters/IPRBuiltInFilter+Private.h"
#import "Bridge/IPRValueBridge.h"
#include "Scene/ColorMatrixFilter.h"

const IPRColorMatrix IPRColorMatrixIdentity = {
    1, 0, 0, 0, 0,
    0, 1, 0, 0, 0,
    0, 0, 1, 0, 0,
    0, 0, 0, 1, 0,
};

IPRColorMatrix IPRColorMatrixSaturation(float amount) {
    return ipr::bridge::objcColorMatrix(ipr::ColorMatrix::saturation(amount));
}

IPRColorMatrix IPRColorMatrixContrast(float amount) {
    return ipr::bridge::objcColorMatrix(ipr::ColorMatrix::contrast(amount));
}

@implementation IPRColorMatrixFilter

- (instancetype)init {
    return [self _initWithCppFilter:std::make_shared<ipr::ColorMatrixFilter>()];
}

- (ipr::ColorMatrixFilter &)_colorMatrixFilter {
    return static_cast<ipr::ColorMatrixFilter &>([self _model]);
}

- (IPRColorMatrix)colorMatrix {
    return ipr::bridge::objcColorMatrix([self _colorMatrixFilter].colorMatrix());
}

- (void)setColorMatrix:(IPRColorMatrix)value {
    [self _colorMatrixFilter].setColorMatrix(ipr::bridge::cppColorMatrix(value));
}

- (BOOL)premultipliedValues {
    return [self _colorMatrixFilter].premultipliedValues();
}

- (void)setPremultipliedValues:(BOOL)value {
    [self _colorMatrixFilter].setPremultipliedValues(value);
}

@end
