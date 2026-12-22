//
//  Created by ktiays on 2026/9/6.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "PlatformTests/IPRTestSupport.h"
#import "Bridge/IPRValueBridge.h"
#import "include/IPRSDFLayer.h"
#import "include/IPRGlassBackgroundFilter.h"
#import "include/IPRLayerImageContent.h"
#include <cmath>
#include "Metal/Geometry.h"
#include "Rendering/LayerGeometry.h"
#include "Scene/BlurFilter.h"
#include "Scene/BackdropLayer.h"
#include <random>
#include <vector>

// Independent scalar reference, deliberately not using the renderer's geometry helpers.
static CGPoint referencePoint(IPRLayer *layer, CGPoint point) {
    CGRect b = layer.bounds;
    double x = point.x - b.origin.x - b.size.width * layer.anchorPoint.x;
    double y = point.y - b.origin.y - b.size.height * layer.anchorPoint.y;
    CATransform3D t = layer.transform;
    double w = x * t.m14 + y * t.m24 + t.m44;
    return CGPointMake((x * t.m11 + y * t.m21 + t.m41) / w + layer.position.x,
                       (x * t.m12 + y * t.m22 + t.m42) / w + layer.position.y);
}

static CGPoint referenceInverse(IPRLayer *layer, CGPoint point, double *w) {
    CATransform3D t = layer.transform;
    double px = point.x - layer.position.x, py = point.y - layer.position.y;
    double a = t.m11 - px * t.m14, b = t.m21 - px * t.m24;
    double c = t.m12 - py * t.m14, d = t.m22 - py * t.m24;
    double u = px * t.m44 - t.m41, v = py * t.m44 - t.m42;
    double det = a * d - b * c;
    double x = (u * d - b * v) / det, y = (a * v - u * c) / det;
    *w = x * t.m14 + y * t.m24 + t.m44;
    return CGPointMake(x + layer.bounds.origin.x + layer.bounds.size.width * layer.anchorPoint.x,
                       y + layer.bounds.origin.y + layer.bounds.size.height * layer.anchorPoint.y);
}

@interface IPRTransformCountingColor : IPRSolidColorContent
@property NSUInteger writes;
@end
@implementation IPRTransformCountingColor
- (BOOL)renderContentToTexture:(id<MTLTexture>)texture atlasRect:(CGRect)rect inContext:(IPRRenderContext *)context {
    _writes++;
    return [super renderContentToTexture:texture atlasRect:rect inContext:context];
}
@end

@interface IPRTransformTests : XCTestCase
@end
@implementation IPRTransformTests

- (void)testGeometryAndAtomicSetters {
    IPRLayer *layer = [IPRLayer new];
    XCTAssertTrue(CATransform3DIsIdentity(layer.transform));
    XCTAssertTrue(CGPointEqualToPoint(layer.anchorPoint, CGPointMake(.5, .5)));
    layer.anchorPoint = CGPointMake(-.25, 1.5);
    layer.frame = CGRectMake(20, 30, 40, 20);
    XCTAssertTrue(CGPointEqualToPoint(layer.position, CGPointMake(10, 60)));
    XCTAssertTrue(CGRectEqualToRect(layer.frame, CGRectMake(20, 30, 40, 20)));
    layer.bounds = CGRectMake(7, -8, 40, 20);
    layer.transform = CATransform3DMakeRotation(.6, 0, 0, 1);
    CGRect expected = CGRectNull;
    for (double x : {7., 47.}) for (double y : {-8., 12.}) {
        CGPoint p = referencePoint(layer, CGPointMake(x, y));
        expected = CGRectIsNull(expected) ? CGRectMake(p.x, p.y, 0, 0) : CGRectUnion(expected, CGRectMake(p.x, p.y, 0, 0));
    }
    XCTAssertEqualWithAccuracy(layer.frame.origin.x, expected.origin.x, 1e-10);
    XCTAssertEqualWithAccuracy(layer.frame.size.height, expected.size.height, 1e-10);
    CGRect oldBounds = layer.bounds; CGPoint oldPosition = layer.position;
    XCTAssertThrowsSpecificNamed(layer.frame = CGRectZero, NSException, NSInvalidArgumentException);
    XCTAssertTrue(CGRectEqualToRect(layer.bounds, oldBounds));
    XCTAssertTrue(CGPointEqualToPoint(layer.position, oldPosition));
    CATransform3D invalid = layer.transform; invalid.m34 = NAN;
    XCTAssertThrowsSpecificNamed(layer.transform = invalid, NSException, NSInvalidArgumentException);
    XCTAssertTrue(std::isfinite(layer.transform.m34));
    XCTAssertThrowsSpecificNamed(layer.anchorPoint = CGPointMake(INFINITY, 0), NSException, NSInvalidArgumentException);
}

