//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import <XCTest/XCTest.h>
#import "Bridge/IPRLayer+Private.h"
#import "Bridge/IPRLayerRenderer+Private.h"
#import "PlatformTests/IPRTestSupport.h"

@interface IPRLayerBridgeChild : IPRLayer
@property (nonatomic) NSUInteger attachmentCount;
@end

@implementation IPRLayerBridgeChild
@end

@interface IPRLayerBridgeTests : XCTestCase
@end

@implementation IPRLayerBridgeTests

- (void)testExplicitPropertyMatchingUsesCoreValuesAndWeakSources {
    IPRLayer *target = [IPRLayer new];
    __weak IPRLayer *weakSource;
    @autoreleasepool {
        IPRLayer *source = [IPRLayer new];
        weakSource = source;
        source.cornerRadius = 12;
        [target matchProperties:IPRLayerPropertyCornerRadii | IPRLayerPropertyClipToBounds fromLayer:source];
        XCTAssertEqual(target.cornerRadius, 12);
        XCTAssertEqual([target propertyMatchSource:IPRLayerPropertyCornerRadii], source);
        [source _cppLayer]->setCornerRadius(20);
        source.clipToBounds = YES;
        XCTAssertEqual(target.cornerRadius, 20);
        XCTAssertTrue(target.clipToBounds);
        XCTAssertThrowsSpecificNamed([source matchProperties:IPRLayerPropertyCornerRadii fromLayer:target], NSException, NSInvalidArgumentException);
        [target removePropertyMatches:IPRLayerPropertyCornerRadii];
        source.cornerRadius = 30;
        XCTAssertEqual(target.cornerRadius, 20);
    }
    XCTAssertNil(weakSource);
    XCTAssertNil([target propertyMatchSource:IPRLayerPropertyClipToBounds]);
    XCTAssertTrue(target.clipToBounds);
}

- (void)testCppReparentingPreservesSubclassIdentityAndReleasesDetachedWrapper {
    IPRLayer *left = [IPRLayer new];
    IPRLayer *right = [IPRLayer new];
    std::shared_ptr<ipr::Layer> core;
    __weak IPRLayerBridgeChild *weakChild;
    @autoreleasepool {
        IPRLayerBridgeChild *child = [IPRLayerBridgeChild new];
        weakChild = child;
        core = [child _cppLayer];
        [left addSublayer:child];
        [right _cppLayer]->addSublayer(core);
        XCTAssertTrue([left _cppLayer]->sublayers().empty());
        XCTAssertEqual([right _sublayers].front(), child);
        XCTAssertEqual(child.superlayer, right);
        XCTAssertEqual([IPRLayer _bridgeForCppLayer:core], child);
    }
    XCTAssertNotNil(weakChild);
    @autoreleasepool {
        core->removeFromSuperlayer();
    }
    XCTAssertTrue([right _sublayers].empty());
    XCTAssertNil(weakChild);
    XCTAssertEqual(core->superlayer(), nullptr);
}

- (void)testParentDestructionClearsSurvivingChildAncestry {
    IPRLayer *child = [IPRLayer new];
    __weak IPRLayer *weakParent;
    @autoreleasepool {
        IPRLayer *parent = [IPRLayer new];
        weakParent = parent;
        [parent addSublayer:child];
    }
    XCTAssertNil(weakParent);
    XCTAssertNil(child.superlayer);
    XCTAssertEqual([child _cppLayer]->superlayer(), nullptr);
}

- (void)testCppTreeCanBeWrappedAndKeepsChildOrder {
    auto core = std::make_shared<ipr::Layer>();
    auto first = std::make_shared<ipr::Layer>();
    auto second = std::make_shared<ipr::Layer>();
    core->addSublayer(first);
    core->addSublayer(second);
    IPRLayer *bridge = [IPRLayer _bridgeForCppLayer:core];
    XCTAssertTrue([[bridge _sublayers].front() _cppLayer] == first);
    core->addSublayer(first);
    XCTAssertTrue([[bridge _sublayers].front() _cppLayer] == second);
    XCTAssertTrue([[bridge _sublayers].back() _cppLayer] == first);
}

- (void)testReaddingAChildRegeneratesItsContent {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 32, 32);
    IPRLayer *child = [IPRLayer new];
    child.frame = root.frame;
    child.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(32, 32) color:simd_make_float4(1, 0, 0, 1)];
    [root addSublayer:child];
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    [harness.renderer _setRecordsFrameMetrics:YES];
    [harness render];
    [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].atlasRasterAttempts, 0u);
    [root addSublayer:child];
    [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].atlasRasterAttempts, 1u);
    [root _cppLayer]->addSublayer([child _cppLayer]);
    [harness render];
    XCTAssertEqual([harness.renderer _lastFrameMetrics].atlasRasterAttempts, 1u);
}

