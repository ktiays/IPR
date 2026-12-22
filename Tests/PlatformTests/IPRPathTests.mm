//
//  Created by ktiays on 2026/9/7.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

//
//  Public IPRPath API: building, queries, transforms, copy and snapshot semantics, the geometry
//  operations with their error contract.
//

#import <XCTest/XCTest.h>

#import "include/IPRPath.h"

@interface IPRPathTests : XCTestCase
@end

@implementation IPRPathTests

static double IPRPolygonArea(IPRPath *path) {
    // Shoelace over polygonal subpaths (the geometry operations return only lines).
    __block double area = 0.0;
    __block CGPoint start = CGPointZero, pen = CGPointZero;
    [path enumerateElementsUsingBlock:^(IPRPathElementType type, const CGPoint *points, NSUInteger count, BOOL *stop) {
        switch (type) {
            case IPRPathElementMoveToPoint:
                start = pen = points[0];
                break;
            case IPRPathElementAddLineToPoint:
                area += pen.x * points[0].y - points[0].x * pen.y;
                pen = points[0];
                break;
            case IPRPathElementCloseSubpath:
                area += pen.x * start.y - start.x * pen.y;
                pen = start;
                break;
            default:
                XCTFail(@"polygonal result expected");
        }
    }];
    return 0.5 * area;
}

- (void)testBuildingAndQueries {
    IPRPath *path = [[IPRPath alloc] init];
    XCTAssertTrue(path.isEmpty);
    XCTAssertTrue(CGRectIsNull(path.boundingBox));
    [path moveToPoint:CGPointMake(1, 2)];
    [path addLineToPoint:CGPointMake(11, 2)];
    [path addQuadCurveToPoint:CGPointMake(11, 12) controlPoint:CGPointMake(14, 7)];
    [path addCurveToPoint:CGPointMake(1, 12) controlPoint1:CGPointMake(8, 15) controlPoint2:CGPointMake(4, 9)];
    [path closeSubpath];
    XCTAssertFalse(path.isEmpty);
    XCTAssertEqual(path.elementCount, 5u);
    CGRect box = path.boundingBox;
    XCTAssertEqualWithAccuracy(CGRectGetMinX(box), 1, 1e-12);
    XCTAssertEqualWithAccuracy(CGRectGetMaxX(box), 14, 1e-12);
    XCTAssertEqualWithAccuracy(CGRectGetMaxY(box), 15, 1e-12);
    __block NSUInteger seen = 0;
    [path enumerateElementsUsingBlock:^(IPRPathElementType type, const CGPoint *points, NSUInteger count, BOOL *stop) {
        if (seen == 2) {
            XCTAssertEqual(type, IPRPathElementAddQuadCurveToPoint);
            XCTAssertEqual(count, 2u);
            XCTAssertEqual(points[0].x, 14);
            XCTAssertEqual(points[1].y, 12);
        }
        ++seen;
    }];
    XCTAssertEqual(seen, 5u);
    __block NSUInteger stopped = 0;
    [path enumerateElementsUsingBlock:^(IPRPathElementType type, const CGPoint *points, NSUInteger count, BOOL *stop) {
        ++stopped;
        *stop = YES;
    }];
    XCTAssertEqual(stopped, 1u);
}

- (void)testCopyIsIndependent {
    IPRPath *path = [IPRPath pathWithRect:CGRectMake(0, 0, 10, 10)];
    IPRPath *copy = [path copy];
    [path addLineToPoint:CGPointMake(50, 50)];
    XCTAssertEqual(copy.elementCount, 5u);
    XCTAssertEqual(path.elementCount, 6u);
}

- (void)testTransforms {
    IPRPath *path = [IPRPath pathWithRect:CGRectMake(0, 0, 10, 10)];
    IPRPath *moved = [path pathByApplyingTransform:CGAffineTransformMakeTranslation(5, -3)];
    XCTAssertEqualWithAccuracy(CGRectGetMinX(moved.boundingBox), 5, 1e-12);
    XCTAssertEqualWithAccuracy(CGRectGetMinY(moved.boundingBox), -3, 1e-12);
    XCTAssertEqualWithAccuracy(CGRectGetMinX(path.boundingBox), 0, 1e-12);
    [path applyTransform:CGAffineTransformMakeScale(2, 3)];
    XCTAssertEqualWithAccuracy(CGRectGetWidth(path.boundingBox), 20, 1e-12);
    XCTAssertEqualWithAccuracy(CGRectGetHeight(path.boundingBox), 30, 1e-12);
}

