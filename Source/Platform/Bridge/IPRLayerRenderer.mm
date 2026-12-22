//
//  Created by ktiays on 2025/10/29.
//  Copyright (c) 2025 ktiays. All rights reserved.
//

#import "Bridge/IPRLayerRenderer+Private.h"
#import "Bridge/Contents/IPRLayerContentBridge.h"
#import "Bridge/IPRRenderContext+Private.h"
#include "Metal/LayerRenderer.h"
#include "Bridge/DiagnosticSink.h"
#include "Metal/Contents/ShapeContent.h"
#include <algorithm>
#include <cstdint>

namespace {
/// An Objective-C output as the renderer's output; the context is copied in and out around the
/// callback so its mutations reach the renderer.
class AppleRenderOutput : public ipr::metal::RenderOutput {
public:
    explicit AppleRenderOutput(id<IPRRenderOutput> output) : output_(output) {}
    id<IPRRenderOutput> bridge() const { return output_; }
    void render(ipr::metal::RenderContext &context, const std::function<void(id<MTLTexture>)> &draw) override {
        IPRRenderContext *bridge = [IPRRenderContext _contextWithCppContext:context];
        [output_ renderInContext:bridge drawActions:^(id<MTLTexture> drawable) {
            context = [bridge _cppRenderContext];
            draw(drawable);
            [bridge _cppRenderContext] = context;
        }];
    }
    void schedulePresentation(ipr::metal::RenderContext &context, id<MTLCommandBuffer> commandBuffer) override {
        if ([output_ respondsToSelector:@selector(schedulePresentationInContext:commandBuffer:)]) {
            IPRRenderContext *bridge = [IPRRenderContext _contextWithCppContext:context];
            [output_ schedulePresentationInContext:bridge commandBuffer:commandBuffer];
        }
    }
private:
    id<IPRRenderOutput> output_;
};
}

/// A native output as the Objective-C output property.
@interface IPRRenderOutputBridge : NSObject <IPRRenderOutput>
- (instancetype)initWithCppOutput:(std::shared_ptr<ipr::metal::RenderOutput>)output;
@end

@implementation IPRRenderOutputBridge {
    std::shared_ptr<ipr::metal::RenderOutput> _output;
}
- (instancetype)initWithCppOutput:(std::shared_ptr<ipr::metal::RenderOutput>)output {
    self = [super init];
    if (self) {
        _output = std::move(output);
    }
    return self;
}
- (void)renderInContext:(IPRRenderContext *)context drawActions:(void (NS_NOESCAPE ^)(id<MTLTexture>))actions {
    _output->render([context _cppRenderContext], [actions](id<MTLTexture> texture) {
        actions(texture);
    });
}
- (void)schedulePresentationInContext:(IPRRenderContext *)context commandBuffer:(id<MTLCommandBuffer>)commandBuffer {
    _output->schedulePresentation([context _cppRenderContext], commandBuffer);
}
@end