- (void)testFrameAtProjectionSingularities {
    IPRLayer *layer = [IPRLayer new]; layer.frame = CGRectMake(0, 0, 40, 40);
    CATransform3D t = CATransform3DIdentity; t.m14 = .1;
    layer.transform = t; XCTAssertTrue(CGRectIsInfinite(layer.frame));
    t.m44 = -10; layer.transform = t; XCTAssertTrue(CGRectIsNull(layer.frame));
    layer.transform = CATransform3DMakeScale(0, 1, 1); XCTAssertTrue(CGRectIsNull(layer.frame));
    // A singular 4x4 with a non-degenerate plane is still drawable.
    layer.transform = CATransform3DMakeScale(1, 1, 0); XCTAssertFalse(CGRectIsNull(layer.frame));
}

- (void)testColorProjectionAgainstIndependentReference {
    IPR_REQUIRE_METAL();
    CATransform3D perspective = CATransform3DIdentity; perspective.m34 = -1.0 / 100;
    CATransform3D shear = CATransform3DIdentity; shear.m21 = .35;
    std::vector<CATransform3D> transforms = {
        CATransform3DMakeTranslation(5.25, -2.5, 0), CATransform3DMakeRotation(.7, 0, 0, 1),
        CATransform3DMakeScale(.7, 1.4, 1), CATransform3DMakeScale(-1, 1, 1), shear,
        CATransform3DRotate(perspective, .75, 1, 0, 0), CATransform3DRotate(perspective, -.8, 0, 1, 0)
    };
    for (double scale : {1., 2., 3.}) for (auto t : transforms) {
        IPRLayer *root = [IPRLayer new]; root.frame = CGRectMake(0, 0, 100, 100);
        IPRLayer *layer = [IPRLayer new]; layer.bounds = CGRectMake(7, -3, 40, 30);
        layer.position = CGPointMake(50, 50); layer.anchorPoint = CGPointMake(.3, .7);
        layer.content = [[IPRQuadrantContent alloc] initWithPixelSize:CGSizeMake(40, 30)
            topLeft:IPRRed topRight:IPRGreen bottomLeft:IPRBlue bottomRight:IPRWhite];
        layer.transform = t; [root addSublayer:layer];
        IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:scale] render];
        for (NSUInteger y = 2; y < 98 * scale; y += 3) for (NSUInteger x = 2; x < 98 * scale; x += 3) {
            double w;
            CGPoint p = referenceInverse(layer, CGPointMake((x + .5) / scale, (y + .5) / scale), &w);
            double u = p.x - 7, v = p.y + 3;
            // Bilinear reconstruction is checked away from discontinuities and silhouette edges.
            if (std::min({fabs(u), fabs(u - 20), fabs(u - 40), fabs(v), fabs(v - 15), fabs(v - 30)}) < 2) continue;
            simd_float4 color = IPRClear;
            if (w > 0 && u >= 0 && u < 40 && v >= 0 && v < 30) {
                color = v < 15 ? (u < 20 ? IPRRed : IPRGreen) : (u < 20 ? IPRBlue : IPRWhite);
            }
            IPRAssertPixel(out, x, y, color, .02);
        }
    }
}

