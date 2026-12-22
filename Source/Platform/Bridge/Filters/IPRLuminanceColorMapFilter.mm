//
//  Created by ktiays on 2026/11/15.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "include/IPRLuminanceColorMapFilter.h"
#import "Bridge/Contents/IPRAppleImageSource.h"
#import "Bridge/Filters/IPRBuiltInFilter+Private.h"
#import "Bridge/IPRValueBridge.h"
#include "Scene/LuminanceColorMapFilter.h"

@implementation IPRLuminanceColorMapFilter

- (instancetype)init {
    return [self _initWithCppFilter:std::make_shared<ipr::LuminanceColorMapFilter>()];
}

- (ipr::LuminanceColorMapFilter &)_luminanceColorMap {
    return static_cast<ipr::LuminanceColorMapFilter &>([self _model]);
}

- (CGImageRef _Nullable)colorMap {
    const auto source = std::dynamic_pointer_cast<const ipr::bridge::AppleImageSource>([self _luminanceColorMap].colorMap());
    return source ? source->image() : nullptr;
}

- (void)setColorMap:(CGImageRef _Nullable)colorMap {
    [self _luminanceColorMap].setColorMap(colorMap ? std::make_shared<ipr::bridge::AppleImageSource>(colorMap) : nullptr);
}

- (CGFloat)amount {
    return [self _luminanceColorMap].amount();
}

- (void)setAmount:(CGFloat)value {
    [self _luminanceColorMap].setAmount(value);
}

- (CGFloat)overlayOpacity {
    return [self _luminanceColorMap].overlayOpacity();
}

- (void)setOverlayOpacity:(CGFloat)value {
    [self _luminanceColorMap].setOverlayOpacity(value);
}

- (CGFloat)addWhite {
    return [self _luminanceColorMap].addWhite();
}

- (void)setAddWhite:(CGFloat)value {
    [self _luminanceColorMap].setAddWhite(value);
}

- (IPRColor)addColor {
    return ipr::bridge::objcColor([self _luminanceColorMap].addColor().value_or(ipr::Color{}));
}

- (void)setAddColor:(IPRColor)value {
    [self _luminanceColorMap].setAddColor(ipr::bridge::cppColor(value));
}

- (BOOL)usesAddColor {
    return [self _luminanceColorMap].addColor().has_value();
}

- (void)setUsesAddColor:(BOOL)usesAddColor {
    if (!usesAddColor) {
        [self _luminanceColorMap].setAddColor(std::nullopt);
    } else if (![self _luminanceColorMap].addColor().has_value()) {
        [self _luminanceColorMap].setAddColor(ipr::Color{});
    }
}

@end
