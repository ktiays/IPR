//
//  Created by ktiays on 2025/10/29.
//  Copyright (c) 2025 ktiays. All rights reserved.
//

#include <vector>
#include <memory>
#include "Scene/Layer.h"

#import <Metal/Metal.h>

#import "include/IPRLayer.h"


NS_ASSUME_NONNULL_BEGIN

@class IPRLayerRenderer;

struct IPRLayerPtrHash {
    size_t operator()(const IPRLayer * _Nonnull layer) const noexcept {
        return reinterpret_cast<size_t>(layer);
    }
};

struct IPRLayerPtrEqual {
    bool operator()(const IPRLayer * _Nonnull lhs, const IPRLayer * _Nonnull rhs) const noexcept {
        return lhs == rhs;
    }
};

@interface IPRLayer () {
@package
    std::shared_ptr<ipr::Layer> _coreLayer;

}

+ (nullable IPRLayer *)_existingBridgeForCppLayer:(const ipr::Layer *)layer;
+ (IPRLayer *)_bridgeForCppLayer:(std::shared_ptr<ipr::Layer>)layer;
- (instancetype)_initWithCppLayer:(std::shared_ptr<ipr::Layer>)layer NS_DESIGNATED_INITIALIZER;
- (std::shared_ptr<ipr::Layer>)_cppLayer;
- (const std::vector<IPRLayer *> &)_sublayers;

- (void)_setNeedsLayout;
- (void)_setNeedsContentUpdate;
- (void)_contentDidChangeFromCore;
/// Drops the content wrapper when the engine's content no longer matches it.
- (void)_refreshContentBridge;
/// Posts the public content notification for content the layer owns, without invalidating the
/// engine's content revision a second time from the notification handler.
- (void)_publishCoreContentChangeForContent:(id<IPRLayerContent>)content;

/// Notification handlers (also used by subclasses that register internal contents / filters).
- (void)_contentDidChangeNotification:(NSNotification *)notification;

@end

NS_ASSUME_NONNULL_END
