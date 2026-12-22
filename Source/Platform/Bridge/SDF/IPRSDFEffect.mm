//
//  Created by ktiays on 2026/10/6.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "Bridge/SDF/IPRSDFEffect+Private.h"
#import "include/IPRSDFVisualizationEffect.h"
#import "include/IPRSDFOutputEffect.h"
#import "include/IPRSDFGlassDisplacementEffect.h"
#import "include/IPRSDFKeyFillHighlightEffect.h"

@implementation IPRSDFEffect

+ (IPRSDFEffect *)_effectWithCppEffect:(const ipr::SDFEffect &)effect {
    Class type = std::visit(
        [](const auto &value) -> Class {
            using Value = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<Value, ipr::SDFOutputEffect>) {
                return IPRSDFOutputEffect.class;
            } else if constexpr (std::is_same_v<Value, ipr::SDFGlassDisplacementEffect>) {
                return IPRSDFGlassDisplacementEffect.class;
            } else if constexpr (std::is_same_v<Value, ipr::SDFKeyFillHighlightEffect>) {
                return IPRSDFKeyFillHighlightEffect.class;
            } else {
                return IPRSDFVisualizationEffect.class;
            }
        },
        effect
    );
    return [(IPRSDFEffect *)[type alloc] _initWithCppEffect:effect];
}

- (instancetype)_initWithCppEffect:(ipr::SDFEffect)effect {
    self = [super init];
    if (self) {
        _cppEffect = std::move(effect);
    }
    return self;
}

- (const ipr::SDFEffect &)_cppEffect {
    return _cppEffect;
}

- (id)copyWithZone:(NSZone *)zone {
    return [(IPRSDFEffect *)[[self class] allocWithZone:zone] _initWithCppEffect:_cppEffect];
}

- (BOOL)isEqual:(id)object {
    if (self == object) {
        return YES;
    }
    if (![object isKindOfClass:IPRSDFEffect.class] || [object class] != [self class]) {
        return NO;
    }
    return _cppEffect == ((IPRSDFEffect *)object)->_cppEffect;
}

- (NSUInteger)hash {
    return [self class].hash ^ _cppEffect.index();
}

@end
