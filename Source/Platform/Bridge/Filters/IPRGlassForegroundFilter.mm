//
//  Created by ktiays on 2026/9/19.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "include/IPRGlassForegroundFilter.h"
#import "Bridge/Filters/IPRBuiltInFilter+Private.h"
#import "Bridge/IPRLayer+Private.h"
#include "Scene/GlassForegroundFilter.h"

@implementation IPRGlassForegroundFilter {
    IPRSDFLayer *_shapeBridge;
}
- (instancetype)init {
    return [self _initWithCppFilter:std::make_shared<ipr::GlassForegroundFilter>()];
}
- (ipr::GlassForegroundFilter &)_foreground {
    return static_cast<ipr::GlassForegroundFilter &>([self _model]);
}
- (IPRSDFLayer *)shape {
    const auto shape = [self _foreground].shape();
    if (!shape) {
        _shapeBridge = nil;
    } else if ([_shapeBridge _cppLayer] != shape) {
        _shapeBridge = (IPRSDFLayer *)[IPRLayer _bridgeForCppLayer:shape];
    }
    return _shapeBridge;
}
- (void)setShape:(IPRSDFLayer *)value {
    if ([self _foreground].setShape(value ? std::dynamic_pointer_cast<ipr::SDFLayer>([value _cppLayer]) : nullptr)) {
        _shapeBridge = value;
    }
}
- (CGFloat)aberrationAmount {
    return [self _foreground].aberrationAmount();
}
- (void)setAberrationAmount:(CGFloat)value {
    [self _foreground].setAberrationAmount(value);
}
- (CGFloat)aberrationHeight {
    return [self _foreground].aberrationHeight();
}
- (void)setAberrationHeight:(CGFloat)value {
    [self _foreground].setAberrationHeight(value);
}
- (CGFloat)aberrationOffset {
    return [self _foreground].aberrationOffset();
}
- (void)setAberrationOffset:(CGFloat)value {
    [self _foreground].setAberrationOffset(value);
}
- (CGFloat)aberrationAngle {
    return [self _foreground].aberrationAngle();
}
- (void)setAberrationAngle:(CGFloat)value {
    [self _foreground].setAberrationAngle(value);
}
- (CGFloat)refractionAmount {
    return [self _foreground].refractionAmount();
}
- (void)setRefractionAmount:(CGFloat)value {
    [self _foreground].setRefractionAmount(value);
}
- (CGFloat)refractionHeight {
    return [self _foreground].refractionHeight();
}
- (void)setRefractionHeight:(CGFloat)value {
    [self _foreground].setRefractionHeight(value);
}
- (CGFloat)refractionOffset {
    return [self _foreground].refractionOffset();
}
- (void)setRefractionOffset:(CGFloat)value {
    [self _foreground].setRefractionOffset(value);
}
- (CGFloat)refractionAngle {
    return [self _foreground].refractionAngle();
}
- (void)setRefractionAngle:(CGFloat)value {
    [self _foreground].setRefractionAngle(value);
}
- (CGFloat)edgeStart {
    return [self _foreground].edgeStart();
}
- (void)setEdgeStart:(CGFloat)value {
    [self _foreground].setEdgeStart(value);
}
- (CGFloat)edgeEnd {
    return [self _foreground].edgeEnd();
}
- (void)setEdgeEnd:(CGFloat)value {
    [self _foreground].setEdgeEnd(value);
}
- (CGFloat)edgeOpacityStart {
    return [self _foreground].edgeOpacityStart();
}
- (void)setEdgeOpacityStart:(CGFloat)value {
    [self _foreground].setEdgeOpacityStart(value);
}
- (CGFloat)edgeOpacityEnd {
    return [self _foreground].edgeOpacityEnd();
}
- (void)setEdgeOpacityEnd:(CGFloat)value {
    [self _foreground].setEdgeOpacityEnd(value);
}
@end
