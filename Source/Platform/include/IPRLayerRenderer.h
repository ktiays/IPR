//
//  Created by ktiays on 2025/10/29.
//  Copyright (c) 2025 ktiays. All rights reserved.
//

#import <Foundation/Foundation.h>

#import "IPRLayer.h"
#import "IPRRenderOutput.h"

NS_ASSUME_NONNULL_BEGIN

NS_SWIFT_NAME(LayerRenderer)
@interface IPRLayerRenderer : NSObject

@property (nonatomic, strong, nullable) IPRLayer *layer;

@property (nonatomic, strong, nullable) id<IPRRenderOutput> output;

@property (nonatomic, assign) CGFloat renderScale;

/// Whether `renderIfNeeded` blocks until the frame's GPU execution has finished. Default NO:
/// frames complete asynchronously with at most `maxFramesInFlight` outstanding. Outputs that read
/// the texture back after a frame must set YES. Switching to YES drains outstanding frames.
@property (nonatomic, assign) BOOL waitsForCompletion;

/// The number of committed frames that may be outstanding before a redraw is deferred. At least 1;
/// default 2.
@property (nonatomic, assign) NSUInteger maxFramesInFlight;

/// Invoked from a Metal completion callback, on an arbitrary thread, when a frame's GPU execution
/// finishes. Hosts hop to the main thread and call `processCompletedFrames`, then render if needed.
@property (nonatomic, copy, nullable) void (^frameCompletionHandler)(void);

/// Main thread only. Property changes are rendered as one frame at the end of the run-loop turn.
- (instancetype)initWithDevice:(id<MTLDevice>)device NS_DESIGNATED_INITIALIZER;

- (instancetype)init NS_UNAVAILABLE;
+ (instancetype)new NS_UNAVAILABLE;

- (void)setNeedsRedraw;

/// Renders one frame if a redraw has been requested and a layer and output are set. Hosts call
/// this from an external display refresh; headless users call it to flush. Encoding is
/// synchronous; GPU completion is too only with `waitsForCompletion`.
- (void)renderIfNeeded;

/// Applies the outcome of frames whose GPU execution has finished: final metrics, and cache
/// invalidation plus a redraw request after a GPU failure. Does not depend on a pending redraw.
- (void)processCompletedFrames;

/// Blocks until every committed frame has completed, then processes them. For tests and
/// synchronous hosts; deallocating the renderer never waits.
- (void)waitForOutstandingFrames;

@end

NS_ASSUME_NONNULL_END
