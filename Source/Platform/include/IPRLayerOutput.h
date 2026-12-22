//
//  Created by ktiays on 2026/9/18.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#import "IPRLayer.h"
NS_ASSUME_NONNULL_BEGIN
typedef NS_ENUM(NSInteger, IPRLayerOutputUpdateMode) {
    IPRLayerOutputUpdateModeLive,
    IPRLayerOutputUpdateModeManual,
} NS_SWIFT_NAME(LayerOutputUpdateMode);
/// A renderer-local reference to a source's post-filter, clipped local output.
/// The source is weak and must have an original instance in the current scene when captured.
/// Live outputs update with source and backdrop dependencies; manual outputs capture once,
/// retain their dimensions and encoding, and refresh only after `requestUpdate`.
/// Successful frozen output survives source destruction. Unavailable refreshes and use by
/// another renderer fail with diagnostics. Referencing output does not hide its source.
NS_SWIFT_NAME(LayerOutput)
@interface IPRLayerOutput : NSObject
- (instancetype)init NS_UNAVAILABLE;
- (instancetype)initWithSourceLayer:(IPRLayer *)source updateMode:(IPRLayerOutputUpdateMode)mode NS_SWIFT_NAME(init(sourceLayer:updateMode:));
@property (nonatomic, readonly, weak, nullable) IPRLayer *sourceLayer;
@property (nonatomic, readonly) IPRLayerOutputUpdateMode updateMode;
/// Schedules a manual recapture on the next consuming frame.
- (void)requestUpdate;
@end
NS_ASSUME_NONNULL_END
