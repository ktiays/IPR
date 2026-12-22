//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "Bridge/Contents/IPRLayerContentBridge.h"
#import "Bridge/Contents/IPRLayerContent+Private.h"
#import "include/IPRLayerEncodedContent.h"
#import "include/IPRLayerImageContent.h"
#import "Bridge/IPRRenderContext+Private.h"
#import "Bridge/Shapes/IPRShapeLayer+Private.h"
#include "Scene/EncodedContent.h"
#include "Scene/ImageContent.h"
#include "Metal/Contents/ContentRegistry.h"
#include "Metal/TaskRecorder.h"
#include "Scene/ShapeContent.h"
#import "Bridge/IPRLayerOutput+Private.h"
#include <array>
#include <unordered_map>

namespace ipr::bridge {
namespace {
NSMapTable<NSValue *, id<IPRLayerContent>> *bridges() {
    static NSMapTable *values;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        values = [NSMapTable strongToWeakObjectsMapTable];
    });
    return values;
}

/// The model of an external Objective-C content: size, invalidation and preparation state forwarded
/// to the object. Rasterization belongs to `AppleContentRasterizer`.
class AppleContent : public ipr::LayerContent {
public:
    explicit AppleContent(id<IPRLayerContent> value) : value_(value) {
        observer_ = [[NSNotificationCenter defaultCenter] addObserverForName:IPRLayerContentDidChangeNotification object:value queue:nil usingBlock:^(NSNotification *notification) {
            didChange([notification.userInfo[IPRContentLayoutOnlyKey] boolValue]);
        }];
    }
    ~AppleContent() override {
        [[NSNotificationCenter defaultCenter] removeObserver:observer_];
    }
    id<IPRLayerContent> bridge() const { return value_; }
    Size contentSize(double scale) override {
        const auto size = [value_ contentSizeForRenderScale:scale];
        return {size.width, size.height};
    }
    Size rasterSize(double scale) override {
        const auto size = IPRContentRasterSize(value_, scale);
        return {size.width, size.height};
    }
    bool isImageContent() const override { return [value_ isKindOfClass:IPRLayerImageContent.class]; }
    bool requiresHighPrecisionTexture() const override {
        return [value_ respondsToSelector:@selector(requiresHighPrecisionTexture)] && [value_ requiresHighPrecisionTexture];
    }
    RenderState preparationState() const override {
        return [value_ respondsToSelector:@selector(ipr_preparationState)] ? static_cast<RenderState>([(id<IPRContentPreparation>)value_ ipr_preparationState]) : RenderState::Ready;
    }
private:
    id<IPRLayerContent> value_;
    id observer_;
};

/// The rasterizer of an external Objective-C content: the rendering callbacks with the render
/// context copied in and out, so the callback's context mutations reach the renderer.
class AppleContentRasterizer : public metal::ContentRasterizer {
public:
    explicit AppleContentRasterizer(AppleContent &content) : content_(content) {}
    ipr::LayerContent &model() const override { return content_; }
    bool render(id<MTLTexture> texture, CGRect rect, metal::RenderContext &context) override {
        // The object encodes into the command buffer itself: the frame's earlier work is encoded
        // first, and what the renderer encodes for it meanwhile is encoded as it asks.
        const metal::TaskRecordingSuspension suspension;
        const metal::RenderPassTask openOnEntry = context.currentRenderTask;
        IPRRenderContext *pass = [IPRRenderContext _contextWithCppContext:context];
        const bool result = [content_.bridge() renderContentToTexture:texture atlasRect:rect inContext:pass];
        context = [pass _cppRenderContext];
        metal::endRenderPassLeftOpenByCallback(context, openOnEntry, "an external content's rendering", openPassGate_);
        return result;
    }
    id<MTLTexture> standaloneTexture(CGSize size, metal::RenderContext &context) override {
        id<IPRLayerContent> value = content_.bridge();
        if (![value respondsToSelector:@selector(standaloneTextureForTargetPixelSize:inContext:)]) {
            return nil;
        }
        const metal::TaskRecordingSuspension suspension;
        const metal::RenderPassTask openOnEntry = context.currentRenderTask;
        IPRRenderContext *pass = [IPRRenderContext _contextWithCppContext:context];
        id<MTLTexture> texture = [value standaloneTextureForTargetPixelSize:size inContext:pass];
        context = [pass _cppRenderContext];
        metal::endRenderPassLeftOpenByCallback(context, openOnEntry, "an external content's standalone texture", openPassGate_);
        return texture;
    }
    void discardUnrenderedTextures() override {
        // A subclass of a built-in content that calls its superclass renders through the
        // superclass's own rasterizer.
        id<IPRLayerContent> value = content_.bridge();
        if ([value respondsToSelector:@selector(_discardUnrenderedTextures)]) {
            [(id<IPRCppContentBridge>)value _discardUnrenderedTextures];
        }
    }
private:
    AppleContent &content_;
    DiagnosticGate openPassGate_;
};

