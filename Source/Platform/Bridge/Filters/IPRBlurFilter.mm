//
//  Created by ktiays on 2026/9/7.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "include/IPRBlurFilter.h"
#import "Bridge/Filters/IPRBuiltInFilter+Private.h"
#include "Scene/BlurFilter.h"

@implementation IPRBlurFilter

- (instancetype)init {
    return [self _initWithCppFilter:std::make_shared<ipr::BlurFilter>()];
}

- (ipr::BlurFilter &)_blur {
    return static_cast<ipr::BlurFilter &>([self _model]);
}

- (CGFloat)radius {
    return [self _blur].radius();
}

- (void)setRadius:(CGFloat)radius {
    [self _blur].setRadius(radius);
}

- (CGRect)inputBounds {
    const auto bounds = [self _blur].inputBounds();
    return bounds ? CGRectMake(bounds->origin.x, bounds->origin.y, bounds->size.width, bounds->size.height) : CGRectNull;
}

- (void)setInputBounds:(CGRect)inputBounds {
    if (CGRectIsNull(inputBounds)) {
        [self _blur].setInputBounds(std::nullopt);
        return;
    }
    [self _blur].setInputBounds(ipr::Rect(inputBounds.origin.x, inputBounds.origin.y, inputBounds.size.width,
        inputBounds.size.height));
}

- (BOOL)hardEdges {
    return [self _blur].hardEdges();
}

- (void)setHardEdges:(BOOL)hardEdges {
    [self _blur].setHardEdges(hardEdges);
}

- (BOOL)normalizesEdges {
    return [self _blur].normalizesEdges();
}

- (void)setNormalizesEdges:(BOOL)normalizesEdges {
    [self _blur].setNormalizesEdges(normalizesEdges);
}

- (IPRBlurQuality)quality {
    switch ([self _blur].quality()) {
    case ipr::BlurQuality::Low:
        return IPRBlurQualityLow;
    case ipr::BlurQuality::High:
        return IPRBlurQualityHigh;
    case ipr::BlurQuality::Default:
        return IPRBlurQualityDefault;
    }
    return IPRBlurQualityDefault;
}

- (void)setQuality:(IPRBlurQuality)quality {
    [self _blur].setQuality(quality == IPRBlurQualityLow    ? ipr::BlurQuality::Low
                            : quality == IPRBlurQualityHigh ? ipr::BlurQuality::High
                                                            : ipr::BlurQuality::Default);
}

- (IPRBlurIntermediateBitDepth)intermediateBitDepth {
    switch ([self _blur].intermediateBitDepth()) {
    case ipr::BlurIntermediateBitDepth::Medium:
        return IPRBlurIntermediateBitDepthMedium;
    case ipr::BlurIntermediateBitDepth::High:
        return IPRBlurIntermediateBitDepthHigh;
    case ipr::BlurIntermediateBitDepth::Default:
        return IPRBlurIntermediateBitDepthDefault;
    }
    return IPRBlurIntermediateBitDepthDefault;
}

- (void)setIntermediateBitDepth:(IPRBlurIntermediateBitDepth)intermediateBitDepth {
    [self _blur].setIntermediateBitDepth(
        intermediateBitDepth == IPRBlurIntermediateBitDepthMedium  ? ipr::BlurIntermediateBitDepth::Medium
        : intermediateBitDepth == IPRBlurIntermediateBitDepthHigh ? ipr::BlurIntermediateBitDepth::High
                                                                   : ipr::BlurIntermediateBitDepth::Default);
}

@end