- (void)testRotatedClipOverflowAndOpacity {
    IPR_REQUIRE_METAL();
    for (BOOL filter : {NO, YES}) {
        IPRLayer *root = [IPRLayer new]; root.frame = CGRectMake(0, 0, 100, 100);
        IPRLayer *parent = [IPRLayer new]; parent.frame = CGRectMake(30, 30, 40, 40);
        parent.clipToBounds = YES; parent.opacity = .5;
        if (filter) parent.filters = @[ [IPRIdentityFilter new] ];
        IPRLayer *child = [IPRLayer new]; child.frame = CGRectMake(-20, -20, 80, 80);
        child.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(80, 80) color:IPRRed];
        [parent addSublayer:child]; [root addSublayer:parent];
        parent.transform = CATransform3DMakeRotation(M_PI_4, 0, 0, 1);
        IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:2] render];
        IPRAssertPixel(out, 100, 100, simd_make_float4(.5, 0, 0, .5), .02);
        IPRAssertPixel(out, 50, 50, IPRClear, .02); // Inside AABB, outside rotated clip.
        IPRAssertPixel(out, 100, 50, simd_make_float4(.5, 0, 0, .5), .02);
    }
}

- (void)testFlatteningOrderAndRootCanvas {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new]; root.bounds = CGRectMake(10, 20, 80, 60);
    root.position = CGPointMake(500, -500);
    root.transform = CATransform3DMakeTranslation(5, 3, 0);
    IPRLayer *parent = [IPRLayer new]; parent.frame = CGRectMake(20, 30, 40, 20);
    parent.transform = CATransform3DMakeRotation(M_PI, 0, 0, 1);
    for (auto color : {IPRRed, IPRBlue}) {
        IPRLayer *child = [IPRLayer new]; child.frame = CGRectMake(0, 0, 10, 10);
        child.transform = CATransform3DMakeTranslation(4, 0, 0);
        child.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(10, 10) color:color];
        [parent addSublayer:child];
    }
    [root addSublayer:parent];
    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    XCTAssertEqual(out.texture.width, 80u); XCTAssertEqual(out.texture.height, 60u);
    IPRAssertPixel(out, 46, 28, IPRBlue, .02);
    IPRAssertPixel(out, 10, 10, IPRClear, .02);
}

- (void)testNearPlaneAndDegenerateProjectionRecover {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new]; root.frame = CGRectMake(0, 0, 80, 80);
    IPRLayer *layer = [IPRLayer new]; layer.frame = CGRectMake(20, 20, 40, 40);
    layer.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(40, 40) color:IPRGreen];
    [root addSublayer:layer];
    CATransform3D t = CATransform3DIdentity; t.m14 = .1; layer.transform = t;
    IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root renderScale:1];
    IPRTestOutput *out = [h render]; IPRAssertPixel(out, 40, 40, IPRGreen, .02);
    layer.transform = CATransform3DMakeScale(0, 0, 1); [h.renderer renderIfNeeded];
    IPRAssertPixel(out, 40, 40, IPRClear, .02);
    layer.transform = CATransform3DIdentity; [h.renderer renderIfNeeded];
    IPRAssertPixel(out, 40, 40, IPRGreen, .02);
}

- (void)testTransformInvalidationAndMinification {
    IPR_REQUIRE_METAL();
    CGImageRef image = IPRCreateTestImage(128, 128, IPRTestImageChecker);
    IPRLayerImageContent *content = [[IPRLayerImageContent alloc] initWithCGImage:image]; CGImageRelease(image);
    IPRLayer *root = [IPRLayer new]; root.frame = CGRectMake(0, 0, 100, 100);
    IPRLayer *layer = [IPRLayer new]; layer.frame = CGRectMake(-14, -14, 128, 128); layer.content = content;
    layer.transform = CATransform3DMakeScale(.25, .25, 1); [root addSublayer:layer];
    IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root renderScale:1]; IPRTestOutput *out = [h render];
    IPRAssertPixel(out, 50, 50, simd_make_float4(.5, .5, .5, 1), .02);
    NSUInteger count = out.frameCount;
    layer.anchorPoint = CGPointMake(.25, .25); [h.renderer renderIfNeeded]; XCTAssertEqual(out.frameCount, count + 1);
    layer.transform = CATransform3DMakeTranslation(1, 0, 0); [h.renderer renderIfNeeded]; XCTAssertEqual(out.frameCount, count + 2);
    layer.transform = layer.transform; [h.renderer renderIfNeeded]; XCTAssertEqual(out.frameCount, count + 2);
}