std::shared_ptr<metal::ContentRasterizer> createAppleContentRasterizer(const std::shared_ptr<ipr::LayerContent> &content) {
    return std::make_shared<AppleContentRasterizer>(static_cast<AppleContent &>(*content));
}

void registerAppleContentRasterizer() {
    static const bool registered = [] {
        // The drawing callback reads the application's state.
        metal::registerContentRasterizerFactory(
            {.matches = metal::matchesContent<AppleContent>, .create = createAppleContentRasterizer, .frozenInput = false}
        );
        return true;
    }();
    (void)registered;
}

std::unordered_map<void *, std::weak_ptr<ipr::LayerContent>> externalContents;

struct ContentBridgeEntry {
    Class bridgeClass;
    bool (*matches)(const ipr::LayerContent &content);
};

/// Adding a built-in content: its Core header, one row here, and one row in the Metal content registry.
const std::array<ContentBridgeEntry, 4> &builtInContents() {
    static const std::array<ContentBridgeEntry, 4> entries = {{
        {IPRLayerOutputContent.class, metal::matchesContent<ipr::LayerOutputContent>},
        {IPRLayerImageContent.class, metal::matchesContent<ipr::ImageContent>},
        {IPRShapeLayerContent.class, metal::matchesContent<ipr::ShapeContent>},
        {IPRLayerEncodedContent.class, metal::matchesContent<ipr::EncodedContent>},
    }};
    return entries;
}
} // namespace

// Exact classes only: a subclass overriding the rendering callbacks keeps its own behavior through
// the external path.
bool isBuiltInContent(id<IPRLayerContent> value) {
    Class type = [value class];
    for (const auto &entry : builtInContents()) {
        if (entry.bridgeClass == type) {
            return true;
        }
    }
    return false;
}
void registerContentBridge(id<IPRLayerContent> bridge, const ipr::LayerContent *value) {
    @synchronized (bridges()) {
        [bridges() setObject:bridge forKey:[NSValue valueWithPointer:value]];
    }
}
void unregisterContentBridge(const ipr::LayerContent *value, id bridge) {
    @synchronized (bridges()) {
        id current = [bridges() objectForKey:[NSValue valueWithPointer:value]];
        if (!current || current == bridge) {
            [bridges() removeObjectForKey:[NSValue valueWithPointer:value]];
        }
    }
}
std::shared_ptr<ipr::LayerContent> content(id<IPRLayerContent> value) {
    if (!value) {
        return nullptr;
    }
    if (isBuiltInContent(value)) {
        return [(id<IPRCppContentBridge>)value _cppContent];
    }
    registerAppleContentRasterizer();
    @synchronized (bridges()) {
        std::erase_if(externalContents, [](const auto &entry) { return entry.second.expired(); });
        auto &cached = externalContents[(__bridge void *)value];
        if (auto existing = cached.lock()) {
            return existing;
        }
        auto result = std::make_shared<AppleContent>(value);
        cached = result;
        return result;
    }
}
id<IPRLayerContent> contentBridge(std::shared_ptr<ipr::LayerContent> value) {
    if (!value) {
        return nil;
    }
    if (auto external = std::dynamic_pointer_cast<AppleContent>(value)) {
        return external->bridge();
    }
    @synchronized (bridges()) {
        id<IPRLayerContent> existing = [bridges() objectForKey:[NSValue valueWithPointer:value.get()]];
        if (existing) {
            return existing;
        }
        for (const auto &entry : builtInContents()) {
            if (entry.matches(*value)) {
                return [(id<IPRCppContentBridge>)[entry.bridgeClass alloc] _initWithCppContent:value];
            }
        }
        return nil;
    }
}
} // namespace ipr::bridge