- (void)testShapeConstructors {
    NSError *error = nil;
    IPRPath *ellipse = [[IPRPath pathWithEllipseInRect:CGRectMake(0, 0, 200, 100)] simplifiedWithFillRule:IPRPathFillRuleNonZero tolerance:0.01 error:&error];
    XCTAssertNotNil(ellipse, @"%@", error);
    XCTAssertEqualWithAccuracy(IPRPolygonArea(ellipse), M_PI * 100 * 50, M_PI * 100 * 50 * 0.001);
    IPRPath *rounded = [[IPRPath pathWithRoundedRect:CGRectMake(0, 0, 100, 100) cornerRadius:20] simplifiedWithFillRule:IPRPathFillRuleNonZero tolerance:0.01 error:&error];
    XCTAssertNotNil(rounded, @"%@", error);
    // Square minus the four corner pieces outside the quarter circles.
    const double expected = 100.0 * 100.0 - (4.0 - M_PI) * 20.0 * 20.0;
    XCTAssertEqualWithAccuracy(IPRPolygonArea(rounded), expected, expected * 0.001);
}

- (void)testBooleans {
    IPRPath *a = [IPRPath pathWithRect:CGRectMake(0, 0, 10, 10)];
    IPRPath *b = [IPRPath pathWithRect:CGRectMake(5, 5, 10, 10)];
    NSError *error = nil;
    IPRPath *u = [a unionWithPath:b fillRule:IPRPathFillRuleNonZero error:&error];
    XCTAssertNotNil(u, @"%@", error);
    XCTAssertEqualWithAccuracy(IPRPolygonArea(u), 175.0, 1e-6);
    IPRPath *i = [a intersectionWithPath:b fillRule:IPRPathFillRuleNonZero error:&error];
    XCTAssertEqualWithAccuracy(IPRPolygonArea(i), 25.0, 1e-6);
    IPRPath *d = [a differenceWithPath:b fillRule:IPRPathFillRuleNonZero error:&error];
    XCTAssertEqualWithAccuracy(IPRPolygonArea(d), 75.0, 1e-6);
    IPRPath *x = [a symmetricDifferenceWithPath:b fillRule:IPRPathFillRuleNonZero error:&error];
    XCTAssertEqualWithAccuracy(IPRPolygonArea(x), 150.0, 1e-6);
    // Disjoint intersection: a valid empty result, not an error.
    IPRPath *far = [IPRPath pathWithRect:CGRectMake(100, 100, 5, 5)];
    IPRPath *none = [a intersectionWithPath:far fillRule:IPRPathFillRuleNonZero error:&error];
    XCTAssertNotNil(none);
    XCTAssertTrue(none.isEmpty);
}

- (void)testSimplifyResolvesFillRules {
    // Nested squares with the same orientation: a hole under even-odd, solid under non-zero.
    IPRPath *nested = [IPRPath pathWithRect:CGRectMake(0, 0, 20, 20)];
    [nested appendPath:[IPRPath pathWithRect:CGRectMake(5, 5, 10, 10)]];
    NSError *error = nil;
    IPRPath *evenOdd = [nested simplifiedWithFillRule:IPRPathFillRuleEvenOdd error:&error];
    XCTAssertEqualWithAccuracy(IPRPolygonArea(evenOdd), 300.0, 1e-6);
    IPRPath *nonZero = [nested simplifiedWithFillRule:IPRPathFillRuleNonZero error:&error];
    XCTAssertEqualWithAccuracy(IPRPolygonArea(nonZero), 400.0, 1e-6);
    // A self-crossing bow tie fills both lobes.
    IPRPath *bow = [[IPRPath alloc] init];
    [bow moveToPoint:CGPointMake(0, 0)];
    [bow addLineToPoint:CGPointMake(8, 8)];
    [bow addLineToPoint:CGPointMake(8, 0)];
    [bow addLineToPoint:CGPointMake(0, 8)];
    [bow closeSubpath];
    IPRPath *lobes = [bow simplifiedWithFillRule:IPRPathFillRuleNonZero error:&error];
    XCTAssertNotNil(lobes, @"%@", error);
    XCTAssertEqualWithAccuracy(IPRPolygonArea(lobes), 32.0, 1e-6);
}

