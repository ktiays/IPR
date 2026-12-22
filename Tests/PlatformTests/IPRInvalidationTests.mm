//
//  Created by ktiays on 2026/9/5.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "PlatformTests/IPRTestSupport.h"
#import "include/IPRSDFLayer.h"
#import "include/IPRGlassBackgroundFilter.h"
#import "include/IPRBackdropLayer.h"
#import "include/IPRLayerImageContent.h"

/// An output that mutates a layer from inside the draw callback.
@interface IPRMutatingOutput : IPRTestOutput
@property (nonatomic, strong) IPRLayer *layerToMutate;
@property (nonatomic, assign) BOOL didMutate;
@end
@implementation IPRMutatingOutput
- (void)renderInContext:(IPRRenderContext *)renderContext drawActions:(void (NS_NOESCAPE ^)(id<MTLTexture>))drawingActions {
    [super renderInContext:renderContext drawActions:drawingActions];
    if (!_didMutate) {
        _didMutate = YES;
        _layerToMutate.opacity = 0.25;   // raised during the output callback
    }
}
@end

@interface IPRInvalidationTests : XCTestCase
@end

@implementation IPRInvalidationTests

static NSUInteger IPRCountDifferingPixels(IPRTestOutput *output, NSData *before) {
    NSData *after = [output readback];
    if (before.length != after.length) {
        return NSUIntegerMax;
    }
    const uint8_t *a = static_cast<const uint8_t *>(before.bytes);
    const uint8_t *b = static_cast<const uint8_t *>(after.bytes);
    NSUInteger count = 0;
    for (NSUInteger i = 0; i < before.length; i += 4) {
        if (memcmp(a + i, b + i, 4) != 0) {
            count += 1;
        }
    }
    return count;
}

// A setter change must produce a new frame through renderIfNeeded with no manual request.
- (void)testSetterChangesRedrawWithoutManualRequest {
    IPR_REQUIRE_METAL();

    IPRLayer *root = [[IPRLayer alloc] init];
    root.frame = CGRectMake(0, 0, 64, 64);
    IPRLayer *L = [[IPRLayer alloc] init];
    L.frame = CGRectMake(0, 0, 32, 32);
    L.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(32, 32) color:IPRWhite];
    [root addSublayer:L];

    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    IPRTestOutput *output = [harness render];
    NSUInteger frames = output.frameCount;

    [harness.renderer renderIfNeeded];
    XCTAssertEqual(output.frameCount, frames, @"no request, no frame");

    L.opacity = 0.5;
    [harness.renderer renderIfNeeded];
    XCTAssertEqual(output.frameCount, frames + 1);
    IPRAssertPixel(output, 16, 16, simd_make_float4(0.5f, 0.5f, 0.5f, 0.5f), 1.5f / 255.0f);

    L.position = CGPointMake(48, 48);
    [harness.renderer renderIfNeeded];
    XCTAssertEqual(output.frameCount, frames + 2);
    IPRAssertPixel(output, 16, 16, IPRClear, 0.01f);

    harness.renderer.renderScale = 2;
    [harness.renderer renderIfNeeded];
    XCTAssertEqual(output.frameCount, frames + 3);
    XCTAssertEqual(output.texture.width, 128u);
}

