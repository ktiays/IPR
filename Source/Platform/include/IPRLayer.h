//
//  Created by ktiays on 2025/10/29.
//  Copyright (c) 2025 ktiays. All rights reserved.
//

#pragma once

#include <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>
#import <QuartzCore/CATransform3D.h>

#import "IPRFilter.h"
#import "IPRLayerContent.h"
#import "IPRCornerRadii.h"
#import "IPRPath.h"

NS_ASSUME_NONNULL_BEGIN

typedef NS_ENUM(NSUInteger, IPRLayerContentGravity) {
    /// The content is horizontally centered at the bottom-edge of the bounds rectangle.
    IPRLayerContentGravityBottom,
    /// The content is positioned in the bottom-left corner of the bounds rectangle.
    IPRLayerContentGravityBottomLeft,
    /// The content is positioned in the bottom-right corner of the bounds rectangle.
    IPRLayerContentGravityBottomRight,
    /// The content is horizontally and vertically centered in the bounds rectangle.
    IPRLayerContentGravityCenter,
    /// The content is vertically centered at the left-edge of the bounds rectangle.
    IPRLayerContentGravityLeft,
    /// The content is resized to fit the entire bounds rectangle.
    IPRLayerContentGravityResize,
    /// The content is resized to fit the bounds rectangle, preserving the aspect of the content.
    /// If the content does not completely fill the bounds rectangle, the content is centered in the partial axis.
    IPRLayerContentGravityResizeAspect,
    /// The content is resized to completely fill the bounds rectangle, while still preserving the aspect of the content.
    /// The content is centered in the axis it exceeds.
    IPRLayerContentGravityResizeAspectFill,
    /// The content is vertically centered at the right-edge of the bounds rectangle.
    IPRLayerContentGravityRight,
    /// The content is horizontally centered at the top-edge of the bounds rectangle.
    IPRLayerContentGravityTop,
    /// The content is positioned in the top-left corner of the bounds rectangle.
    IPRLayerContentGravityTopLeft,
    /// The content is positioned in the top-right corner of the bounds rectangle.
    IPRLayerContentGravityTopRight
} NS_SWIFT_NAME(LayerContentGravity);

/// How a layer's content is sampled when drawn smaller or larger than its raster.
typedef NS_ENUM(NSUInteger, IPRLayerContentFilter) {
    /// Bilinear sampling of the full raster (the default).
    IPRLayerContentFilterLinear,
    /// Nearest-neighbor texel sampling.
    IPRLayerContentFilterNearest,
    /// Bilinear sampling of a mipmapped raster when minifying; samples linearly when magnifying.
    IPRLayerContentFilterTrilinear,
} NS_SWIFT_NAME(LayerContentFilter);

/// A layer's compositing blend mode.
typedef NS_ENUM(NSUInteger, IPRCompositingMode) {
    /// Standard premultiplied source-over compositing.
    IPRCompositingModeSourceOver,
    /// Destination-out: the destination times one minus the layer's alpha.
    IPRCompositingModeDestinationOut,
    /// Destination-in: the destination times the layer's alpha. The destination outside the layer's
    /// drawn region, within its superlayer's clip, is cleared.
    IPRCompositingModeDestinationIn,
    /// Channel-wise premultiplied multiply (including alpha). The destination outside the layer's
    /// drawn region, within its superlayer's clip, is cleared.
    IPRCompositingModeMultiply,
} NS_SWIFT_NAME(CompositingMode);

typedef NS_ENUM(NSUInteger, IPRCornerCurve) {
    IPRCornerCurveCircular,
    IPRCornerCurveContinuous,
} NS_SWIFT_NAME(CornerCurve);

typedef NS_OPTIONS(NSUInteger, IPRLayerProperty) {
    IPRLayerPropertyNone = 0,
    IPRLayerPropertyBounds = 1u << 0,
    IPRLayerPropertyPosition = 1u << 1,
    IPRLayerPropertyAnchorPoint = 1u << 2,
    IPRLayerPropertyTransform = 1u << 3,
    IPRLayerPropertyOpacity = 1u << 4,
    IPRLayerPropertyCornerRadii = 1u << 5,
    IPRLayerPropertyCornerCurve = 1u << 6,
    IPRLayerPropertyClipToBounds = 1u << 7,
    IPRLayerPropertyCompositesInParent = 1u << 8,
    IPRLayerPropertyCompositingMode = 1u << 9,
    IPRLayerPropertyIsolatesCompositing = 1u << 10,
    IPRLayerPropertyContentGravity = 1u << 11,
    IPRLayerPropertyMinificationFilter = 1u << 12,
    IPRLayerPropertyMagnificationFilter = 1u << 13,
    IPRLayerPropertyMeshTransform = 1u << 14,
    IPRLayerPropertyAll = (1u << 15) - 1,
} NS_SWIFT_NAME(LayerProperty);

