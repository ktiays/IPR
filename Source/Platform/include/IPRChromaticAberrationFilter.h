//
//  Created by ktiays on 2026/11/14.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#import "IPRBuiltInFilter.h"

NS_ASSUME_NONNULL_BEGIN

/// Draws the layer with its red, green and blue channels shifted by independent per-channel offsets.
/// At each output point p, channel c is read at p − offset(c); each read takes that channel of its
/// straight color, and the output's alpha is the mean of the three reads' alphas. A read outside
/// the input contributes nothing unless `extendsEdges` repeats the input's edge pixels. The output
/// grows by the offsets.
NS_SWIFT_NAME(ChromaticAberrationFilter)
@interface IPRChromaticAberrationFilter : IPRBuiltInFilter

- (instancetype)init;

/// Non-finite assignments are ignored.
/// The red channel's offset in the layer's points. Default: (0, 0).
@property (nonatomic) CGPoint redOffset;
/// The green channel's offset in the layer's points. Default: (0, 0).
@property (nonatomic) CGPoint greenOffset;
/// The blue channel's offset in the layer's points. Default: (0, 0).
@property (nonatomic) CGPoint blueOffset;
/// Whether reads beyond the input repeat its edge pixels. Default: NO.
@property (nonatomic) BOOL extendsEdges;

@end

NS_ASSUME_NONNULL_END