- (void)testFilterAndContentNotificationsRedraw {
    IPR_REQUIRE_METAL();

    IPRLayer *root = [[IPRLayer alloc] init];
    root.frame = CGRectMake(0, 0, 128, 128);

    IPRLayer *content = [[IPRLayer alloc] init];
    content.frame = CGRectMake(0, 0, 128, 128);
    // A ramp reveals radial displacement even when it stays within the same quadrant.
    CGImageRef ramp = IPRCreateTestImage(256, 256, IPRTestImageGradient);
    content.content = [[IPRLayerImageContent alloc] initWithCGImage:ramp];
    CGImageRelease(ramp);
    [root addSublayer:content];
    IPRBackdropLayer *panel = [[IPRBackdropLayer alloc] init];
    panel.frame = CGRectMake(0, 0, 128, 128);
    [root addSublayer:panel];
    IPRSDFLayer *shape = [[IPRSDFLayer alloc] init];
    shape.frame = CGRectMake(0, 0, 128, 128);
    shape.effect = [IPRSDFOutputEffect new];
    IPRSDFElementLayer *element = IPRMakeSDFCircle(CGPointMake(64, 64), 40);
    [shape addSublayer:element];
    [panel addSublayer:shape];
    IPRGlassBackgroundFilter *glassFilter = [[IPRGlassBackgroundFilter alloc] init];
    glassFilter.shape = shape;
    panel.filters = @[ glassFilter ];

    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    IPRTestOutput *output = [harness render];
    NSUInteger frames = output.frameCount;
    NSData *before = [[output readback] copy];

    // Glass parameter (filter notification): any value other than the default.
    {
        auto configuration = glassFilter.innerRefraction;
        configuration.amount = 30;
        glassFilter.innerRefraction = configuration;
    }
    [harness.renderer renderIfNeeded];
    XCTAssertEqual(output.frameCount, frames + 1);
    XCTAssertGreaterThan(IPRCountDifferingPixels(output, before), 0u);

    // SDF layer smoothness.
    before = [[output readback] copy];
    shape.smoothness = 1;
    [harness.renderer renderIfNeeded];
    XCTAssertEqual(output.frameCount, frames + 2);

    // Element shape: the same circle with radius 20.
    before = [[output readback] copy];
    element.cornerRadius = 20;
    element.frame = CGRectMake(44, 44, 40, 40);
    [harness.renderer renderIfNeeded];
    XCTAssertEqual(output.frameCount, frames + 3);
    XCTAssertGreaterThan(IPRCountDifferingPixels(output, before), 0u);

    before = [[output readback] copy];
    {
        auto configuration = glassFilter.innerRefraction;
        configuration.height = 8;
        glassFilter.innerRefraction = configuration;
    }
    [harness.renderer renderIfNeeded];
    XCTAssertEqual(output.frameCount, frames + 4);
    XCTAssertGreaterThan(IPRCountDifferingPixels(output, before), 0u);
    {
        auto configuration = glassFilter.innerRefraction;
        configuration.height = 8;
        glassFilter.innerRefraction = configuration;
    }
    [harness.renderer renderIfNeeded];
    XCTAssertEqual(output.frameCount, frames + 4);
    element.gradientOvalization = 0.5;
    [harness.renderer renderIfNeeded];
    XCTAssertEqual(output.frameCount, frames + 5);
    {
        auto configuration = glassFilter.blur;
        configuration.radius = 6;
        glassFilter.blur = configuration;
    }
    [harness.renderer renderIfNeeded];
    XCTAssertEqual(output.frameCount, frames + 6);
    {
        auto configuration = glassFilter.blur;
        configuration.widths = (IPRBlurWidths){1, 1, 1, 1};
        glassFilter.blur = configuration;
    }
    [harness.renderer renderIfNeeded];
    XCTAssertEqual(output.frameCount, frames + 7);
    {
        auto configuration = glassFilter.blur;
        configuration.distances = (IPRBlurDistances){-30, -20, -10, 0};
        glassFilter.blur = configuration;
    }
    [harness.renderer renderIfNeeded];
    XCTAssertEqual(output.frameCount, frames + 8);
    {
        auto configuration = glassFilter.blur;
        configuration.distances = (IPRBlurDistances){-30, -20, -10, 0};
        glassFilter.blur = configuration;
    }
    [harness.renderer renderIfNeeded];
    XCTAssertEqual(output.frameCount, frames + 8);
    {
        auto configuration = glassFilter.face;
        configuration.colorTransfer.black = 0.3;
        glassFilter.face = configuration;
    }
    [harness.renderer renderIfNeeded];
    XCTAssertEqual(output.frameCount, frames + 9);
    {
        auto configuration = glassFilter.outerRefraction;
        configuration.opacity = 0.4;
        glassFilter.outerRefraction = configuration;
    }
    [harness.renderer renderIfNeeded];
    XCTAssertEqual(output.frameCount, frames + 10);
    {
        auto configuration = glassFilter.bleed;
        configuration.opacity = 0.4;
        glassFilter.bleed = configuration;
    }
    [harness.renderer renderIfNeeded];
    XCTAssertEqual(output.frameCount, frames + 11);
    {
        auto configuration = glassFilter.bleed;
        configuration.blurRadius = 5;
        glassFilter.bleed = configuration;
    }
    [harness.renderer renderIfNeeded];
    XCTAssertEqual(output.frameCount, frames + 12);
    {
        auto configuration = glassFilter.bleed;
        configuration.blurRadius = 5;
        glassFilter.bleed = configuration;
    }
    [harness.renderer renderIfNeeded];
    XCTAssertEqual(output.frameCount, frames + 12);
}

