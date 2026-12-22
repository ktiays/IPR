//
//  Created by ktiays on 2026/9/18.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "Bridge/IPRLayerOutput+Private.h"
#import "Bridge/IPRLayer+Private.h"
#import "Bridge/Contents/IPRLayerContentBridge.h"
@implementation IPRLayerOutput {
    std::shared_ptr<ipr::LayerOutput> _coreOutput;
}
- (instancetype)initWithSourceLayer:(IPRLayer *)source updateMode:(IPRLayerOutputUpdateMode)mode {
    self = [super init];
    if (self) {
        _coreOutput = std::make_shared<ipr::LayerOutput>([source _cppLayer], static_cast<ipr::LayerOutputUpdateMode>(mode));
    }
    return self;
}
- (instancetype)_initWithCppOutput:(std::shared_ptr<ipr::LayerOutput>)output {
    self = [super init];
    if (self) {
        _coreOutput = std::move(output);
    }
    return self;
}
- (std::shared_ptr<ipr::LayerOutput>)_cppOutput { return _coreOutput; }
- (IPRLayer *)sourceLayer { return [IPRLayer _bridgeForCppLayer:_coreOutput->sourceLayer()]; }
- (IPRLayerOutputUpdateMode)updateMode { return static_cast<IPRLayerOutputUpdateMode>(_coreOutput->updateMode()); }
- (void)requestUpdate { _coreOutput->requestUpdate(); }
@end

@implementation IPRLayerOutputContent {
    std::shared_ptr<ipr::LayerOutputContent> _coreContent;
    IPRLayerOutput *_output;
}
- (instancetype)initWithOutput:(IPRLayerOutput *)output {
    self = [super init];
    if (self) {
        _output = output;
        _coreContent = std::make_shared<ipr::LayerOutputContent>([output _cppOutput]);
        ipr::bridge::registerContentBridge(self, _coreContent.get());
    }
    return self;
}
- (instancetype)_initWithCppContent:(std::shared_ptr<ipr::LayerContent>)content {
    self = [super init];
    if (self) {
        _coreContent = std::static_pointer_cast<ipr::LayerOutputContent>(std::move(content));
        _output = [[IPRLayerOutput alloc] _initWithCppOutput:_coreContent->output()];
        ipr::bridge::registerContentBridge(self, _coreContent.get());
    }
    return self;
}
- (void)dealloc {
    ipr::bridge::unregisterContentBridge(_coreContent.get(), self);
}
- (IPRLayerOutput *)output { return _output; }
- (std::shared_ptr<ipr::LayerContent>)_cppContent { return _coreContent; }
- (CGSize)contentSizeForRenderScale:(CGFloat)scale {
    const auto size = _coreContent->contentSize(scale);
    return CGSizeMake(size.width, size.height);
}
- (BOOL)renderContentToTexture:(id<MTLTexture>)texture atlasRect:(CGRect)rect inContext:(IPRRenderContext *)context {
    return NO;
}
@end
