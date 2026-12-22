//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import <XCTest/XCTest.h>
#import "Bridge/IPRLayer+Private.h"
#import "Bridge/IPRLayerRenderContent+Private.h"
#import "Bridge/Filters/IPRFilter+Private.h"
#import "PlatformTests/IPRTestSupport.h"
#include <type_traits>

@interface IPRRenderContentBridgeTests : XCTestCase
@end

@implementation IPRRenderContentBridgeTests

- (void)testEncodingConversionPreservesIndependentAPITypes {
    static_assert(!std::is_same_v<IPRContentEncoding, ipr::ContentEncoding>);
    static_assert(!std::is_same_v<IPRRenderContentKind, ipr::RenderContentKind>);
    const IPRContentEncoding encodings[] = {
        IPRContentEncodingMakeColor(),
        IPRContentEncodingMakeField(false),
        IPRContentEncodingMakeField(true),
        {static_cast<IPRRenderContentKind>(127), false},
    };
    for (const auto &encoding : encodings) {
        const auto native = ipr::bridge::cppEncoding(encoding);
        XCTAssertEqual(static_cast<unsigned>(native.kind), static_cast<unsigned>(encoding.kind));
        XCTAssertEqual(native.empty, encoding.empty);
        const auto restored = ipr::bridge::objcEncoding(native);
        XCTAssertEqual(restored.kind, encoding.kind);
        XCTAssertEqual(restored.empty, encoding.empty);
    }
    XCTAssertEqual(IPRContentEncodingMakeColor().kind, IPRRenderContentKindColor);
    XCTAssertEqual(IPRContentEncodingMakeField(true).kind, IPRRenderContentKindField);
}

- (void)testDeferredCopiesRetainNestedResultsWithoutRetainingLayer {
    IPRLayerRenderContent *copy;
    std::weak_ptr<ipr::metal::RenderContent> retainedChild;
    std::weak_ptr<ipr::metal::DeferredGroup> retainedGroup;
    std::weak_ptr<ipr::Layer> weakLayer;
    @autoreleasepool {
        IPRLayerRenderContent *barrier = [IPRLayerRenderContent new];
        auto group = std::make_shared<ipr::metal::DeferredGroup>();
        auto layer = std::make_shared<ipr::Layer>();
        weakLayer = layer;
        group->layer = layer;
        group->capturesBackdrop = true;
        group->context.mapping = ipr::rendering::ContextMapping::translation({12, 24});
        auto child = std::make_shared<ipr::metal::RenderContent>();
        child->deferredGroup = std::make_shared<ipr::metal::DeferredGroup>();
        group->children.push_back(child);
        retainedChild = child;
        retainedGroup = group;
        [barrier _cppRenderContent]->deferredGroup = group;
        copy = [barrier copy];
        XCTAssertTrue([copy _cppRenderContent]->deferredGroup == group);
    }
    XCTAssertTrue(weakLayer.expired());
    XCTAssertFalse(retainedChild.expired());
    XCTAssertFalse(retainedGroup.expired());
    auto &group = [copy _cppRenderContent]->deferredGroup;
    XCTAssertTrue(group->capturesBackdrop);
    XCTAssertTrue(group->children.front()->deferredGroup != nullptr);
    auto executionContext = group->context;
    executionContext.mapping.offset.x = 99;
    XCTAssertEqual(group->context.mapping.offset.x, 12);
    copy = nil;
    XCTAssertTrue(retainedGroup.expired());
    XCTAssertTrue(retainedChild.expired());
}