- (void)testStrokedOutline {
    IPRPath *line = [[IPRPath alloc] init];
    [line moveToPoint:CGPointMake(0, 0)];
    [line addLineToPoint:CGPointMake(100, 0)];
    NSError *error = nil;
    IPRPath *butt = [line strokedOutlineWithStyle:[[IPRPathStrokeStyle alloc] initWithWidth:10] error:&error];
    XCTAssertNotNil(butt, @"%@", error);
    XCTAssertEqualWithAccuracy(IPRPolygonArea(butt), 1000.0, 1e-3);
    IPRPathStrokeStyle *square = [[IPRPathStrokeStyle alloc] initWithWidth:10 lineJoin:IPRPathLineJoinMiter lineCap:IPRPathLineCapSquare miterLimit:10];
    XCTAssertEqualWithAccuracy(IPRPolygonArea([line strokedOutlineWithStyle:square error:&error]), 1100.0, 1e-3);
    IPRPathStrokeStyle *round = [[IPRPathStrokeStyle alloc] initWithWidth:10 lineJoin:IPRPathLineJoinRound lineCap:IPRPathLineCapRound miterLimit:10];
    XCTAssertEqualWithAccuracy(IPRPolygonArea([line strokedOutlineWithStyle:round error:&error]), 1000.0 + M_PI * 25.0, 0.5);
    // The R = 10, h = 20 circle: a solid disc of radius 30.
    IPRPath *circle = [IPRPath pathWithEllipseInRect:CGRectMake(40, 40, 20, 20)];
    IPRPath *disc = [circle strokedOutlineWithStyle:[[IPRPathStrokeStyle alloc] initWithWidth:40] error:&error];
    XCTAssertNotNil(disc, @"%@", error);
    XCTAssertEqualWithAccuracy(IPRPolygonArea(disc), M_PI * 900.0, M_PI * 900.0 * 0.002);
    XCTAssertEqual(disc.elementCount > 0, YES);
}

- (void)testErrors {
    IPRPath *a = [IPRPath pathWithRect:CGRectMake(0, 0, 10, 10)];
    NSError *error = nil;
    XCTAssertNil([a unionWithPath:a fillRule:IPRPathFillRuleNonZero tolerance:0 error:&error]);
    XCTAssertEqualObjects(error.domain, IPRPathErrorDomain);
    XCTAssertEqual(error.code, IPRPathErrorInvalidInput);
    error = nil;
    IPRPath *nan = [[IPRPath alloc] init];
    [nan moveToPoint:CGPointMake(NAN, 0)];
    [nan addLineToPoint:CGPointMake(1, 1)];
    XCTAssertNil([nan simplifiedWithFillRule:IPRPathFillRuleNonZero error:&error]);
    XCTAssertEqual(error.code, IPRPathErrorInvalidInput);
    error = nil;
    IPRPath *huge = [IPRPath pathWithRect:CGRectMake(0, 0, 1e15, 1e15)];
    XCTAssertNil([huge simplifiedWithFillRule:IPRPathFillRuleNonZero tolerance:1e-6 error:&error]);
    XCTAssertEqual(error.code, IPRPathErrorCoordinateRange);
    error = nil;
    XCTAssertNil([a strokedOutlineWithStyle:[[IPRPathStrokeStyle alloc] initWithWidth:0] error:&error]);
    XCTAssertEqual(error.code, IPRPathErrorInvalidInput);
    // An empty path has an empty, non-nil result.
    error = nil;
    IPRPath *empty = [[[IPRPath alloc] init] simplifiedWithFillRule:IPRPathFillRuleNonZero error:&error];
    XCTAssertNotNil(empty);
    XCTAssertTrue(empty.isEmpty);
}

- (void)testStrokeStyleEquality {
    IPRPathStrokeStyle *a = [[IPRPathStrokeStyle alloc] initWithWidth:3];
    IPRPathStrokeStyle *b = [[IPRPathStrokeStyle alloc] initWithWidth:3 lineJoin:IPRPathLineJoinMiter lineCap:IPRPathLineCapButt miterLimit:10];
    XCTAssertEqualObjects(a, b);
    XCTAssertEqual(a.hash, b.hash);
    XCTAssertNotEqualObjects(a, [[IPRPathStrokeStyle alloc] initWithWidth:4]);
}

@end
