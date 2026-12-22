//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "PlatformTests/IPRTestSupport.h"
#import "Bridge/IPRLayerRenderer+Private.h"
#import "Bridge/IPRLayer+Private.h"
#import "include/IPRShapeLayer.h"
#import "include/IPRBackdropLayer.h"
#import "Bridge/Shapes/IPRShapeLayer+Private.h"
#include "Scene/ShapeLayer.h"
#include "Scene/BackdropLayer.h"

@interface IPRShapeBridgeTests : XCTestCase
@end

@implementation IPRShapeBridgeTests
- (void)testShapeStateAndTopologySurviveWrapperRelease {
    std::shared_ptr<ipr::ShapeLayer> shape;
    __weak IPRShapeLayer *released;
    std::shared_ptr<const ipr::path::PathTopology> topology;
    @autoreleasepool {
        IPRShapeLayer *bridge = [IPRShapeLayer new];
        released = bridge;
        bridge.path = [IPRPath pathWithRect:CGRectMake(1, 2, 8, 9)];
        bridge.fillColor = IPRColorMake(0.25, 0.5, 0.75, 1);
        bridge.stroke = [[IPRPathStrokeStyle alloc] initWithWidth:2];
        shape = std::dynamic_pointer_cast<ipr::ShapeLayer>([bridge _cppLayer]);
        XCTAssertTrue(shape != nullptr);
        topology = shape->topology(1);
        XCTAssertTrue(topology->ok);
    }
    XCTAssertNil(released);
    XCTAssertTrue(shape->topology(1) == topology);
    IPRShapeLayer *restored = (IPRShapeLayer *)[IPRLayer _bridgeForCppLayer:shape];
    XCTAssertTrue([restored isKindOfClass:IPRShapeLayer.class]);
    XCTAssertEqual(restored.fillColor.green, 0.5f);
    XCTAssertEqual(restored.stroke.width, 2);
    IPRPath *copy = restored.path;
    [copy removeAllPoints];
    XCTAssertFalse(restored.path.empty);
    shape->setStroke(std::nullopt);
    XCTAssertNil(restored.stroke);
    auto backdrop = std::make_shared<ipr::BackdropLayer>();
    XCTAssertTrue([[IPRLayer _bridgeForCppLayer:backdrop] isKindOfClass:IPRBackdropLayer.class]);
}

- (void)testCppColorAndGeometryChangesPreserveCacheBoundaries {
    IPR_REQUIRE_METAL();
    IPRShapeLayer *bridge = [IPRShapeLayer new];
    bridge.frame = CGRectMake(0, 0, 32, 32);
    bridge.path = [IPRPath pathWithRect:CGRectMake(4, 4, 20, 20)];
    auto shape = std::dynamic_pointer_cast<ipr::ShapeLayer>([bridge _cppLayer]);
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:bridge renderScale:1];
    [harness render];
    NSData *before = [harness.output readback];
    auto content = (IPRShapeLayerContent *)bridge.content;
    const auto stats = [harness.renderer _pathCacheStatisticsForLayer:bridge];
    __block unsigned notifications = 0;
    id token = [[NSNotificationCenter defaultCenter] addObserverForName:IPRLayerContentDidChangeNotification object:content queue:nil usingBlock:^(NSNotification *note) {
        ++notifications;
    }];
    const auto revision = shape->rasterRevision();
    shape->setFillColor({1, 0, 0, 1});
    XCTAssertEqual(notifications, 1u);
    XCTAssertEqual(shape->rasterRevision(), revision + 1);
    [harness render];
    XCTAssertNotEqualObjects(before, [harness.output readback]);
    const auto recolored = [harness.renderer _pathCacheStatisticsForLayer:bridge];
    XCTAssertEqual(stats.preparations, recolored.preparations);
    XCTAssertEqual(stats.materializations, recolored.materializations);
    shape->setFillColor({1, 0, 0, 1});
    XCTAssertEqual(notifications, 1u);
    shape->setFills(false);
    XCTAssertEqual(notifications, 2u);
    [[NSNotificationCenter defaultCenter] removeObserver:token];
}
@end