NS_SWIFT_NAME(Layer)
@interface IPRLayer : NSObject

/// An object that provides the content of the layer.
@property (nonatomic, nullable) id<IPRLayerContent> content;

/// The projected bounds in superlayer coordinates (excluding overflowing sublayers).
/// An unbounded projection returns CGRectInfinite; an invisible projection returns CGRectNull.
/// Setting requires an identity transform, otherwise NSInvalidArgumentException is raised without
/// changing geometry. Setting resets bounds.origin to zero and positions the current anchor.
@property (nonatomic, assign) CGRect frame;

/// The layer's bounds rectangle. Content and sublayers are laid out in this local coordinate
/// space. With an identity transform, bounds.origin lands at frame.origin (a scroll offset).
@property (nonatomic, assign) CGRect bounds;

/// The layer's anchor position in its superlayer's coordinate space.
@property (nonatomic, assign) CGPoint position;

/// Normalised anchor in bounds, default (0.5, 0.5). Values outside [0, 1] are supported.
/// Changing this does not compensate position. Non-finite components raise NSInvalidArgumentException.
@property (nonatomic, assign) CGPoint anchorPoint;

/// A 3D transform around the anchor, default CATransform3DIdentity. Non-finite components raise
/// NSInvalidArgumentException. Sublayers flatten into this layer's plane before this transform;
/// siblings retain insertion order and both faces are visible. Filters run before projection.
/// The root transforms inside its fixed bounds-sized canvas; its position is ignored.
@property (nonatomic, assign) CATransform3D transform;

/// Whether the layer's own space (its content and sublayers) is mirrored horizontally across the
/// middle of its bounds before the transform. Default NO.
@property (nonatomic, assign) BOOL flipsHorizontalAxis;

/// Whether the content's edges named by edgeAntialiasingMask are antialiased by coverage where
/// they do not lie on a pixel. Default NO.
@property (nonatomic, assign) BOOL allowsEdgeAntialiasing;

/// Edge antialiasing mask bits (left 1, right 2, bottom 4 = minimum y, top 8), default 15.
@property (nonatomic, assign) unsigned int edgeAntialiasingMask;

/// The requested four corner radii in local points, default all zero. A radius beyond half a side
/// is not reduced: each quadrant keeps its corner's curve, cut where the quadrants meet. With
/// clipToBounds, clips the rendered subtree analytically without a mask texture. Assignment
/// validates all four values before changing the model; negative or non-finite values raise
/// NSInvalidArgumentException.
@property (nonatomic, assign) IPRCornerRadii cornerRadii;

/// Convenience for uniform radii. Setting writes the same value to all four corners.
/// Returns NaN when the requested cornerRadii differ.
/// In Swift, test cornerRadius.isNaN; in Objective-C, use isnan(layer.cornerRadius).
/// Assignments must be finite and nonnegative; NaN is a read-only invalid-value marker.
@property (nonatomic, assign) CGFloat cornerRadius;
/// The corner contour, default continuous.
@property (nonatomic, assign) IPRCornerCurve cornerCurve;

/// The opacity of the layer.
///
/// The value of this property must be in the range 0.0 (transparent) to 1.0 (opaque). It applies to
/// the layer's rendered subtree as a whole: when the subtree draws more than one entry it is
/// rendered offscreen and composited once with this opacity, so overlapping sublayers do not show
/// through each other. A subtree that draws one entry is faded in place. An `IPRSDFLayer`'s field
/// distances are not multiplied by opacity.
@property (nonatomic, assign) CGFloat opacity;

/// Ordinary layer-shadow model values. Defaults: opacity 0, black color, offset (0, -3), radius 3,
/// no explicit path, and false flags.
@property (nonatomic) float shadowOpacity;
@property (nonatomic, nullable) CGColorRef shadowColor;
@property (nonatomic) CGSize shadowOffset;
@property (nonatomic) CGFloat shadowRadius;
/// A copied path snapshot; nil and an empty path are distinct.
@property (nonatomic, copy, nullable) IPRPath *shadowPath;
@property (nonatomic) BOOL shadowPathIsBounds;
@property (nonatomic) BOOL invertsShadow;
@property (nonatomic) BOOL punchoutShadow;
/// Model raster resolution, independent of the renderer's destination scale. Defaults to 1.
@property (nonatomic) CGFloat contentsScale;


/// Controls parent composition only; filter reads and output captures remain available.
/// Defaults to YES. Pure distance fields are never composited as color.
@property (nonatomic, assign) BOOL compositesInParent;