- (void)testParentAndChildRotationsFlattenInsteadOfCancelling {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new]; root.frame = CGRectMake(0, 0, 100, 100);
    IPRLayer *parent = [IPRLayer new]; parent.frame = CGRectMake(30, 30, 40, 40);
    parent.transform = CATransform3DMakeRotation(.8, 1, 0, 0);
    IPRLayer *child = [IPRLayer new]; child.frame = CGRectMake(10, 10, 20, 20);
    child.transform = CATransform3DMakeRotation(-.8, 1, 0, 0);
    child.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(20, 20) color:IPRRed];
    [parent addSublayer:child]; [root addSublayer:parent];
    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:2] render];
    IPRAssertPixel(out, 100, 100, IPRRed, .02);
    IPRAssertPixel(out, 100, 114, IPRClear, .02);
}

- (void)testProjectionPreservesExistingOpacityRules {
    IPR_REQUIRE_METAL();
    for (BOOL filtered : {NO, YES}) {
        IPRLayer *root = [IPRLayer new]; root.frame = CGRectMake(0, 0, 60, 60);
        IPRLayer *parent = [IPRLayer new]; parent.frame = CGRectMake(10, 10, 40, 40); parent.opacity = .5;
        if (filtered) parent.filters = @[ [IPRIdentityFilter new] ];
        for (auto color : {IPRRed, IPRBlue}) {
            IPRLayer *child = [IPRLayer new]; child.frame = CGRectMake(0, 0, 40, 40);
            child.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(40, 40) color:color];
            [parent addSublayer:child];
        }
        [root addSublayer:parent];
        IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root renderScale:1]; IPRTestOutput *out = [h render];
        simd_float4 baseline = [out pixelAtX:30 y:30];
        parent.transform = CATransform3DMakeTranslation(.1, .1, 0); [h.renderer renderIfNeeded];
        IPRAssertPixel(out, 30, 30, baseline, .01);
    }
}

- (void)testTransformDoesNotRegenerateContentAndDetachmentRecovers {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new]; root.frame = CGRectMake(0, 0, 80, 80);
    IPRLayer *layer = [IPRLayer new]; layer.frame = CGRectMake(20, 20, 32, 32);
    IPRTransformCountingColor *content = [[IPRTransformCountingColor alloc] initWithPixelSize:CGSizeMake(32, 32) color:IPRGreen];
    layer.content = content; [root addSublayer:layer];
    IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root renderScale:1]; [h render];
    XCTAssertEqual(content.writes, 1u);
    layer.transform = CATransform3DMakeRotation(.4, 0, 0, 1); [h.renderer renderIfNeeded];
    layer.anchorPoint = CGPointZero; [h.renderer renderIfNeeded];
    XCTAssertEqual(content.writes, 1u);
    [layer removeFromSuperlayer]; [h.renderer renderIfNeeded];
    layer.transform = CATransform3DMakeTranslation(1, 0, 0); [root addSublayer:layer]; [h.renderer renderIfNeeded];
    XCTAssertEqual(content.writes, 2u); // Existing attach contract regenerates once.
}