- (void)testContentSetBeforeAttachRendersOnFirstFrame {
    IPR_REQUIRE_METAL();

    IPRLayer *child = [[IPRLayer alloc] init];
    child.frame = CGRectMake(0, 0, 16, 16);
    child.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(16, 16) color:IPRRed];

    IPRLayer *root = [[IPRLayer alloc] init];
    root.frame = CGRectMake(0, 0, 32, 32);
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    [harness render];
    [root addSublayer:child];   // attached after the renderer exists, content set before
    [harness.renderer renderIfNeeded];
    IPRAssertPixel(harness.output, 8, 8, IPRRed, 0.02f);
}

- (void)testDetachMutateReattach {
    IPR_REQUIRE_METAL();

    IPRLayer *root = [[IPRLayer alloc] init];
    root.frame = CGRectMake(0, 0, 64, 64);
    IPRSDFLayer *sdf = [[IPRSDFLayer alloc] init];
    sdf.frame = CGRectMake(0, 0, 64, 64);
    sdf.effect = [IPRSDFOutputEffect new];
    IPRSDFElementLayer *element = IPRMakeSDFCircle(CGPointMake(16, 32), 10);
    [sdf addSublayer:element];
    IPRIdentityFilter *capture = [[IPRIdentityFilter alloc] init];
    // The filter input is borrowed; copy it while valid for readback after the frame.
    capture.snapshotsInput = YES;
    sdf.filters = @[ capture ];
    [root addSublayer:sdf];

    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    [harness render];
    IPRTextureReadback *fieldPixels = [[IPRTextureReadback alloc] initWithTexture:capture.inputSnapshot
                                                                           device:harness.device];
    XCTAssertLessThan([fieldPixels distanceAtX:16 y:32], 0.0);

    [element removeFromSuperlayer];
    element.frame = CGRectMake(38, 22, 20, 20); // the same circle around (48, 32)
    [sdf addSublayer:element];
    [harness.renderer renderIfNeeded];
    fieldPixels = [[IPRTextureReadback alloc] initWithTexture:capture.inputSnapshot device:harness.device];
    XCTAssertGreaterThan([fieldPixels distanceAtX:16 y:32], 0.0);
    XCTAssertLessThan([fieldPixels distanceAtX:48 y:32], 0.0);
}

- (void)testRemovingAllContentClearsTheFrame {
    IPR_REQUIRE_METAL();

    IPRLayer *root = [[IPRLayer alloc] init];
    root.frame = CGRectMake(0, 0, 32, 32);
    IPRLayer *L = [[IPRLayer alloc] init];
    L.frame = CGRectMake(0, 0, 32, 32);
    L.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(32, 32) color:IPRRed];
    [root addSublayer:L];

    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    IPRAssertPixel([harness render], 16, 16, IPRRed, 0.02f);
    [L removeFromSuperlayer];
    [harness.renderer renderIfNeeded];
    IPRAssertPixel(harness.output, 16, 16, IPRClear, 0.02f);
}

