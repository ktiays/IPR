//
//  Created by ktiays on 2026/11/14.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "include/IPRGradientLayer.h"
#import "Bridge/IPRLayer+Private.h"
#import "Bridge/IPRValueBridge.h"
#include "Scene/GradientLayer.h"

static_assert(static_cast<NSInteger>(ipr::GradientType::Axial) == IPRGradientLayerTypeAxial);
static_assert(static_cast<NSInteger>(ipr::GradientType::Radial) == IPRGradientLayerTypeRadial);
static_assert(static_cast<NSInteger>(ipr::GradientType::Conic) == IPRGradientLayerTypeConic);

@implementation IPRGradientLayer

- (instancetype)init {
    return [self _initWithCppLayer:std::make_shared<ipr::GradientLayer>()];
}

- (ipr::GradientLayer &)_gradient {
    return *static_cast<ipr::GradientLayer *>(_coreLayer.get());
}

- (IPRGradientLayerType)type {
    return static_cast<IPRGradientLayerType>([self _gradient].type());
}

- (void)setType:(IPRGradientLayerType)type {
    if (type < IPRGradientLayerTypeAxial || type > IPRGradientLayerTypeConic) {
        [NSException raise:NSInvalidArgumentException format:@"unknown gradient type %ld", (long)type];
    }
    [self _gradient].setType(static_cast<ipr::GradientType>(type));
}

- (NSUInteger)colorCount {
    return [self _gradient].colors().size();
}

- (IPRColor)colorAtIndex:(NSUInteger)index {
    const auto &colors = [self _gradient].colors();
    if (index >= colors.size()) {
        [NSException raise:NSRangeException format:@"color index %lu beyond %lu colors", (unsigned long)index,
            (unsigned long)colors.size()];
    }
    return ipr::bridge::objcColor(colors[index]);
}

- (void)setColors:(const IPRColor *)colors count:(NSUInteger)count {
    std::vector<ipr::Color> values;
    values.reserve(count);
    for (NSUInteger index = 0; colors && index < count; ++index) {
        values.push_back(ipr::bridge::cppColor(colors[index]));
    }
    [self _gradient].setColors(std::move(values));
}

- (NSArray<NSNumber *> *)locations {
    const auto &locations = [self _gradient].locations();
    if (!locations) {
        return nil;
    }
    NSMutableArray<NSNumber *> *array = [NSMutableArray arrayWithCapacity:locations->size()];
    for (const double location : *locations) {
        [array addObject:@(location)];
    }
    return array;
}

- (void)setLocations:(NSArray<NSNumber *> *)locations {
    if (!locations) {
        [self _gradient].setLocations(std::nullopt);
        return;
    }
    std::vector<double> values;
    values.reserve(locations.count);
    for (NSNumber *location in locations) {
        values.push_back(location.doubleValue);
    }
    [self _gradient].setLocations(std::move(values));
}

- (NSArray<NSNumber *> *)interpolations {
    const auto &interpolations = [self _gradient].interpolations();
    if (!interpolations) {
        return nil;
    }
    NSMutableArray<NSNumber *> *array = [NSMutableArray arrayWithCapacity:4 * interpolations->size()];
    for (const auto &curve : *interpolations) {
        for (const double value : curve) {
            [array addObject:@(value)];
        }
    }
    return array;
}

- (void)setInterpolations:(NSArray<NSNumber *> *)interpolations {
    if (!interpolations) {
        [self _gradient].setInterpolations(std::nullopt);
        return;
    }
    std::vector<ipr::GradientInterpolation> curves;
    for (NSUInteger index = 0; index + 4 <= interpolations.count; index += 4) {
        curves.push_back({interpolations[index].doubleValue, interpolations[index + 1].doubleValue,
            interpolations[index + 2].doubleValue, interpolations[index + 3].doubleValue});
    }
    [self _gradient].setInterpolations(std::move(curves));
}

- (CGPoint)startPoint {
    const auto point = [self _gradient].startPoint();
    return CGPointMake(point.x, point.y);
}

- (void)setStartPoint:(CGPoint)point {
    [self _gradient].setStartPoint({point.x, point.y});
}

- (CGPoint)endPoint {
    const auto point = [self _gradient].endPoint();
    return CGPointMake(point.x, point.y);
}

- (void)setEndPoint:(CGPoint)point {
    [self _gradient].setEndPoint({point.x, point.y});
}

- (BOOL)isPremultiplied {
    return [self _gradient].premultiplied();
}

- (void)setPremultiplied:(BOOL)premultiplied {
    [self _gradient].setPremultiplied(premultiplied);
}

- (float)noiseScale {
    return [self _gradient].noiseScale();
}

- (void)setNoiseScale:(float)scale {
    [self _gradient].setNoiseScale(scale);
}

@end
