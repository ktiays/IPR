//
//  Created by ktiays on 2026/9/6.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "IPRLayer.h"

NS_ASSUME_NONNULL_BEGIN

/// A layer whose content is what is already drawn beneath its raster rect in the nearest presented
/// render target: the frame, or the target an enclosing filtered group is composited into (the
/// group's own earlier sublayers are not part of it). Its `filters` apply to that capture, dilated
/// by the largest `inputMargin` among them and clamped at the target edge; sublayers draw over the
/// capture before the filters, and sources are routed to the filters as usual. The result is drawn
/// at the layer's raster rect with its opacity and clip. Without filters and drawn sublayers the
/// layer draws nothing in source-over mode (the capture is already there). Destination-out
/// uses the captured alpha to erase the destination: the superlayer's group, or with the
/// superlayer's allowsGroupBlending NO the target it is drawn into. An enclosing isolatesCompositing layer
/// establishes a local capture target containing only that subtree's earlier draws.
///
/// `content` is nil and cannot be set. The layer draws nothing, with one diagnostic, when it is
/// transformed, under a transformed ancestor within its target, inside a source layer or an
/// `IPRSDFLayer`, or used as a source itself.
NS_SWIFT_NAME(BackdropLayer)
@interface IPRBackdropLayer : IPRLayer

/// The scope in which a backdrop shares its group name.
typedef NSString *IPRBackdropGroupNamespace NS_TYPED_ENUM NS_SWIFT_NAME(BackdropLayer.GroupNamespace);
/// The group name is compared within the layer's own context (the default).
FOUNDATION_EXPORT IPRBackdropGroupNamespace const IPRBackdropGroupNamespaceOwningContext;
FOUNDATION_EXPORT IPRBackdropGroupNamespace const IPRBackdropGroupNamespaceHostingNamespacedContext;
FOUNDATION_EXPORT IPRBackdropGroupNamespace const IPRBackdropGroupNamespaceGlobal;

/// Whether the layer captures and draws its backdrop. Default: YES.
@property (nonatomic, getter=isEnabled) BOOL enabled;

/// Backdrop layers with the same group name, namespace, scale, and render target share one capture.
/// The capture samples the destination just before the first member draws. Later members use
/// that same input. Layers on different render targets have separate captures. A nil group name
/// captures at the layer's own position.
@property (nonatomic, copy, nullable) NSString *groupName;

/// The namespace the group name is compared in. A string other than the three namespaces is the
/// owning context's. Default: `IPRBackdropGroupNamespaceOwningContext`.
@property (nonatomic, copy) IPRBackdropGroupNamespace groupNamespace;

/// The capture rectangle in layer coordinates. A zero rectangle uses the layer bounds. Negative sizes are standardized.
@property (nonatomic) CGRect backdropRect;

/// The number of points by which to extend the capture rectangle on each side. Non-finite assignments are ignored. Default: 0.
@property (nonatomic) CGFloat marginWidth;

/// Capture resolution relative to the render target. The group shares a grid anchored at the
/// target origin. Filters use that grid and the result is drawn with bilinear filtering. A group
/// name can identify distinct groups at different scales. The renderer may increase the scale to
/// meet filter or projection requirements. Non-finite assignments are ignored. Default: 1.
@property (nonatomic) CGFloat scale;

/// The backdrop's zoom value. Default: 0.
@property (nonatomic) CGFloat zoom;

/// The minimum interval in seconds between group recaptures. Zero recaptures when the backdrop changes. Default: 0.
@property (nonatomic) CGFloat updateRate;

/// Whether the layer measures the average luminance of its captured backdrop. Default: NO.
@property (nonatomic) BOOL tracksLuma;

/// The luminance update interval in seconds. Non-finite assignments are ignored. Default: 0.25.
@property (nonatomic) CGFloat lumaUpdateRate;

/// The region in layer coordinates used for luminance measurement. A zero rectangle measures the whole captured region. Negative sizes are standardized.
@property (nonatomic) CGRect lumaSubrect;

/// Invoked with the quantized luminance (`roundf(64 * luma) / 64`) after a frame that captures
/// this layer's backdrop completes on the GPU.
@property (nonatomic, copy, nullable) void (^lumaChangedHandler)(CGFloat luma);

/// Captures for the other members of its group without drawing. Default: NO.
@property (nonatomic) BOOL captureOnly;

/// Filters the destination in place when the chain allows it. An in-place layer uses no named group. Default: NO.
@property (nonatomic) BOOL allowsInPlaceFiltering;

/// Additional backdrop options copied into the render state. Each defaults to NO.
@property (nonatomic) BOOL reducesCaptureBitDepth;
@property (nonatomic) BOOL ignoresScreenClip;
@property (nonatomic) BOOL preallocatesScreenArea;
@property (nonatomic) BOOL disableFilterCache;
@property (nonatomic) BOOL inverseMeshed;
@property (nonatomic) BOOL sourceSublayerDefinesBounds;

@end

NS_ASSUME_NONNULL_END
