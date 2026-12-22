//
//  Created by ktiays on 2026/9/18.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#import "IPRLayer.h"

NS_ASSUME_NONNULL_BEGIN
/// Replays a weakly referenced subtree, with backdrops captured at the replay's destination.
/// The replay preserves source bounds, clipping, filters, visibility, and descendants. By default,
/// it is centered on the portal's anchor point, untransformed, and opaque. The portal's own effects
/// wrap the replay and its ordinary sublayers follow it. A missing source draws nothing. Recursive
/// references fail.
NS_SWIFT_NAME(PortalLayer)
@interface IPRPortalLayer : IPRLayer
@property (nonatomic, weak, nullable) IPRLayer *sourceLayer;
/// Suppresses the ordinary source placement resolved in this portal's replay scope, then enclosing scopes.
/// Does not change the source model state.
/// Defaults to NO; direct replay and independently referenced source outputs remain available.
/// Requests from valid portals reachable in this render scene are combined, even at zero opacity.
/// Removing a portal or clearing its source removes its request without mutating source state.
@property (nonatomic) BOOL hidesSourceLayer;
/// Extends hidesSourceLayer to ordinary placements inside other portal replay scopes.
/// Direct portal source roots remain visible. Has no effect unless hidesSourceLayer is YES.
/// Defaults to NO.
@property (nonatomic) BOOL hidesSourceLayerInOtherPortals;
/// Allows named backdrops in this replay to share a group capture. Otherwise each backdrop captures independently. Default: NO.
@property (nonatomic) BOOL allowsBackdropGroups;
/// Uses the source's opacity relative to the portal's ancestors. Otherwise the replay is opaque. Default: NO.
@property(nonatomic) BOOL matchesOpacity;
/// Places the replay at the source's position. Otherwise the replay is centered on the portal's anchor point. Default: NO.
@property(nonatomic) BOOL matchesPosition;
/// Uses the source's transform relative to the portal's superlayer. The portal's own transform still applies. Default: NO.
@property(nonatomic) BOOL matchesTransform;
@end
NS_ASSUME_NONNULL_END
