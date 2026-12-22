//
//  Created by ktiays on 2026/11/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "include/IPRLuminanceCurveMapFilter.h"
#import "Bridge/Filters/IPRBuiltInFilter+Private.h"
#include "Scene/LuminanceCurveMapFilter.h"

@implementation IPRLuminanceCurveMapFilter

- (instancetype)init {
    return [self _initWithCppFilter:std::make_shared<ipr::LuminanceCurveMapFilter>()];
}

- (ipr::LuminanceCurveMapFilter &)_luminanceCurveMap {
    return static_cast<ipr::LuminanceCurveMapFilter &>([self _model]);
}

- (NSArray<NSNumber *> *)values {
    const auto &v = [self _luminanceCurveMap].values();
    return @[@(v[0]), @(v[1]), @(v[2]), @(v[3])];
}

- (void)setValues:(NSArray<NSNumber *> *)values {
    if (values.count != 4) {
        return;
    }
    [self _luminanceCurveMap].setValues({
        values[0].doubleValue,
        values[1].doubleValue,
        values[2].doubleValue,
        values[3].doubleValue,
    });
}

- (CGFloat)amount {
    return [self _luminanceCurveMap].amount();
}

- (void)setAmount:(CGFloat)value {
    [self _luminanceCurveMap].setAmount(value);
}

@end
