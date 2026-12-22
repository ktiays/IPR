//
//  Created by ktiays on 2026/2/3.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "include/IPRGlassBackgroundFilter.h"
#import "Bridge/Filters/IPRBuiltInFilter+Private.h"
#import "Bridge/IPRLayer+Private.h"
#import "Bridge/IPRValueBridge.h"
#include "Scene/GlassBackgroundFilter.h"

@implementation IPRGlassBackgroundFilter {
    IPRSDFLayer *_shapeBridge;
}

- (instancetype)init {
    return [self _initWithCppFilter:std::make_shared<ipr::GlassBackgroundFilter>()];
}

- (ipr::GlassBackgroundFilter &)_glass {
    return static_cast<ipr::GlassBackgroundFilter &>([self _model]);
}

- (IPRSDFLayer *)shape {
    const auto shape = [self _glass].shape();
    if (!shape) {
        _shapeBridge = nil;
    } else if ([_shapeBridge _cppLayer] != shape) {
        _shapeBridge = (IPRSDFLayer *)[IPRLayer _bridgeForCppLayer:shape];
    }
    return _shapeBridge;
}

- (void)setShape:(IPRSDFLayer *)value {
    if ([self _glass].setShape(value ? std::dynamic_pointer_cast<ipr::SDFLayer>([value _cppLayer]) : nullptr)) {
        _shapeBridge = value;
    }
}

- (IPRGlassHighlightResponse)keyFillHighlight {
    return ipr::bridge::objcConfiguration([self _glass].keyFillHighlight());
}

- (void)setKeyFillHighlight:(IPRGlassHighlightResponse)value {
    [self _glass].setKeyFillHighlight(ipr::bridge::cppConfiguration(value));
}

- (IPRGlassInnerRefraction)innerRefraction {
    return ipr::bridge::objcConfiguration([self _glass].innerRefraction());
}

- (void)setInnerRefraction:(IPRGlassInnerRefraction)value {
    [self _glass].setInnerRefraction(ipr::bridge::cppConfiguration(value));
}

- (IPRGlassOuterRefraction)outerRefraction {
    return ipr::bridge::objcConfiguration([self _glass].outerRefraction());
}

- (void)setOuterRefraction:(IPRGlassOuterRefraction)value {
    [self _glass].setOuterRefraction(ipr::bridge::cppConfiguration(value));
}

- (IPRGlassBlur)blur {
    return ipr::bridge::objcConfiguration([self _glass].blur());
}

- (void)setBlur:(IPRGlassBlur)value {
    [self _glass].setBlur(ipr::bridge::cppConfiguration(value));
}

- (IPRGlassBlurFill)blurFill {
    return ipr::bridge::objcConfiguration([self _glass].blurFill());
}

- (void)setBlurFill:(IPRGlassBlurFill)value {
    [self _glass].setBlurFill(ipr::bridge::cppConfiguration(value));
}

- (IPRGlassRingShadow)ringShadow {
    return ipr::bridge::objcConfiguration([self _glass].ringShadow());
}

- (void)setRingShadow:(IPRGlassRingShadow)value {
    [self _glass].setRingShadow(ipr::bridge::cppConfiguration(value));
}

- (IPRGlassDropShadow)dropShadow {
    return ipr::bridge::objcConfiguration([self _glass].dropShadow());
}

- (void)setDropShadow:(IPRGlassDropShadow)value {
    [self _glass].setDropShadow(ipr::bridge::cppConfiguration(value));
}

- (IPRGlassFace)face {
    return ipr::bridge::objcConfiguration([self _glass].face());
}

- (void)setFace:(IPRGlassFace)value {
    [self _glass].setFace(ipr::bridge::cppConfiguration(value));
}

- (IPRGlassBleed)bleed {
    return ipr::bridge::objcConfiguration([self _glass].bleed());
}

- (void)setBleed:(IPRGlassBleed)value {
    [self _glass].setBleed(ipr::bridge::cppConfiguration(value));
}

- (IPRGlassVisualization)visualization {
    return static_cast<IPRGlassVisualization>([self _glass].visualization());
}

- (void)setVisualization:(IPRGlassVisualization)value {
    [self _glass].setVisualization(static_cast<ipr::GlassVisualization>(value));
}

@end
