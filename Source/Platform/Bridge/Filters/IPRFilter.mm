//
//  Created by ktiays on 2026/9/6.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "Bridge/Filters/IPRFilter+Private.h"
#import "Bridge/IPRLayer+Private.h"
#import "Bridge/IPRLayerRenderContent+Private.h"

NSNotificationName const IPRFilterDidChangeNotification = @"IPRFilterDidChangeNotification";

@implementation IPRFilterInputs {
    IPRLayerRenderContent *_resultBridge;
    // Retain the public wrappers associated with C++ bindings; this is not the lookup authority.
    std::unordered_map<const ipr::Layer *, std::pair<IPRLayer *, IPRLayerRenderContent *>> _sourceBridges;
}

- (instancetype)initWithResult:(IPRLayerRenderContent *)result {
    self = [super init];
    if (self) {
        _cppInputs.result = result ? [result _cppRenderContent] : nullptr;
        _resultBridge = result;
    }
    return self;
}

- (ipr::metal::FilterInputs &)_cppFilterInputs {
    return _cppInputs;
}

- (IPRLayerRenderContent *)result {
    if ((_resultBridge ? [_resultBridge _cppRenderContent] : nullptr) != _cppInputs.result) {
        _resultBridge = _cppInputs.result ? [[IPRLayerRenderContent alloc] _initWithCppContent:_cppInputs.result] : nil;
    }
    return _resultBridge;
}

- (void)_setSource:(IPRLayerRenderContent *)source forLayer:(IPRLayer *)layer {
    if (!layer) {
        return;
    }
    auto coreLayer = [layer _cppLayer];
    _cppInputs.setSource(source ? [source _cppRenderContent] : nullptr, coreLayer);
    if (source) {
        _sourceBridges[coreLayer.get()] = {layer, source};
    } else {
        _sourceBridges.erase(coreLayer.get());
    }
}

- (IPRLayerRenderContent *)sourceForLayer:(IPRLayer *)layer {
    if (!layer) {
        return nil;
    }
    auto coreLayer = [layer _cppLayer];
    auto source = _cppInputs.sourceForLayer(coreLayer);
    if (!source) {
        _sourceBridges.erase(coreLayer.get());
        return nil;
    }
    auto &bridge = _sourceBridges[coreLayer.get()];
    if (!bridge.second || [bridge.second _cppRenderContent] != source) {
        bridge = {layer, [[IPRLayerRenderContent alloc] _initWithCppContent:source]};
    }
    return bridge.second;
}

@end

@implementation IPRFilterOutput

+ (instancetype)outputWithTexture:(id<MTLTexture>)texture encoding:(IPRContentEncoding)encoding {
    IPRFilterOutput *output = [[self alloc] init];
    output->_texture = texture;
    output->_encoding = ipr::bridge::cppEncoding(encoding);
    return output;
}

- (id<MTLTexture>)texture {
    return _texture;
}

- (IPRContentEncoding)encoding {
    return ipr::bridge::objcEncoding(_encoding);
}

@end
