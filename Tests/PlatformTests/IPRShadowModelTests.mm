//
//  Created by ktiays on 2026/10/7.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import <XCTest/XCTest.h>
#import "include/IPRLayer.h"
#import "Bridge/IPRLayer+Private.h"

@interface IPRShadowModelTests : XCTestCase
@end

@implementation IPRShadowModelTests

- (void)testShadowBridgeCopiesPathsAndPreservesValues {
    IPRLayer *layer = [IPRLayer new];
    XCTAssertEqual(layer.shadowOpacity, 0);
    XCTAssertEqual(layer.shadowRadius, 3);
    XCTAssertTrue(CGSizeEqualToSize(layer.shadowOffset, CGSizeMake(0, -3)));
    XCTAssertEqual(layer.contentsScale, 1);
    XCTAssertNotEqual(layer.shadowColor, nullptr);
    XCTAssertNil(layer.shadowPath);
    XCTAssertFalse(layer.invertsShadow);
    XCTAssertFalse(layer.shadowPathIsBounds);
    XCTAssertFalse(layer.punchoutShadow);
    IPRPath *path = [IPRPath new];
    [path moveToPoint:CGPointMake(1, 2)];
    [path addLineToPoint:CGPointMake(20, 30)];
    layer.shadowPath = path;
    auto core = [layer _cppLayer];
    const auto count = core->shadowPath()->points.size();
    [path addLineToPoint:CGPointMake(50, 60)];
    XCTAssertEqual(core->shadowPath()->points.size(), count);
    IPRPath *copy = layer.shadowPath;
    [copy addLineToPoint:CGPointMake(80, 90)];
    XCTAssertEqual(core->shadowPath()->points.size(), count);
    layer.shadowOpacity = 0.375f;
    layer.shadowOffset = CGSizeMake(2.5, -4.25);
    layer.shadowRadius = 7.125;
    layer.contentsScale = 1.5;
    layer.shadowPathIsBounds = YES;
    layer.invertsShadow = YES;
    layer.punchoutShadow = YES;
    XCTAssertEqual(core->shadowOpacity(), 0.375f);
    XCTAssertEqual(core->shadowOffset().x, 2.5);
    XCTAssertEqual(core->shadowOffset().y, -4.25);
    XCTAssertEqual(core->shadowRadius(), 7.125);
    XCTAssertEqual(core->contentsScale(), 1.5);
    XCTAssertTrue(core->shadowPathIsBounds());
    XCTAssertTrue(core->invertsShadow());
    XCTAssertTrue(core->punchoutShadow());
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceExtendedSRGB);
    const CGFloat components[] = {0.2, 0.3, 0.4, 0.5};
    CGColorRef color = CGColorCreate(space, components);
    layer.shadowColor = color;
    CGColorRelease(color);
    CGColorSpaceRelease(space);
    XCTAssertEqualWithAccuracy(core->shadowColor()->red, 0.2, 0.000001);
    XCTAssertEqualWithAccuracy(CGColorGetAlpha(layer.shadowColor), 0.5, 0.000001);
    layer.shadowColor = nullptr;
    layer.shadowPath = nil;
    XCTAssertFalse(core->shadowColor().has_value());
    XCTAssertFalse(core->shadowPath().has_value());
    XCTAssertEqual(layer.shadowColor, nullptr);
}

@end