- (void)testGlassColorOutputSupportsPerspectiveAndInvalidFieldFails {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new]; root.frame = CGRectMake(0, 0, 100, 100);
    IPRLayer *glass = [IPRLayer new]; glass.frame = CGRectMake(30, 30, 40, 40);
    IPRGlassBackgroundFilter *filter = [IPRGlassBackgroundFilter new];
    {
        auto configuration = filter.innerRefraction;
        configuration.amount = 0;
        filter.innerRefraction = configuration;
    }
    IPRIdentityFilter *capture = [IPRIdentityFilter new]; glass.filters = @[filter, capture];
    IPRSDFLayer *shape = [IPRSDFLayer new]; shape.frame = CGRectMake(0, 0, 40, 40); filter.shape = shape;
    shape.effect = [IPRSDFOutputEffect new];
    // An element placed through a projective transform leaves the field undrawn.
    IPRSDFElementLayer *field = IPRMakeSDFCircle(CGPointMake(20, 20), 12);
    [shape addSublayer:field];
    IPRLayer *color = [IPRLayer new]; color.frame = shape.frame;
    color.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(40, 40) color:IPRBlue];
    [glass addSublayer:color]; [glass addSublayer:shape]; [root addSublayer:glass];
    CATransform3D t = CATransform3DIdentity; t.m34 = -1.0 / 80;
    t = CATransform3DRotate(t, .8, 0, 1, 0); glass.transform = t;
    IPRTestHarness *h = [IPRTestHarness harnessWithLayer:root renderScale:2]; IPRTestOutput *out = [h render];
    XCTAssertEqual(capture.capturedEncoding.kind, IPRRenderContentKindColor);
    IPRAssertPixel(out, 100, 100, IPRBlue, .02);
    field.transform = t; [h.renderer renderIfNeeded];
    IPRAssertPixel(out, 100, 100, IPRClear, .02);
    field.transform = CATransform3DIdentity; [h.renderer renderIfNeeded];
    IPRAssertPixel(out, 100, 100, IPRBlue, .02);
}

