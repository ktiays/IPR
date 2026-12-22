//
//  Created by ktiays on 2026/9/22.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "include/IPROpacityPairFilter.h"
#import "Bridge/Filters/IPRBuiltInFilter+Private.h"
#include "Scene/OpacityPairFilter.h"

@implementation IPROpacityPairFilter

- (instancetype)init {
    return [self _initWithCppFilter:std::make_shared<ipr::OpacityPairFilter>()];
}

- (ipr::OpacityPairFilter &)_opacityPair {
    return static_cast<ipr::OpacityPairFilter &>([self _model]);
}

- (CGFloat)amount {
    return [self _opacityPair].amount();
}

- (void)setAmount:(CGFloat)value {
    [self _opacityPair].setAmount(value);
}

@end