@implementation IPRLayerRenderer {
    std::unique_ptr<ipr::metal::LayerRenderer> _renderer;
    IPRLayer *_layerBridge;
    id<IPRRenderOutput> _outputBridge;
    std::shared_ptr<ipr::metal::RenderOutput> _outputBridgeCore;
    CFRunLoopObserverRef _runLoopObserver;
    void (^_frameCompletionHandler)(void);
}
- (instancetype)initWithDevice:(id<MTLDevice>)device {
    self = [super init];
    if (self) {
        ipr::bridge::installSystemLogSink();
        _renderer = std::make_unique<ipr::metal::LayerRenderer>(device);
        _renderer->setRedrawHandler([]() {
            CFRunLoopWakeUp(CFRunLoopGetMain());
        });
        __weak IPRLayerRenderer *weakSelf = self;
        _runLoopObserver = CFRunLoopObserverCreateWithHandler(
            kCFAllocatorDefault, kCFRunLoopBeforeWaiting | kCFRunLoopExit, true, 1999000,
            ^(CFRunLoopObserverRef, CFRunLoopActivity) {
                [weakSelf renderIfNeeded];
            }
        );
        CFRunLoopAddObserver(CFRunLoopGetMain(), _runLoopObserver, kCFRunLoopCommonModes);
    }
    return self;
}
- (void)dealloc {
    CFRunLoopObserverInvalidate(_runLoopObserver);
    CFRelease(_runLoopObserver);
}
- (ipr::metal::LayerRenderer &)_cppRenderer {
    return *_renderer;
}
- (IPRLayer *)layer {
    const auto layer = _renderer->layer();
    _layerBridge = layer ? [IPRLayer _bridgeForCppLayer:layer] : nil;
    return _layerBridge;
}
- (void)setLayer:(IPRLayer *)layer {
    _layerBridge = layer;
    _renderer->setLayer(layer ? [layer _cppLayer] : nullptr);
}
- (id<IPRRenderOutput>)output {
    const auto output = _renderer->output();
    if (_outputBridgeCore != output) {
        if (auto apple = std::dynamic_pointer_cast<AppleRenderOutput>(output)) {
            _outputBridge = apple->bridge();
        } else {
            _outputBridge = output ? [[IPRRenderOutputBridge alloc] initWithCppOutput:output] : nil;
        }
        _outputBridgeCore = output;
    }
    return _outputBridge;
}
- (void)setOutput:(id<IPRRenderOutput>)output {
    _outputBridge = output;
    _outputBridgeCore = output ? std::make_shared<AppleRenderOutput>(output) : nullptr;
    _renderer->setOutput(_outputBridgeCore);
}
- (CGFloat)renderScale {
    return _renderer->renderScale();
}
- (void)setRenderScale:(CGFloat)scale {
    _renderer->setRenderScale(scale);
}
- (void)setNeedsRedraw {
    _renderer->setNeedsRedraw();
}
- (void)renderIfNeeded {
    _renderer->renderIfNeeded();
}
- (BOOL)waitsForCompletion {
    return _renderer->waitsForCompletion();
}
- (void)setWaitsForCompletion:(BOOL)waits {
    _renderer->setWaitsForCompletion(waits);
}
- (NSUInteger)maxFramesInFlight {
    return _renderer->maxFramesInFlight();
}
- (void)setMaxFramesInFlight:(NSUInteger)count {
    _renderer->setMaxFramesInFlight((uint32_t)std::min<NSUInteger>(count, UINT32_MAX));
}
- (void)setFrameCompletionHandler:(void (^)(void))handler {
    _frameCompletionHandler = [handler copy];
    void (^copied)(void) = _frameCompletionHandler;
    _renderer->setFrameCompletionHandler(copied ? [copied] { copied(); } : std::function<void()>{});
}
- (void)processCompletedFrames {
    _renderer->processCompletedFrames();
}
- (void)waitForOutstandingFrames {
    _renderer->waitForOutstandingFrames();
}

- (void)_setRecordsFrameMetrics:(BOOL)enabled {
    _renderer->setRecordsFrameMetrics(enabled);
}

- (void)_setRecordsPasses:(BOOL)enabled {
    _renderer->setRecordsPasses(enabled);
}
- (ipr::FrameMetrics)_lastFrameMetrics {
    return _renderer->lastFrameMetrics();
}
- (void)_setFrameMetricsHandler:(std::function<void(const ipr::FrameMetrics &)>)handler {
    _renderer->setFrameMetricsHandler(std::move(handler));
}
- (void)_setRasterCacheEnabled:(BOOL)enabled {
    _renderer->setRasterCacheEnabled(enabled);
}
- (void)_setCommandQueue:(id<MTLCommandQueue>)queue {
    _renderer->setCommandQueue(queue);
}
- (void)_setSDFCacheEnabled:(BOOL)enabled {
    _renderer->setSDFCacheEnabled(enabled);
}

- (void)_setSDFInterframeCacheEnabled:(BOOL)enabled {
    _renderer->setSDFInterframeCacheEnabled(enabled);
}

- (void)_setUpdateTime:(CFTimeInterval)time {
    _renderer->setUpdateTime(time);
}
- (void)_setTexturePoolBudget:(uint64_t)bytes {
    _renderer->setTexturePoolBudget(bytes);
}
- (void)_setPoisonsReleasedTextures:(BOOL)poisons {
    _renderer->setPoisonsReleasedTextures(poisons);
}
- (uint64_t)_retiredInFlightBytes {
    return _renderer->retiredInFlightBytes();
}
- (void)_releaseTransientResources {
    _renderer->releaseTransientResources();
}
- (ipr::metal::PathCacheStatistics)_pathCacheStatisticsForLayer:(IPRLayer *)layer {
    const auto drawn = _renderer->renderCopy([layer _cppLayer]);
    if (!drawn) {
        return {};
    }
    const auto rasterizer = _renderer->rasterizerForLayer(drawn);
    if (auto shape = std::dynamic_pointer_cast<ipr::metal::ShapeContent>(rasterizer)) {
        return shape->pathCacheStatistics();
    }
    return {};
}
@end