// A rotated empty field handed to a filter as a source stays a typed, empty field (not color).
- (void)testTransformedEmptyFieldRemainsTypedAsSource {
    IPR_REQUIRE_METAL();
    IPRLayer *root = [IPRLayer new]; root.frame = CGRectMake(0, 0, 40, 40);
    IPRLayer *panel = [IPRLayer new]; panel.frame = root.frame; [root addSublayer:panel];
    IPRSDFLayer *empty = [IPRSDFLayer new]; empty.frame = root.frame;
    empty.effect = [IPRSDFOutputEffect new];
    empty.transform = CATransform3DMakeRotation(.4, 0, 0, 1);
    IPRLayer *color = [IPRLayer new]; color.frame = root.frame;
    color.content = [[IPRSolidColorContent alloc] initWithPixelSize:CGSizeMake(40, 40) color:IPRGreen];
    [panel addSublayer:empty]; [panel addSublayer:color];
    IPRIdentityFilter *capture = [IPRIdentityFilter new]; capture.sourceLayers = @[empty]; panel.filters = @[capture];
    IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:1] render];
    IPRAssertPixel(out, 20, 20, IPRGreen, .02);
    IPRLayerRenderContent *source = [capture.capturedSources objectForKey:empty];
    XCTAssertNotNil(source);
    XCTAssertEqual(source.encoding.kind, IPRRenderContentKindField);
    XCTAssertTrue(source.encoding.empty);
}
- (void)testNativeLayerGeometryAccumulationAndClipBounds {
    auto layer = std::make_shared<ipr::Layer>();
    layer->setBounds({10, 20, 40, 30});
    layer->setClipToBounds(false);
    XCTAssertFalse(ipr::rendering::layerClipBounds(*layer, {3, 5}).has_value());

    layer->setClipToBounds(true);
    const auto isolated = ipr::rendering::layerClipBounds(*layer, {3, 5});
    XCTAssertTrue(isolated.has_value());
    XCTAssertEqual(isolated->origin.x, 13);
    XCTAssertEqual(isolated->origin.y, 25);
    XCTAssertEqual(isolated->size.width, 40);
    XCTAssertEqual(isolated->size.height, 30);

    const auto inherited = ipr::rendering::layerClipBounds(*layer, {3, 5}, ipr::Rect{20, 30, 50, 50});
    XCTAssertTrue(inherited.has_value());
    XCTAssertEqual(inherited->origin.x, 20);
    XCTAssertEqual(inherited->origin.y, 30);
    XCTAssertEqual(inherited->size.width, 33);
    XCTAssertEqual(inherited->size.height, 25);

    auto blur = std::make_shared<ipr::BlurFilter>();
    blur->setRadius(2);
    struct DisplacedCopyFilter : ipr::Filter {
        ipr::Rect outputBounds(ipr::Rect input) const override {
            if (std::isinf(input.origin.x) || std::isinf(input.origin.y)) {
                return input;
            }
            const ipr::Rect copy = {input.origin.x + 10, input.origin.y - 10, input.size.width + 6, input.size.height + 6};
            const double x0 = std::min(input.origin.x, copy.origin.x);
            const double y0 = std::min(input.origin.y, copy.origin.y);
            const double x1 = std::max(input.origin.x + input.size.width, copy.origin.x + copy.size.width);
            const double y1 = std::max(input.origin.y + input.size.height, copy.origin.y + copy.size.height);
            return {x0, y0, x1 - x0, y1 - y0};
        }
    };
    layer->setClipToBounds(false);
    layer->setFilters({blur, std::make_shared<DisplacedCopyFilter>()});

    ipr::Layer child;
    child.setPosition({3, 5});
    child.setAnchorPoint({0, 0});
    ipr::rendering::LayerGeometry geometry(
        {ipr::rendering::ProjectionBoundsKind::Finite, layer->bounds()},
        {ipr::rendering::ProjectionBoundsKind::Empty, {}}
    );
    geometry.includeSublayer(child, {ipr::rendering::ProjectionBoundsKind::Finite, {0, 0, 20, 10}});
    const bool cropped = geometry.applyFiltersAndClip(*layer);
    XCTAssertFalse(cropped);
    const auto box = geometry.boundingBox();
    XCTAssertEqual(box.kind, ipr::rendering::ProjectionBoundsKind::Finite);
    // Bounds (10,20,40,30) U child (3,5,20,10) = (3,5,47,45), blur reach 6.0 => (-3,-1,59,57),
    // displaced copy shifts by (+10,-10) and widens by +6 => maxX = 72, minY = -11.
    XCTAssertEqualWithAccuracy(box.rect.origin.x, -3.0, 1e-9);
    XCTAssertEqualWithAccuracy(box.rect.origin.y, -11.0, 1e-9);
    XCTAssertEqualWithAccuracy(box.rect.size.width, 75.0, 1e-9);
    XCTAssertEqualWithAccuracy(box.rect.size.height, 67.0, 1e-9);

    layer->setClipToBounds(true);
    ipr::rendering::LayerGeometry clippedGeometry(
        {ipr::rendering::ProjectionBoundsKind::Finite, layer->bounds()},
        {ipr::rendering::ProjectionBoundsKind::Empty, {}}
    );
    clippedGeometry.includeSublayer(child, {ipr::rendering::ProjectionBoundsKind::Finite, {0, 0, 20, 10}});
    clippedGeometry.applyFiltersAndClip(*layer);
    const auto clippedBox = clippedGeometry.boundingBox();
    XCTAssertEqual(clippedBox.kind, ipr::rendering::ProjectionBoundsKind::Finite);
    XCTAssertEqualWithAccuracy(clippedBox.rect.origin.x, 10, 1e-9);
    XCTAssertEqualWithAccuracy(clippedBox.rect.origin.y, 20, 1e-9);
    XCTAssertEqualWithAccuracy(clippedBox.rect.size.width, 40, 1e-9);
    XCTAssertEqualWithAccuracy(clippedBox.rect.size.height, 30, 1e-9);

    auto backdrop = std::make_shared<ipr::BackdropLayer>();
    backdrop->setBounds({0, 0, 40, 30});
    backdrop->setFilters({blur, std::make_shared<DisplacedCopyFilter>()});
    ipr::rendering::LayerGeometry backdropGeometry(
        {ipr::rendering::ProjectionBoundsKind::Finite, backdrop->bounds()},
        {ipr::rendering::ProjectionBoundsKind::Empty, {}}
    );
    XCTAssertTrue(backdropGeometry.applyFiltersAndClip(*backdrop));
}
- (void)testFlipsHorizontalAxisMirrorsOwnSpaceAndFlippedSublayersMirrorBack {
    IPR_REQUIRE_METAL();
    for (double scale : {1., 2., 3.}) {
        for (double boundsX : {0., 7.}) {
            IPRLayer *root = [IPRLayer new]; root.frame = CGRectMake(0, 0, 100, 100);
            IPRLayer *parent = [IPRLayer new]; parent.frame = CGRectMake(10, 20, 60, 60);
            parent.bounds = CGRectMake(boundsX, 0, 60, 60);
            parent.flipsHorizontalAxis = YES;
            IPRLayer *mirrored = [IPRLayer new]; mirrored.frame = CGRectMake(boundsX + 5, 5, 20, 10);
            mirrored.content = [[IPRQuadrantContent alloc] initWithPixelSize:CGSizeMake(20, 10)
                topLeft:IPRRed topRight:IPRGreen bottomLeft:IPRBlue bottomRight:IPRWhite];
            IPRLayer *restored = [IPRLayer new]; restored.frame = CGRectMake(boundsX + 30, 30, 20, 10);
            restored.anchorPoint = CGPointMake(.2, .7);
            restored.frame = CGRectMake(boundsX + 30, 30, 20, 10);
            restored.flipsHorizontalAxis = YES;
            restored.content = [[IPRQuadrantContent alloc] initWithPixelSize:CGSizeMake(20, 10)
                topLeft:IPRRed topRight:IPRGreen bottomLeft:IPRBlue bottomRight:IPRWhite];
            [parent addSublayer:mirrored]; [parent addSublayer:restored]; [root addSublayer:parent];
            XCTAssertTrue(CGRectEqualToRect(parent.frame, CGRectMake(10, 20, 60, 60)));
            IPRTestOutput *out = [[IPRTestHarness harnessWithLayer:root renderScale:scale] render];
            auto pixel = [&](double x, double y) { return CGPointMake(x * scale, y * scale); };
            // The unflipped sublayer: own x 5..25 lands at 60 - 25 .. 60 - 5, root 45..65, mirrored.
            CGPoint p = pixel(47, 27); IPRAssertPixel(out, p.x, p.y, IPRGreen, .02);
            p = pixel(63, 27); IPRAssertPixel(out, p.x, p.y, IPRRed, .02);
            p = pixel(47, 33); IPRAssertPixel(out, p.x, p.y, IPRWhite, .02);
            p = pixel(63, 33); IPRAssertPixel(out, p.x, p.y, IPRBlue, .02);
            p = pixel(43, 27); IPRAssertPixel(out, p.x, p.y, IPRClear, .02);
            // The flipped sublayer: own x 30..50 lands at root 20..40, unmirrored.
            p = pixel(22, 52); IPRAssertPixel(out, p.x, p.y, IPRRed, .02);
            p = pixel(38, 52); IPRAssertPixel(out, p.x, p.y, IPRGreen, .02);
            p = pixel(22, 58); IPRAssertPixel(out, p.x, p.y, IPRBlue, .02);
            p = pixel(38, 58); IPRAssertPixel(out, p.x, p.y, IPRWhite, .02);
            p = pixel(42, 52); IPRAssertPixel(out, p.x, p.y, IPRClear, .02);
        }
    }
}