- (void)testCopyRetainsTextureAndCopiesRegionState {
    IPR_REQUIRE_METAL();
    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    MTLTextureDescriptor *descriptor = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:64 height:32 mipmapped:NO];
    id<MTLTexture> texture = [device newTextureWithDescriptor:descriptor];
    IPRLayerRenderContent *result = [IPRLayerRenderContent new];
    auto core = [result _cppRenderContent];
    core->surface = ipr::metal::SurfaceTable::fallback().surface(texture);
    core->frame = {1.25, -2.5, 16, 8};
    core->atlasRect = {0.25, 0.25, 0.5, 0.5};
    core->sampleRect = {0, 0, 1, 1};
    core->opacity = 0.5;
    core->state = ipr::RenderState::Empty;
    core->encoding = ipr::fieldEncoding(true);
    IPRLayerRenderContent *copy = [result copy];
    auto copied = [copy _cppRenderContent];
    XCTAssertTrue(copied != core);
    XCTAssertEqual(copy.texture, texture);
    XCTAssertEqual(copied->state, ipr::RenderState::Empty);
    XCTAssertEqual(copy.encoding.kind, IPRRenderContentKindField);
    XCTAssertTrue(copy.encoding.empty);
    copied->frame.origin.x = 100;
    XCTAssertEqual(result.frame.origin.x, 1.25);
    const auto region = [result regionWithRenderScale:2];
    XCTAssertEqual(region.frameMinPx.x, 2.5);
    XCTAssertEqual(region.frameMinPx.y, -5);
    XCTAssertEqual(region.sourcePixelWidth, 32);
    XCTAssertEqual(region.sourcePixelHeight, 16);
    XCTAssertEqual(region.scaleX, 1);
    XCTAssertEqual(region.scaleY, 1);
}

- (void)testWeakLayerReferenceDoesNotRecreateReleasedWrapper {
    IPRLayerRenderContent *result = [IPRLayerRenderContent new];
    std::shared_ptr<ipr::Layer> coreLayer;
    __weak IPRLayer *released;
    @autoreleasepool {
        IPRLayer *layer = [IPRLayer new];
        coreLayer = [layer _cppLayer];
        released = layer;
        [result _setLayer:layer];
        XCTAssertEqual(result.layer, layer);
    }
    XCTAssertNil(released);
    XCTAssertNil(result.layer);
    XCTAssertFalse([result _cppRenderContent]->layer.expired());
    coreLayer.reset();
    XCTAssertTrue([result _cppRenderContent]->layer.expired());
}

- (void)testCppBindingsAreTheFilterInputLookupAuthority {
    IPRLayer *layer = [IPRLayer new];
    IPRLayerRenderContent *result = [IPRLayerRenderContent new];
    IPRLayerRenderContent *source = [IPRLayerRenderContent new];
    IPRFilterInputs *inputs = [[IPRFilterInputs alloc] initWithResult:result];
    [inputs _setSource:source forLayer:layer];
    XCTAssertEqual(inputs.result, result);
    XCTAssertEqual([inputs sourceForLayer:layer], source);
    XCTAssertTrue([inputs _cppFilterInputs].sourceForLayer([layer _cppLayer]) == [source _cppRenderContent]);
    auto replacement = std::make_shared<ipr::metal::RenderContent>();
    replacement->opacity = 0.25;
    [inputs _cppFilterInputs].setSource(replacement, [layer _cppLayer]);
    IPRLayerRenderContent *wrapped = [inputs sourceForLayer:layer];
    XCTAssertTrue([wrapped _cppRenderContent] == replacement);
    XCTAssertEqual(wrapped.opacity, 0.25);
    XCTAssertEqual([inputs sourceForLayer:layer], wrapped);
    [inputs _cppFilterInputs].setSource(nullptr, [layer _cppLayer]);
    XCTAssertNil([inputs sourceForLayer:layer]);
    [inputs _cppFilterInputs].result = replacement;
    XCTAssertTrue([inputs.result _cppRenderContent] == replacement);
}

- (void)testCppInputsRetainSourceLayersWithoutRetainingTheirParents {
    ipr::metal::FilterInputs inputs;
    auto parent = std::make_shared<ipr::Layer>();
    auto layer = std::make_shared<ipr::Layer>();
    parent->addSublayer(layer);
    std::weak_ptr<ipr::Layer> retained = layer;
    inputs.setSource(std::make_shared<ipr::metal::RenderContent>(), layer);
    layer.reset();
    parent.reset();
    XCTAssertFalse(retained.expired());
    XCTAssertEqual(retained.lock()->superlayer(), nullptr);
    inputs.sources.clear();
    XCTAssertTrue(retained.expired());
}

@end
