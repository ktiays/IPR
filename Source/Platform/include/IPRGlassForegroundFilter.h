//
//  Created by ktiays on 2026/9/19.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#import "IPRBuiltInFilter.h"
#import "IPRSDFLayer.h"

NS_ASSUME_NONNULL_BEGIN

/// Refracts the input and separates its color channels along the gradient of an SDF shape.
/// The shape's coverage and an edge opacity ramp mask the refracted color. Use a backdrop
/// layer to sample earlier draws, or a color layer to filter its content. The shape must
/// belong to the same rendered tree and use IPRSDFOutputEffect. Set its compositesInParent
/// to NO when it only supplies the field. Distances use shape points and angles use radians.
/// Edge opacities clamp to [0, 1] when drawn. Non-finite assignments are ignored.
NS_SWIFT_NAME(GlassForegroundFilter)
@interface IPRGlassForegroundFilter : IPRBuiltInFilter

- (instancetype)init;
@property (nonatomic, strong, nullable) IPRSDFLayer *shape;

/// The dispersion reach at full strength, in shape points. Default: -15.
@property (nonatomic) CGFloat aberrationAmount;
/// The inward depth over which the circular dispersion profile falls off, in shape points. Default: 20.
@property (nonatomic) CGFloat aberrationHeight;
/// The inward depth at which the dispersion profile begins, in shape points. Default: 0.
@property (nonatomic) CGFloat aberrationOffset;
/// The rotation of the gradient axis followed by dispersion, in radians. Default: 0.
@property (nonatomic) CGFloat aberrationAngle;
/// The displacement reach of the refracted sample center at full strength, in shape points. Default: -150.
@property (nonatomic) CGFloat refractionAmount;
/// The inward depth over which the circular refraction profile falls off, in shape points. Default: 100.
@property (nonatomic) CGFloat refractionHeight;
/// The inward depth at which the refraction profile begins, in shape points. Default: -10.
@property (nonatomic) CGFloat refractionOffset;
/// The rotation of the gradient axis followed by refraction, in radians. Default: 0.
@property (nonatomic) CGFloat refractionAngle;

/// Signed distance at which the edge opacity mask ramp starts, in shape points. Default: -4.5.
@property (nonatomic) CGFloat edgeStart;
/// Signed distance at which the edge opacity mask ramp ends, in shape points. Default: -3.
@property (nonatomic) CGFloat edgeEnd;
/// Edge mask opacity at `edgeStart`; output is scaled by `1 - opacity`. Default: 0.
@property (nonatomic) CGFloat edgeOpacityStart;
/// Edge mask opacity at `edgeEnd`; output is scaled by `1 - opacity`. Default: 1.
@property (nonatomic) CGFloat edgeOpacityEnd;

@end

NS_ASSUME_NONNULL_END