- (void)testCoreTransform3DOperationsAndBridgeRoundTrip {
    auto assertNear = [](const ipr::Transform3D &actual, const ipr::Transform3D &expected, double tolerance = 1e-12) {
        const auto actualValues = actual.values();
        const auto expectedValues = expected.values();
        for (size_t index = 0; index < 16; ++index) {
            XCTAssertEqualWithAccuracy(actualValues[index], expectedValues[index], tolerance, @"component %zu", index);
        }
    };

    XCTAssertTrue(ipr::Transform3D::identity.isIdentity());

    const ipr::AffineTransform coreAffine{1.4, -0.35, 0.25, 0.85, -12.5, 31.25};
    const ipr::Transform3D lifted = ipr::Transform3D::affine(coreAffine);
    XCTAssertTrue(lifted.isAffine());
    const ipr::AffineTransform coreExtracted = lifted.affineTransform();
    XCTAssertEqual(coreExtracted.a, coreAffine.a);
    XCTAssertEqual(coreExtracted.b, coreAffine.b);
    XCTAssertEqual(coreExtracted.c, coreAffine.c);
    XCTAssertEqual(coreExtracted.d, coreAffine.d);
    XCTAssertEqual(coreExtracted.tx, coreAffine.tx);
    XCTAssertEqual(coreExtracted.ty, coreAffine.ty);

    const ipr::Transform3D translated = ipr::Transform3D::translation(11.5, -23.25, 7.75);
    XCTAssertEqual(translated.m41, 11.5);
    XCTAssertEqual(translated.m42, -23.25);
    XCTAssertEqual(translated.m43, 7.75);

    const ipr::Transform3D scaled = ipr::Transform3D::scale(1.75, -0.5, 2.25);
    XCTAssertEqual(scaled.m11, 1.75);
    XCTAssertEqual(scaled.m22, -0.5);
    XCTAssertEqual(scaled.m33, 2.25);

    XCTAssertTrue(ipr::Transform3D::rotation(0.7, 0, 0, 0).isIdentity());
    const ipr::Transform3D rot = ipr::Transform3D::rotation(0.73, 1.5, -2.25, 3.0);
    assertNear(rot.concatenated(ipr::Transform3D::rotation(-0.73, 1.5, -2.25, 3.0)), ipr::Transform3D::identity);

    ipr::Transform3D corePerspective;
    corePerspective.m34 = -1.0 / 180.0;
    const ipr::Transform3D coreChain = corePerspective
        .translated(9.0, -4.5, 2.0)
        .scaled(1.2, 0.85, 1.4)
        .rotated(0.62, 1.0, -2.0, 0.5);
    XCTAssertFalse(coreChain.isAffine());
    assertNear(coreChain.concatenated(coreChain.inverted()), ipr::Transform3D::identity, 1e-10);
    assertNear(coreChain.inverted().concatenated(coreChain), ipr::Transform3D::identity, 1e-10);

    const ipr::Transform3D coreSingular = ipr::Transform3D::scale(1, 0, 1);
    XCTAssertTrue(coreSingular.inverted() == coreSingular);

    const simd_double4x4 simdTranslation = simd_matrix(
        simd_make_double4(1, 0, 0, 0),
        simd_make_double4(0, 1, 0, 0),
        simd_make_double4(0, 0, 1, 0),
        simd_make_double4(10, 20, 30, 1)
    );
    assertNear(ipr::Transform3D(simdTranslation), ipr::Transform3D::translation(10, 20, 30), 0);
    XCTAssertTrue(simd_equal(ipr::Transform3D(simdTranslation).double4x4(), simdTranslation));

    const simd_float4x4 simdScale = simd_matrix(
        simd_make_float4(2, 0, 0, 0),
        simd_make_float4(0, 3, 0, 0),
        simd_make_float4(0, 0, 4, 0),
        simd_make_float4(0, 0, 0, 1)
    );
    assertNear(ipr::Transform3D(simdScale), ipr::Transform3D::scale(2, 3, 4), 0);
    XCTAssertTrue(simd_equal(ipr::Transform3D(simdScale).float4x4(), simdScale));
    XCTAssertTrue(ipr::bridge::cppTransform3D(ipr::bridge::objcTransform3D(coreChain)) == coreChain);
}
@end