- (void)testPropertiesUseTheCppLayerStorage {
    IPRLayer *layer = [IPRLayer new];
    layer.bounds = CGRectMake(-4, 7, 120, 80);
    layer.position = CGPointMake(30, 40);
    layer.anchorPoint = CGPointMake(-0.25, 1.5);
    layer.opacity = 0.375;
    layer.clipToBounds = YES;
    XCTAssertEqual([layer _cppLayer]->bounds().origin.x, -4);
    XCTAssertEqual([layer _cppLayer]->bounds().size.height, 80);
    XCTAssertEqual([layer _cppLayer]->position().y, 40);
    XCTAssertEqual([layer _cppLayer]->anchorPoint().x, -0.25);
    XCTAssertEqual([layer _cppLayer]->opacity(), 0.375);
    XCTAssertTrue([layer _cppLayer]->clipToBounds());

    // Reading through the bridge must observe core state, not a mirrored Objective-C property.
    [layer _cppLayer]->setBounds({8, 9, 10, 11});
    [layer _cppLayer]->setPosition({12, 13});
    [layer _cppLayer]->setAnchorPoint({0, 1});
    [layer _cppLayer]->setOpacity(0.75);
    [layer _cppLayer]->setClipToBounds(false);
    XCTAssertTrue(CGRectEqualToRect(layer.bounds, CGRectMake(8, 9, 10, 11)));
    XCTAssertTrue(CGPointEqualToPoint(layer.position, CGPointMake(12, 13)));
    XCTAssertTrue(CGPointEqualToPoint(layer.anchorPoint, CGPointMake(0, 1)));
    XCTAssertEqual(layer.opacity, 0.75);
    XCTAssertFalse(layer.clipToBounds);
}

- (void)testCppChangesInvalidateTheExistingHierarchy {
    IPRLayer *parent = [IPRLayer new];
    IPRLayer *child = [IPRLayer new];
    [parent addSublayer:child];
    const auto parentRevision = [parent _cppLayer]->rasterRevision();
    const auto childRevision = [child _cppLayer]->rasterRevision();
    [child _cppLayer]->setOpacity(0.5);
    XCTAssertEqual([parent _cppLayer]->rasterRevision(), parentRevision + 1);
    XCTAssertEqual([child _cppLayer]->rasterRevision(), childRevision);
    [child _cppLayer]->setBounds({0, 0, 20, 30});
    XCTAssertEqual([parent _cppLayer]->rasterRevision(), parentRevision + 2);
    XCTAssertEqual([child _cppLayer]->rasterRevision(), childRevision + 1);
    [child _cppLayer]->setBounds({0, 0, 20, 30});
    XCTAssertEqual([parent _cppLayer]->rasterRevision(), parentRevision + 2);
}

- (void)testCoreMayOutliveItsObjectiveCBridge {
    std::shared_ptr<ipr::Layer> core;
    __weak IPRLayer *released;
    @autoreleasepool {
        IPRLayer *layer = [IPRLayer new];
        released = layer;
        core = [layer _cppLayer];
    }
    XCTAssertNil(released);
    core->setOpacity(0.5);
    XCTAssertEqual(core->opacity(), 0.5);
}

- (void)testTransformAndGravityConversion {
    IPRLayer *layer = [IPRLayer new];
    const CATransform3D transform = {
        1, 2, 3, 4, 5, 6, 7, 8,
        9, 10, 11, 12, 13, 14, 15, 16,
    };
    layer.transform = transform;
    const auto entries = [layer _cppLayer]->transform().values();
    for (size_t index = 0; index < 16; ++index) {
        XCTAssertEqual(entries[index], index + 1);
    }
    XCTAssertTrue(CATransform3DEqualToTransform(layer.transform, transform));
    [layer _cppLayer]->setTransform({});
    XCTAssertTrue(CATransform3DIsIdentity(layer.transform));
    const std::pair<IPRLayerContentGravity, ipr::ContentGravity> gravities[] = {
        {IPRLayerContentGravityBottom, ipr::ContentGravity::Bottom},
        {IPRLayerContentGravityBottomLeft, ipr::ContentGravity::BottomLeft},
        {IPRLayerContentGravityBottomRight, ipr::ContentGravity::BottomRight},
        {IPRLayerContentGravityCenter, ipr::ContentGravity::Center},
        {IPRLayerContentGravityLeft, ipr::ContentGravity::Left},
        {IPRLayerContentGravityResize, ipr::ContentGravity::Resize},
        {IPRLayerContentGravityResizeAspect, ipr::ContentGravity::ResizeAspect},
        {IPRLayerContentGravityResizeAspectFill, ipr::ContentGravity::ResizeAspectFill},
        {IPRLayerContentGravityRight, ipr::ContentGravity::Right},
        {IPRLayerContentGravityTop, ipr::ContentGravity::Top},
        {IPRLayerContentGravityTopLeft, ipr::ContentGravity::TopLeft},
        {IPRLayerContentGravityTopRight, ipr::ContentGravity::TopRight},
    };
    for (const auto &[bridge, core] : gravities) {
        layer.contentGravity = bridge;
        XCTAssertTrue([layer _cppLayer]->contentGravity() == core);
        XCTAssertEqual(layer.contentGravity, bridge);
    }
}

@end
