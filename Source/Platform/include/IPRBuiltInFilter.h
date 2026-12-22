//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#import <Foundation/Foundation.h>

#import "IPRFilter.h"

NS_ASSUME_NONNULL_BEGIN

/// The base of the filters the engine ships (`IPRBlurFilter`, `IPRVariableBlurFilter`,
/// `IPRColorMatrixFilter`, `IPRColorAddFilter`, `IPRColorBrightnessFilter`, `IPRMultiplyColorFilter`,
/// `IPRLuminanceCurveMapFilter`, `IPRLuminanceColorMapFilter`, `IPRVibrantColorMatrixFilter`, `IPRAlphaThresholdFilter`,
/// `IPRAlphaSmoothThresholdFilter`, `IPROpacityPairFilter`, `IPRDisplacementMapFilter`,
/// `IPRChromaticAberrationFilter`,
/// `IPRGlassBackgroundFilter`, `IPRGlassForegroundFilter`).
///
/// A built-in filter's parameters live in the engine's model, which the renderer executes
/// directly; the `IPRFilter` methods mirror that model for direct callers. The base cannot be
/// instantiated. A subclass of a concrete built-in filter is treated as an external filter: the
/// renderer calls its `IPRFilter` methods (overridden or inherited) instead of reading the model,
/// so an override of `applyWithInputs:context:` takes effect.
NS_SWIFT_NAME(BuiltInFilter)
@interface IPRBuiltInFilter : NSObject <IPRFilter>

/// Unavailable: the concrete classes provide the initializers.
- (instancetype)init NS_UNAVAILABLE;

/// The layers the filter reads (`-[IPRFilter sourceLayers]`).
- (NSArray<IPRLayer *> *)sourceLayers;
- (CGFloat)inputMargin;
- (CGRect)outputBoundsForInputBounds:(CGRect)inputBounds;
/// Runs the filter directly into a new texture; the renderer runs its own filter node for the same
/// model. A color filter draws its matrix over the input; one with no effect returns the input.
- (nullable IPRFilterOutput *)applyWithInputs:(IPRFilterInputs *)inputs context:(IPRRenderContext *)context;

@end

NS_ASSUME_NONNULL_END