// The atlas is allocated outside the frame pool, so an offscreen texture of the same size can
// never be handed the live atlas.
- (void)testAtlasSurvivesOffscreenBucketCollision {
    IPR_REQUIRE_METAL();

    IPRLayer *root = [[IPRLayer alloc] init];
    root.frame = CGRectMake(0, 0, 256, 256);
    IPRLayer *A = [[IPRLayer alloc] init];
    A.frame = CGRectMake(0, 0, 256, 256);
    A.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(256, 256) color:IPRRed];
    [root addSublayer:A];
    IPRLayer *B = [[IPRLayer alloc] init];
    B.frame = CGRectMake(0, 0, 256, 256);
    B.filters = @[ [[IPRIdentityFilter alloc] init] ];
    [root addSublayer:B];
    IPRLayer *C = [[IPRLayer alloc] init];
    C.frame = CGRectMake(0, 0, 8, 8);
    C.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(8, 8) color:IPRBlue];
    [B addSublayer:C];

    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    [harness render];
    [root setNeedsRedraw];
    [harness.renderer renderIfNeeded];
    [root setNeedsRedraw];
    IPRTestOutput *output = [harness render];
    IPRAssertPixel(output, 128, 128, IPRRed, 0.02f);
    IPRAssertPixel(output, 4, 4, IPRBlue, 0.02f);
}

- (void)testSharedFilterAcrossLayers {
    IPR_REQUIRE_METAL();

    IPRLayer *root = [[IPRLayer alloc] init];
    root.frame = CGRectMake(0, 0, 64, 64);
    IPRIdentityFilter *shared = [[IPRIdentityFilter alloc] init];
    IPRLayer *A = [[IPRLayer alloc] init];
    A.frame = CGRectMake(0, 0, 32, 32);
    A.filters = @[ shared ];
    [root addSublayer:A];
    IPRLayer *B = [[IPRLayer alloc] init];
    B.frame = CGRectMake(32, 32, 32, 32);
    B.filters = @[ shared ];
    [root addSublayer:B];

    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    IPRTestOutput *output = [harness render];
    NSUInteger frames = output.frameCount;

    [[NSNotificationCenter defaultCenter] postNotificationName:IPRFilterDidChangeNotification object:shared];
    [harness.renderer renderIfNeeded];
    XCTAssertEqual(output.frameCount, frames + 1, @"both layers observe; a frame is produced");

    A.filters = @[];   // A stops observing; B still does
    [harness.renderer renderIfNeeded];
    frames = output.frameCount;
    [[NSNotificationCenter defaultCenter] postNotificationName:IPRFilterDidChangeNotification object:shared];
    [harness.renderer renderIfNeeded];
    XCTAssertEqual(output.frameCount, frames + 1);
}

- (void)testRequestDuringOutputCallbackIsKept {
    IPR_REQUIRE_METAL();

    IPRLayer *root = [[IPRLayer alloc] init];
    root.frame = CGRectMake(0, 0, 32, 32);
    IPRLayer *L = [[IPRLayer alloc] init];
    L.frame = CGRectMake(0, 0, 32, 32);
    L.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(32, 32) color:IPRWhite];
    [root addSublayer:L];

    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    IPRMutatingOutput *output = [[IPRMutatingOutput alloc] init];
    output.layerToMutate = L;
    harness.renderer.output = output;
    [harness.renderer renderIfNeeded];
    XCTAssertEqual(output.frameCount, 1u);
    IPRAssertPixel(output, 16, 16, IPRWhite, 0.02f);
    // The request raised inside the callback survives the frame.
    [harness.renderer renderIfNeeded];
    XCTAssertEqual(output.frameCount, 2u);
    IPRAssertPixel(output, 16, 16, simd_make_float4(0.25f, 0.25f, 0.25f, 0.25f), 1.5f / 255.0f);
}

static void IPRSpinMainRunLoop(NSTimeInterval seconds) {
    [[NSRunLoop mainRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:seconds]];
}

