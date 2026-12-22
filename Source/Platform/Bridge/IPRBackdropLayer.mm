//
//  Created by ktiays on 2026/9/6.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "include/IPRBackdropLayer.h"
#import "Bridge/IPRLayer+Private.h"
#include "Scene/BackdropLayer.h"

IPRBackdropGroupNamespace const IPRBackdropGroupNamespaceOwningContext = @"owningContext";
IPRBackdropGroupNamespace const IPRBackdropGroupNamespaceHostingNamespacedContext = @"hostingNamespacedContext";
IPRBackdropGroupNamespace const IPRBackdropGroupNamespaceGlobal = @"global";

@implementation IPRBackdropLayer {
    void (^_lumaChangedHandler)(CGFloat luma);
}

// Within the implementation, so that it reads the core layer.
static ipr::BackdropLayer *backdrop(IPRBackdropLayer *layer) {
    return static_cast<ipr::BackdropLayer *>(layer->_coreLayer.get());
}

- (instancetype)init {
    return [self _initWithCppLayer:std::make_shared<ipr::BackdropLayer>()];
}

- (NSString *)groupName {
    const auto &name = backdrop(self)->groupName();
    return name ? [[NSString alloc] initWithBytes:name->data() length:name->size() encoding:NSUTF8StringEncoding] : nil;
}

- (void)setGroupName:(NSString *)groupName {
    backdrop(self)->setGroupName(groupName
        ? std::optional<std::string>(std::string(groupName.UTF8String, [groupName lengthOfBytesUsingEncoding:NSUTF8StringEncoding]))
        : std::nullopt);
}

- (IPRBackdropGroupNamespace)groupNamespace {
    switch (backdrop(self)->groupNamespace()) {
        case ipr::BackdropGroupNamespace::hostingNamespacedContext:
            return IPRBackdropGroupNamespaceHostingNamespacedContext;
        case ipr::BackdropGroupNamespace::global:
            return IPRBackdropGroupNamespaceGlobal;
        case ipr::BackdropGroupNamespace::owningContext:
            break;
    }
    return IPRBackdropGroupNamespaceOwningContext;
}

- (void)setGroupNamespace:(IPRBackdropGroupNamespace)groupNamespace {
    auto value = ipr::BackdropGroupNamespace::owningContext;
    if ([groupNamespace isEqualToString:IPRBackdropGroupNamespaceHostingNamespacedContext]) {
        value = ipr::BackdropGroupNamespace::hostingNamespacedContext;
    } else if ([groupNamespace isEqualToString:IPRBackdropGroupNamespaceGlobal]) {
        value = ipr::BackdropGroupNamespace::global;
    }
    backdrop(self)->setGroupNamespace(value);
}

- (BOOL)isEnabled {
    return backdrop(self)->enabled();
}

- (void)setEnabled:(BOOL)enabled {
    backdrop(self)->setEnabled(enabled);
}

- (CGRect)backdropRect {
    const auto &rect = backdrop(self)->backdropRect();
    return CGRectMake(rect.origin.x, rect.origin.y, rect.size.width, rect.size.height);
}

- (void)setBackdropRect:(CGRect)backdropRect {
    backdrop(self)->setBackdropRect(
        {backdropRect.origin.x, backdropRect.origin.y, backdropRect.size.width, backdropRect.size.height});
}

- (CGFloat)marginWidth {
    return backdrop(self)->marginWidth();
}

- (void)setMarginWidth:(CGFloat)marginWidth {
    backdrop(self)->setMarginWidth(marginWidth);
}

- (CGFloat)zoom {
    return backdrop(self)->zoom();
}

- (void)setZoom:(CGFloat)zoom {
    backdrop(self)->setZoom(zoom);
}

- (CGFloat)updateRate {
    return backdrop(self)->updateRate();
}

- (void)setUpdateRate:(CGFloat)updateRate {
    backdrop(self)->setUpdateRate(updateRate);
}

- (CGFloat)lumaUpdateRate {
    return backdrop(self)->lumaUpdateRate();
}

- (void)setLumaUpdateRate:(CGFloat)lumaUpdateRate {
    backdrop(self)->setLumaUpdateRate(lumaUpdateRate);
}

- (CGRect)lumaSubrect {
    const auto &rect = backdrop(self)->lumaSubrect();
    return CGRectMake(rect.origin.x, rect.origin.y, rect.size.width, rect.size.height);
}

- (void)setLumaSubrect:(CGRect)lumaSubrect {
    backdrop(self)->setLumaSubrect(
        {lumaSubrect.origin.x, lumaSubrect.origin.y, lumaSubrect.size.width, lumaSubrect.size.height}
    );
}

- (void (^)(CGFloat))lumaChangedHandler {
    return _lumaChangedHandler;
}

- (void)setLumaChangedHandler:(void (^)(CGFloat))lumaChangedHandler {
    _lumaChangedHandler = [lumaChangedHandler copy];
    if (_lumaChangedHandler) {
        void (^copied)(CGFloat) = _lumaChangedHandler;
        backdrop(self)->setLumaChangedHandler([copied](double luma) {
            copied((CGFloat)luma);
        });
    } else {
        backdrop(self)->setLumaChangedHandler(nullptr);
    }
}

#define IPR_BACKDROP_FLAG(getter, setter, core)                                                            \
    -(BOOL)getter {                                                                                        \
        return backdrop(self)->core();                                                                     \
    }                                                                                                      \
    -(void)setter : (BOOL)value {                                                                          \
        backdrop(self)->setter(value);                                                                     \
    }

IPR_BACKDROP_FLAG(tracksLuma, setTracksLuma, tracksLuma)
IPR_BACKDROP_FLAG(captureOnly, setCaptureOnly, captureOnly)
IPR_BACKDROP_FLAG(allowsInPlaceFiltering, setAllowsInPlaceFiltering, allowsInPlaceFiltering)
IPR_BACKDROP_FLAG(reducesCaptureBitDepth, setReducesCaptureBitDepth, reducesCaptureBitDepth)
IPR_BACKDROP_FLAG(ignoresScreenClip, setIgnoresScreenClip, ignoresScreenClip)
IPR_BACKDROP_FLAG(preallocatesScreenArea, setPreallocatesScreenArea, preallocatesScreenArea)
IPR_BACKDROP_FLAG(disableFilterCache, setDisableFilterCache, disableFilterCache)
IPR_BACKDROP_FLAG(inverseMeshed, setInverseMeshed, inverseMeshed)
IPR_BACKDROP_FLAG(sourceSublayerDefinesBounds, setSourceSublayerDefinesBounds, sourceSublayerDefinesBounds)

#undef IPR_BACKDROP_FLAG

- (CGFloat)scale {
    return backdrop(self)->scale();
}

- (void)setScale:(CGFloat)scale {
    backdrop(self)->setScale(scale);
}

@end
