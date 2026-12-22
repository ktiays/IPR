//
//  Created by ktiays on 2026/10/6.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "include/IPRSDFGlassDisplacementEffect.h"
#import "Bridge/SDF/IPRSDFEffect+Private.h"

@implementation IPRSDFGlassDisplacementEffect

- (instancetype)init {
    return [self _initWithCppEffect:ipr::SDFGlassDisplacementEffect{}];
}

- (ipr::SDFGlassDisplacementEffect &)_displacement {
    return std::get<ipr::SDFGlassDisplacementEffect>(_cppEffect);
}

- (CGFloat)height {
    return [self _displacement].height;
}

- (void)setHeight:(CGFloat)value {
    [self _displacement].height = value;
}

- (CGFloat)curvature {
    return [self _displacement].curvature;
}

- (void)setCurvature:(CGFloat)value {
    [self _displacement].curvature = value;
}

- (CGFloat)angle {
    return [self _displacement].angle;
}

- (void)setAngle:(CGFloat)value {
    [self _displacement].angle = value;
}

- (CGFloat)maskOffset {
    return [self _displacement].maskOffset;
}

- (void)setMaskOffset:(CGFloat)value {
    [self _displacement].maskOffset = value;
}

@end
