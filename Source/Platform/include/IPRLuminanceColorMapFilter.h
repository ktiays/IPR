//
//  Created by ktiays on 2026/11/15.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>

#import "IPRBuiltInFilter.h"
#import "IPRColor.h"

NS_ASSUME_NONNULL_BEGIN

/// Maps the input's Rec. 709 luminance through a 1D `colorMap` image, adds `addColor` (or `addWhite`
/// grayscale when `usesAddColor` is `NO`), mixes into the input by `amount`, and overlays the result
/// over itself by `overlayOpacity`.
NS_SWIFT_NAME(LuminanceColorMapFilter)
@interface IPRLuminanceColorMapFilter : IPRBuiltInFilter

- (instancetype)init;

/// The 1D luminance-lookup image; retained internally and cleared when `nil`.
@property (nonatomic, assign, nullable) CGImageRef colorMap;

/// Mix factor from the input to the color-mapped + added tint. Default: 0.
@property (nonatomic, assign) CGFloat amount;

/// Opacity of the self-overlay blend pass over the mixed destination. Default: 0.
@property (nonatomic, assign) CGFloat overlayOpacity;

/// Scalar white added to the mapped sample before saturating when `usesAddColor` is `NO`. Default: 0.
@property (nonatomic, assign) CGFloat addWhite;

/// Straight-alpha RGBA color added (premultiplied) to the mapped sample when `usesAddColor` is `YES`.
/// Assigning `addColor` enables `usesAddColor`. Default: `{0, 0, 0, 1}`.
@property (nonatomic, assign) IPRColor addColor;

/// Whether `addColor` (`YES`) or `addWhite` (`NO`) provides the added term. Setting to `NO` clears
/// `addColor`; setting to `YES` initializes `addColor` if unset. Default: `NO`.
@property (nonatomic, assign) BOOL usesAddColor;

@end

NS_ASSUME_NONNULL_END
