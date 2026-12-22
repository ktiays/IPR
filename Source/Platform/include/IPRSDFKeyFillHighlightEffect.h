//
//  Created by ktiays on 2026/10/6.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#import <CoreGraphics/CoreGraphics.h>
#import "IPRColor.h"
#import "IPRSDFEffect.h"

NS_ASSUME_NONNULL_BEGIN

/// Lights the field contour with a key light, a fill light, and a diffuse lobe.
/// Effective height is height × heightScale + heightOffset. Effective spread is
/// spread × spreadScale + spreadOffset. Angles are in radians.
NS_SWIFT_NAME(SDFKeyFillHighlightEffect)
@interface IPRSDFKeyFillHighlightEffect : IPRSDFEffect

- (instancetype)init;

/// The key light's color (straight alpha). Default: opaque white.
@property (nonatomic) IPRColor keyColor;
/// Default: 1.
@property (nonatomic) CGFloat keyHeightScale;
/// Default: 0.
@property (nonatomic) CGFloat keyHeightOffset;
/// Default: 1.
@property (nonatomic) CGFloat keySpreadScale;
/// Default: 0.
@property (nonatomic) CGFloat keySpreadOffset;

/// The fill light's color (straight alpha). Default: opaque white.
@property (nonatomic) IPRColor fillColor;
/// Default: 1.
@property (nonatomic) CGFloat fillHeightScale;
/// Default: 0.
@property (nonatomic) CGFloat fillHeightOffset;
/// Default: 1.
@property (nonatomic) CGFloat fillSpreadScale;
/// Default: 0.
@property (nonatomic) CGFloat fillSpreadOffset;

/// Default: 20.
@property (nonatomic) CGFloat keyHeight;
/// Default: π / 2.
@property (nonatomic) CGFloat keyAngle;
/// Default: π.
@property (nonatomic) CGFloat keySpread;
/// Default: 0.5.
@property (nonatomic) CGFloat keyAmount;

/// Default: 20.
@property (nonatomic) CGFloat fillHeight;
/// Default: −π / 2.
@property (nonatomic) CGFloat fillAngle;
/// Default: π.
@property (nonatomic) CGFloat fillSpread;
/// Default: 0.5.
@property (nonatomic) CGFloat fillAmount;

/// Default: 0.
@property (nonatomic) CGFloat diffuseHeightScale;
/// Default: 0.
@property (nonatomic) CGFloat diffuseAmountScale;
/// Default: 0.
@property (nonatomic) CGFloat diffuseSpreadScale;

/// Default: 1.
@property (nonatomic) CGFloat curvature;

/// Whether the lights follow the renderer's global light state; stored and not drawn. Default: NO.
@property (nonatomic, getter=isGlobal) BOOL global;

@end

NS_ASSUME_NONNULL_END
