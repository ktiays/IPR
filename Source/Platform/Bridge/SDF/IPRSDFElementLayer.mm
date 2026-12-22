//
//  Created by ktiays on 2026/10/6.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "include/IPRSDFElementLayer.h"
#import "Bridge/IPRLayer+Private.h"
#include "Scene/SDFElementLayer.h"

static_assert(static_cast<NSInteger>(ipr::SDFElementOperation::Union) == IPRSDFElementOperationUnion);
static_assert(static_cast<NSInteger>(ipr::SDFElementOperation::Subtraction) == IPRSDFElementOperationSubtraction);

@implementation IPRSDFElementLayer

- (instancetype)init {
    return [self _initWithCppLayer:std::make_shared<ipr::SDFElementLayer>()];
}

- (ipr::SDFElementLayer &)_element {
    return *static_cast<ipr::SDFElementLayer *>(_coreLayer.get());
}

- (IPRSDFElementOperation)operation {
    return static_cast<IPRSDFElementOperation>([self _element].operation());
}

- (void)setOperation:(IPRSDFElementOperation)operation {
    if (operation != IPRSDFElementOperationUnion && operation != IPRSDFElementOperationSubtraction) {
        [NSException raise:NSInvalidArgumentException format:@"Unknown SDF element operation: %ld", (long)operation];
        return;
    }
    [self _element].setOperation(static_cast<ipr::SDFElementOperation>(operation));
}

- (CGFloat)gradientOvalization {
    return [self _element].gradientOvalization();
}

- (void)setGradientOvalization:(CGFloat)gradientOvalization {
    [self _element].setGradientOvalization(gradientOvalization);
}

- (BOOL)hitTestsAsFill {
    return [self _element].hitTestsAsFill();
}

- (void)setHitTestsAsFill:(BOOL)hitTestsAsFill {
    [self _element].setHitTestsAsFill(hitTestsAsFill);
}

@end