/// Composites the filtered, projected subtree once using its final alpha and opacity.
/// Defaults to source-over. Destination-out removes destination color and alpha beneath
/// nontransparent source pixels; destination-in keeps them only beneath nontransparent source pixels;
/// multiply multiplies them by the source. A layer in any mode but source-over is drawn as a group, and
/// its blend reaches only what its superlayer draws unless the superlayer's allowsGroupBlending is NO.
/// Pure distance fields are not color-composited.
@property (nonatomic, assign) IPRCompositingMode compositingMode;

/// Starts a transparent color composition target for this subtree. Defaults to NO.
/// Descendant blends and backdrop captures operate within this target. The completed
/// subtree then uses this layer's compositingMode and opacity in its parent target.
/// This does not clip to bounds; use clipToBounds independently. Filters and grouped
/// opacity may also require intermediate targets, but do not change backdrop scope.
@property (nonatomic, assign) BOOL isolatesCompositing;

/// Whether the layer is drawn as a group when one of its sublayers composites with a mode other than
/// source-over, so that the sublayer's blend reaches only what this layer draws. Defaults to YES.
/// With NO the blend reaches whatever lies beneath the layer in the target it is drawn into. Unlike
/// isolatesCompositing, the group does not change backdrop scope.
@property (nonatomic, assign) BOOL allowsGroupBlending;

/// A layer whose alpha masks what the layer draws: the layer's content, sublayers, filters, and
/// shadow are multiplied by the mask's alpha. The mask is drawn as a sublayer of the layer would
/// be, in the layer's bounds coordinates, with its own opacity and filters; its superlayer becomes
/// this layer, but it is not among the sublayers. A layer that is a sublayer or another layer's
/// mask is taken from there. Raises `NSInvalidArgumentException` for the layer itself or one of its
/// ancestors.
@property (nonatomic, strong, nullable) IPRLayer *mask;

/// Whether the mask's complement masks the layer (multiplied by one minus the mask's alpha).
/// Defaults to NO.
@property (nonatomic, assign) BOOL invertsMask;

/// A Boolean value that determines whether the layer's content and sublayers are clipped to the
/// layer's bounds. Clipping is exact (fractional bounds are honoured); a pixel is drawn when its
/// centre lies inside the clipped rectangle.
@property (nonatomic, assign) BOOL clipToBounds;

/// A constant that specifies how the layer's content is positioned or scaled within its bounds.
@property (nonatomic, assign) IPRLayerContentGravity contentGravity;

/// How the layer's content is sampled where it is drawn smaller than its raster. The default,
/// `IPRLayerContentFilterLinear`, samples the full raster directly; only
/// `IPRLayerContentFilterTrilinear` builds a mipmapped image and averages it. A projected layer's
/// raster is sampled with it as well.
@property (nonatomic, assign) IPRLayerContentFilter minificationFilter;

/// How the layer's content is sampled where it is drawn larger than its raster. Default
/// `IPRLayerContentFilterLinear`.
@property (nonatomic, assign) IPRLayerContentFilter magnificationFilter;

/// The superlayer of the layer.
@property (nonatomic, readonly, nullable) IPRLayer *superlayer;

/// Filters applied, in order, to the layer's composed content and visible color sublayers. For an `IPRBackdropLayer` the raster
/// starts from the capture beneath the layer. The layer observes `IPRFilterDidChangeNotification`
/// from each filter and redraws when one changes.
@property (nonatomic, copy, nullable) NSArray<id<IPRFilter>> *filters;

/// The name of the layer.
@property (nonatomic, strong, nullable) NSString *name;

/// Appends the layer to the layer's list of sublayers.
- (void)addSublayer:(__kindof IPRLayer *)sublayer NS_SWIFT_NAME(addSublayer(_:));

/// Detaches the layer from its parent layer.
- (void)removeFromSuperlayer;

/// Match selected actual values immediately and on subsequent source changes. Sources are weak.
/// No animation or interpolation is created. Direct target writes do not remove the declaration.
- (void)matchProperties:(IPRLayerProperty)properties fromLayer:(IPRLayer *)source NS_SWIFT_NAME(match(_:from:));

/// Stop matching selected properties, preserving their current actual values.
- (void)removePropertyMatches:(IPRLayerProperty)properties NS_SWIFT_NAME(removePropertyMatches(_:));

/// Returns the source of exactly one property, or nil when unmatched or no longer alive.
- (nullable IPRLayer *)propertyMatchSource:(IPRLayerProperty)property NS_SWIFT_NAME(propertyMatchSource(_:));

/// Requests a new frame from the renderer this layer is attached to (if any).
- (void)setNeedsRedraw;

@end

NS_ASSUME_NONNULL_END
