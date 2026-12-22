//
//  Created by ktiays on 2026/10/6.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "include/IPRSDFKeyFillHighlightEffect.h"
#import "Bridge/SDF/IPRSDFEffect+Private.h"
#import "Bridge/IPRValueBridge.h"

@implementation IPRSDFKeyFillHighlightEffect

- (instancetype)init {
    return [self _initWithCppEffect:ipr::SDFKeyFillHighlightEffect{}];
}

- (ipr::SDFKeyFillHighlightEffect &)_highlight {
    return std::get<ipr::SDFKeyFillHighlightEffect>(_cppEffect);
}

- (IPRColor)keyColor {
    return ipr::bridge::objcColor([self _highlight].keyColor);
}

- (void)setKeyColor:(IPRColor)value {
    [self _highlight].keyColor = ipr::bridge::cppColor(value);
}

- (IPRColor)fillColor {
    return ipr::bridge::objcColor([self _highlight].fillColor);
}

- (void)setFillColor:(IPRColor)value {
    [self _highlight].fillColor = ipr::bridge::cppColor(value);
}

- (CGFloat)keyHeightScale {
    return [self _highlight].keyHeightScale;
}

- (void)setKeyHeightScale:(CGFloat)value {
    [self _highlight].keyHeightScale = value;
}

- (CGFloat)keyHeightOffset {
    return [self _highlight].keyHeightOffset;
}

- (void)setKeyHeightOffset:(CGFloat)value {
    [self _highlight].keyHeightOffset = value;
}

- (CGFloat)keySpreadScale {
    return [self _highlight].keySpreadScale;
}

- (void)setKeySpreadScale:(CGFloat)value {
    [self _highlight].keySpreadScale = value;
}

- (CGFloat)keySpreadOffset {
    return [self _highlight].keySpreadOffset;
}

- (void)setKeySpreadOffset:(CGFloat)value {
    [self _highlight].keySpreadOffset = value;
}

- (CGFloat)fillHeightScale {
    return [self _highlight].fillHeightScale;
}

- (void)setFillHeightScale:(CGFloat)value {
    [self _highlight].fillHeightScale = value;
}

- (CGFloat)fillHeightOffset {
    return [self _highlight].fillHeightOffset;
}

- (void)setFillHeightOffset:(CGFloat)value {
    [self _highlight].fillHeightOffset = value;
}

- (CGFloat)fillSpreadScale {
    return [self _highlight].fillSpreadScale;
}

- (void)setFillSpreadScale:(CGFloat)value {
    [self _highlight].fillSpreadScale = value;
}

- (CGFloat)fillSpreadOffset {
    return [self _highlight].fillSpreadOffset;
}

- (void)setFillSpreadOffset:(CGFloat)value {
    [self _highlight].fillSpreadOffset = value;
}

- (CGFloat)keyHeight {
    return [self _highlight].keyHeight;
}

- (void)setKeyHeight:(CGFloat)value {
    [self _highlight].keyHeight = value;
}

- (CGFloat)keyAngle {
    return [self _highlight].keyAngle;
}

- (void)setKeyAngle:(CGFloat)value {
    [self _highlight].keyAngle = value;
}

- (CGFloat)keySpread {
    return [self _highlight].keySpread;
}

- (void)setKeySpread:(CGFloat)value {
    [self _highlight].keySpread = value;
}

- (CGFloat)keyAmount {
    return [self _highlight].keyAmount;
}

- (void)setKeyAmount:(CGFloat)value {
    [self _highlight].keyAmount = value;
}

- (CGFloat)fillHeight {
    return [self _highlight].fillHeight;
}

- (void)setFillHeight:(CGFloat)value {
    [self _highlight].fillHeight = value;
}

- (CGFloat)fillAngle {
    return [self _highlight].fillAngle;
}

- (void)setFillAngle:(CGFloat)value {
    [self _highlight].fillAngle = value;
}

- (CGFloat)fillSpread {
    return [self _highlight].fillSpread;
}

- (void)setFillSpread:(CGFloat)value {
    [self _highlight].fillSpread = value;
}

- (CGFloat)fillAmount {
    return [self _highlight].fillAmount;
}

- (void)setFillAmount:(CGFloat)value {
    [self _highlight].fillAmount = value;
}

- (CGFloat)diffuseHeightScale {
    return [self _highlight].diffuseHeightScale;
}

- (void)setDiffuseHeightScale:(CGFloat)value {
    [self _highlight].diffuseHeightScale = value;
}

- (CGFloat)diffuseAmountScale {
    return [self _highlight].diffuseAmountScale;
}

- (void)setDiffuseAmountScale:(CGFloat)value {
    [self _highlight].diffuseAmountScale = value;
}

- (CGFloat)diffuseSpreadScale {
    return [self _highlight].diffuseSpreadScale;
}

- (void)setDiffuseSpreadScale:(CGFloat)value {
    [self _highlight].diffuseSpreadScale = value;
}

- (CGFloat)curvature {
    return [self _highlight].curvature;
}

- (void)setCurvature:(CGFloat)value {
    [self _highlight].curvature = value;
}

- (BOOL)isGlobal {
    return [self _highlight].global;
}

- (void)setGlobal:(BOOL)value {
    [self _highlight].global = value;
}

@end