// Setters within one run-loop turn become one frame at the end of the turn, with no flush.
- (void)testSettersCoalesceIntoOneFramePerRunLoopTurn {
    IPR_REQUIRE_METAL();

    IPRLayer *root = [[IPRLayer alloc] init];
    root.frame = CGRectMake(0, 0, 64, 64);
    IPRLayer *L = [[IPRLayer alloc] init];
    L.frame = CGRectMake(0, 0, 32, 32);
    L.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(32, 32) color:IPRWhite];
    [root addSublayer:L];

    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    IPRMutatingOutput *output = [[IPRMutatingOutput alloc] init];   // mutates L from the first frame
    output.layerToMutate = L;
    harness.renderer.output = output;

    L.position = CGPointMake(48, 48);
    harness.renderer.renderScale = 2;
    XCTAssertEqual(output.frameCount, 0u, @"setters do not render synchronously");

    IPRSpinMainRunLoop(0.05);
    XCTAssertEqual(output.frameCount, 2u, @"one frame for the turn, one for the request raised inside it");
    XCTAssertEqual(output.texture.width, 128u);
    IPRAssertPixel(output, 96, 96, simd_make_float4(0.25f, 0.25f, 0.25f, 0.25f), 1.5f / 255.0f);
    IPRAssertPixel(output, 16, 16, IPRClear, 0.01f);

    IPRSpinMainRunLoop(0.02);
    XCTAssertEqual(output.frameCount, 2u, @"no change, no frame");
}

- (void)testRunLoopObserverDoesNotRetainRenderer {
    IPR_REQUIRE_METAL();

    __weak IPRLayerRenderer *weakRenderer = nil;
    @autoreleasepool {
        IPRLayerRenderer *renderer = [[IPRLayerRenderer alloc] initWithDevice:MTLCreateSystemDefaultDevice()];
        weakRenderer = renderer;
        IPRSpinMainRunLoop(0.01);
    }
    XCTAssertNil(weakRenderer);
    IPRSpinMainRunLoop(0.01);
}

- (void)testFailedContentRetriesOnlyOnRequestedFrame {
    IPR_REQUIRE_METAL();

    IPRLayer *root = [[IPRLayer alloc] init];
    root.frame = CGRectMake(0, 0, 16, 16);
    IPRSolidColorContent *content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(16, 16) color:IPRRed];
    content.failRendering = YES;
    root.content = content;
    IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
    IPRTestOutput *output = [harness render];
    IPRAssertPixel(output, 8, 8, IPRClear, 0.02f);
    NSUInteger frames = output.frameCount;

    content.failRendering = NO;
    [harness.renderer renderIfNeeded];
    XCTAssertEqual(output.frameCount, frames, @"a failure must not spin the renderer");

    [root setNeedsRedraw];
    [harness.renderer renderIfNeeded];
    XCTAssertEqual(output.frameCount, frames + 1);
    IPRAssertPixel(output, 8, 8, IPRRed, 0.02f);   // retried on the next requested frame
}

- (void)testRemovedLayerReleasesWhileRendererLives {
    IPR_REQUIRE_METAL();
    __weak IPRLayer *weakLayer = nil;
    __weak IPRLayer *weakRoot = nil;
    __weak id<IPRLayerContent> weakContent = nil;
    __weak IPRIdentityFilter *weakFilter = nil;
    @autoreleasepool {
        IPRLayer *root = [IPRLayer new]; root.frame = CGRectMake(0, 0, 16, 16);
        weakRoot = root;
        IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:root renderScale:1];
        @autoreleasepool {
            IPRLayer *layer = [IPRLayer new]; layer.frame = root.frame;
            IPRIdentityFilter *filter = [IPRIdentityFilter new]; layer.filters = @[ filter ];
            layer.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(16, 16) color:IPRRed];
            weakLayer = layer; weakContent = layer.content; weakFilter = filter;
            [root addSublayer:layer]; [harness render];
            [layer removeFromSuperlayer];
            // Let the next frame update atlas ownership and drop previous-frame references.
            [harness.renderer renderIfNeeded];
        }
        XCTAssertNil(weakLayer);
        XCTAssertNil(weakContent);
        XCTAssertNil(weakFilter);
        // Renderer and root remain connected while removed children must already be released.
        XCTAssertTrue(harness.renderer.layer == root);
        IPRAssertPixel(harness.output, 8, 8, IPRClear, 0.02f);
        // Also retain the original root-detachment check after verifying child ownership.
        harness.renderer.layer = nil;
    }
    XCTAssertNil(weakRoot);
}

@end
