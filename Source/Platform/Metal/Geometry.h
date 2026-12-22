//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#import <QuartzCore/CATransform3D.h>
#include <simd/simd.h>
#include <cstring>
#include "Scene/Layer.h"
#include "Rendering/Projection.h"

// Platform geometry and SIMD conversions for Core value types.
namespace ipr::metal {

inline Rect rect(CGRect value) {
    return {value.origin.x, value.origin.y, value.size.width, value.size.height};
}
inline CGRect rect(const Rect &value) {
    return CGRectMake(value.origin.x, value.origin.y, value.size.width, value.size.height);
}
inline Point point(CGPoint value) {
    return {value.x, value.y};
}
inline CGPoint point(Point value) {
    return CGPointMake(value.x, value.y);
}
inline CATransform3D transform(const Transform3D &value) {
    return {
        value.m11, value.m12, value.m13, value.m14,
        value.m21, value.m22, value.m23, value.m24,
        value.m31, value.m32, value.m33, value.m34,
        value.m41, value.m42, value.m43, value.m44
    };
}

inline rendering::ProjectionMatrix projectionMatrix(simd_double3x3 matrix) {
    return {matrix.columns[0].x, matrix.columns[0].y, matrix.columns[0].z,
        matrix.columns[1].x, matrix.columns[1].y, matrix.columns[1].z,
        matrix.columns[2].x, matrix.columns[2].y, matrix.columns[2].z};
}
inline simd_double3x3 projectionMatrix(const rendering::ProjectionMatrix &matrix) {
    return simd_matrix(
        simd_make_double3(matrix[0], matrix[1], matrix[2]),
        simd_make_double3(matrix[3], matrix[4], matrix[5]),
        simd_make_double3(matrix[6], matrix[7], matrix[8])
    );
}
inline rendering::ProjectionBounds projectionBounds(CGRect value) {
    if (CGRectIsNull(value)) {
        return {};
    }
    if (CGRectIsInfinite(value)) {
        return {rendering::ProjectionBoundsKind::Unbounded, {}};
    }
    return {rendering::ProjectionBoundsKind::Finite, rect(value)};
}
inline CGRect projectionBounds(rendering::ProjectionBounds bounds) {
    switch (bounds.kind) {
        case rendering::ProjectionBoundsKind::Empty:
            return CGRectNull;
        case rendering::ProjectionBoundsKind::Unbounded:
            return CGRectInfinite;
        case rendering::ProjectionBoundsKind::Finite:
            return rect(bounds.rect);
    }
}
/// The layer's frame in its superlayer, or CGRectNull / CGRectInfinite for degenerate projections.
inline CGRect frameForLayer(const Layer &layer) {
    return projectionBounds(rendering::frameForLayer(layer, projectionBounds(rect(layer.bounds()))));
}
inline simd_double3x3 translation(double x, double y) {
    return projectionMatrix(rendering::translation(x, y));
}
inline simd_double3x3 projection(CATransform3D t, CGPoint anchor, CGPoint position) {
    const Transform3D transform{
        t.m11, t.m12, t.m13, t.m14,
        t.m21, t.m22, t.m23, t.m24,
        t.m31, t.m32, t.m33, t.m34,
        t.m41, t.m42, t.m43, t.m44
    };
    return projectionMatrix(rendering::projection(transform, {anchor.x, anchor.y}, {position.x, position.y}));
}
inline CGRect projectedBounds(CGRect rect, simd_double3x3 matrix) {
    return projectionBounds(rendering::projectedBounds(projectionBounds(rect), projectionMatrix(matrix)));
}
inline CGRect visibleBounds(CGRect rect, simd_double3x3 matrix, CGRect clip) {
    return projectionBounds(rendering::visibleBounds(projectionBounds(rect), projectionMatrix(matrix), projectionBounds(clip)));
}

} // namespace ipr::metal
