//
//  Created by ktiays on 2026/9/27.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "PlatformTests/IPRTestSupport.h"

static IPRLayer *comparisonScene(simd_float4 inner, CGFloat cornerRadius) {
    IPRLayer *root = [IPRLayer new];
    root.frame = CGRectMake(0, 0, 48, 32);
    root.content = [[IPRSolidColorContent alloc] initWithPixelSize:root.frame.size color:IPRWhite];
    IPRLayer *card = [IPRLayer new];
    card.frame = CGRectMake(6, 4, 30, 22);
    card.cornerRadius = cornerRadius;
    card.clipToBounds = YES;
    card.content = [[IPRSolidColorContent alloc] initWithPixelSize:card.frame.size color:inner];
    [root addSublayer:card];
    return root;
}

@interface IPRImageComparisonTests : XCTestCase
@end

@implementation IPRImageComparisonTests

- (void)testReadbacksCompareInTheirOwnFormat {
    IPR_REQUIRE_METAL();
    for (NSNumber *format in @[ @(MTLPixelFormatBGRA8Unorm), @(MTLPixelFormatRGBA16Float) ]) {
        IPRTestHarness *first = [IPRTestHarness harnessWithLayer:comparisonScene(IPRBlue, 6) renderScale:2];
        IPRTestHarness *second = [IPRTestHarness harnessWithLayer:comparisonScene(IPRBlue, 6) renderScale:2];
        first.output.pixelFormat = (MTLPixelFormat)format.unsignedIntegerValue;
        second.output.pixelFormat = (MTLPixelFormat)format.unsignedIntegerValue;
        IPRTextureReadback *a = [[IPRTextureReadback alloc] initWithTexture:[first render].texture device:first.device];
        IPRTextureReadback *b = [[IPRTextureReadback alloc] initWithTexture:[second render].texture device:second.device];
        XCTAssertTrue(ipr::testing::compareRaw(a.imageView, b.imageView).equal(), @"format %@", format);
    }
}

- (void)testAOneLevelChangeFailsRawEqualityAndPassesTheDisplayGate {
    IPR_REQUIRE_METAL();
    IPRTestHarness *exact = [IPRTestHarness harnessWithLayer:comparisonScene(IPRBlue, 6) renderScale:2];
    IPRTestHarness *changed =
        [IPRTestHarness harnessWithLayer:comparisonScene(simd_make_float4(0, 0, 254.0f / 255, 1), 6) renderScale:2];
    IPRTextureReadback *a = [[IPRTextureReadback alloc] initWithTexture:[exact render].texture device:exact.device];
    IPRTextureReadback *b = [[IPRTextureReadback alloc] initWithTexture:[changed render].texture device:changed.device];
    const auto raw = ipr::testing::compareRaw(b.imageView, a.imageView);
    XCTAssertFalse(raw.equal());
    XCTAssertGreaterThan(raw.differingPixels, 0u);
    const auto display = ipr::testing::compareDisplaySpace(b.imageView, a.imageView);
    XCTAssertLessThanOrEqual(display.worst().maxLevels, 1);
    XCTAssertTrue(display.withinGate());
    // A different corner radius moves antialiased edge pixels by many levels.
    IPRTestHarness *square = [IPRTestHarness harnessWithLayer:comparisonScene(IPRBlue, 0) renderScale:2];
    IPRTextureReadback *c = [[IPRTextureReadback alloc] initWithTexture:[square render].texture device:square.device];
    XCTAssertFalse(ipr::testing::compareDisplaySpace(c.imageView, a.imageView).withinGate());
}

@end
