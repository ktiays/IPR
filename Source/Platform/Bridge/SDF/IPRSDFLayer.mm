//
//  Created by ktiays on 2026/1/30.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "include/IPRSDFLayer.h"
#import "Bridge/IPRLayer+Private.h"
#import "Bridge/SDF/IPRSDFEffect+Private.h"
#include "Scene/SDFLayer.h"

@implementation IPRSDFLayer

- (instancetype)init {
    return [self _initWithCppLayer:std::make_shared<ipr::SDFLayer>()];
}

- (ipr::SDFLayer &)_field {
    return *static_cast<ipr::SDFLayer *>(_coreLayer.get());
}

- (CGFloat)smoothness {
    return [self _field].smoothness();
}

- (void)setSmoothness:(CGFloat)smoothness {
    [self _field].setSmoothness(smoothness);
}

- (CGFloat)gaussianRadius {
    return [self _field].gaussianRadius();
}

- (void)setGaussianRadius:(CGFloat)gaussianRadius {
    [self _field].setGaussianRadius(gaussianRadius);
}

- (CGFloat)effectOffset {
    return [self _field].effectOffset();
}

- (void)setEffectOffset:(CGFloat)effectOffset {
    [self _field].setEffectOffset(effectOffset);
}

- (IPRSDFEffect *)effect {
    return [IPRSDFEffect _effectWithCppEffect:[self _field].effect()];
}

- (void)setEffect:(IPRSDFEffect *)effect {
    [self _field].setEffect(effect ? [effect _cppEffect] : ipr::SDFEffect{ipr::SDFVisualizationEffect{}});
}

@end
