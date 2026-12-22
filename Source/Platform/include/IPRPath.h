//
//  Created by ktiays on 2026/9/7.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import <Foundation/Foundation.h>
#include <CoreGraphics/CGGeometry.h>
#include <CoreGraphics/CGAffineTransform.h>

NS_ASSUME_NONNULL_BEGIN

/// Rule deciding which regions of a path are inside when filling.
typedef NS_ENUM(NSInteger, IPRPathFillRule) {
    IPRPathFillRuleNonZero,
    IPRPathFillRuleEvenOdd,
} NS_SWIFT_NAME(PathFillRule);

typedef NS_ENUM(NSInteger, IPRPathLineJoin) {
    /// Sharp corner. When the miter would extend beyond `miterLimit` * half the width the join
    /// becomes a bevel.
    IPRPathLineJoinMiter,
    IPRPathLineJoinBevel,
    IPRPathLineJoinRound,
} NS_SWIFT_NAME(PathLineJoin);

typedef NS_ENUM(NSInteger, IPRPathLineCap) {
    IPRPathLineCapButt,
    IPRPathLineCapSquare,
    IPRPathLineCapRound,
} NS_SWIFT_NAME(PathLineCap);

typedef NS_ENUM(NSInteger, IPRPathElementType) {
    /// One point.
    IPRPathElementMoveToPoint,
    /// One point.
    IPRPathElementAddLineToPoint,
    /// Control point, then end point.
    IPRPathElementAddQuadCurveToPoint,
    /// Two control points, then end point.
    IPRPathElementAddCurveToPoint,
    /// No points.
    IPRPathElementCloseSubpath,
} NS_SWIFT_NAME(PathElementType);

FOUNDATION_EXPORT NSErrorDomain const IPRPathErrorDomain NS_SWIFT_NAME(PathErrorDomain);

typedef NS_ERROR_ENUM(IPRPathErrorDomain, IPRPathErrorCode) {
    /// The requested tolerance cannot be met within the subdivision or 1,048,576-vertex stroke limit.
    IPRPathErrorPrecisionUnattainable = 1,
    /// Coordinates are too large for the requested tolerance.
    IPRPathErrorCoordinateRange = 2,
    /// A non-finite coordinate, a non-positive tolerance, or an invalid stroke style.
    IPRPathErrorInvalidInput = 3,
    /// The boolean result could not be brought to a valid polygon set.
    IPRPathErrorNoncanonicalResult = 4,
} NS_SWIFT_NAME(PathError);

/// How a path is stroked. Immutable.
NS_SWIFT_NAME(PathStrokeStyle)
@interface IPRPathStrokeStyle : NSObject <NSCopying>

- (instancetype)initWithWidth:(CGFloat)width
                     lineJoin:(IPRPathLineJoin)lineJoin
                      lineCap:(IPRPathLineCap)lineCap
                   miterLimit:(CGFloat)miterLimit NS_DESIGNATED_INITIALIZER;
/// Miter joins, butt caps, miter limit 10.
- (instancetype)initWithWidth:(CGFloat)width;
- (instancetype)init NS_UNAVAILABLE;
+ (instancetype)new NS_UNAVAILABLE;

@property (nonatomic, readonly) CGFloat width;
/// Also applies at exact cusps. A 180-degree reversal adds a disc only for round joins;
/// bevel and miter joins add no disc. Caps apply only at open subpath endpoints.
@property (nonatomic, readonly) IPRPathLineJoin lineJoin;
@property (nonatomic, readonly) IPRPathLineCap lineCap;
/// Ratio of the miter length to half the width above which a miter join is drawn as a bevel.
@property (nonatomic, readonly) CGFloat miterLimit;

@end

/// A vector path: subpaths of lines and quadratic or cubic Bézier curves. The engine's own path
/// model; it does not depend on CGPath.
///
/// Coordinates are in points. A path is mutable; every mutation advances its revision, and the
/// engine caches prepared geometry per revision. Objects that consume a path copy it, so mutating
/// a path after handing it over changes nothing until it is handed over again.
///
/// The geometry operations return polygonal paths (curves are flattened within `tolerance`). Their
/// `tolerance` is a design tolerance on the boundary displacement of every surviving feature:
/// curve flattening, stroke construction and integer quantisation stay within it under the
/// documented model. Integer quantisation can collapse sub-grid features; valid quantised
/// contours are retained without heuristic thin-feature removal. It is not a
/// per-input certificate. The results are valid polygon sets (winding number 0 or 1 everywhere)
/// with holes oriented opposite to their outer contour, so they fill identically under either rule.
NS_SWIFT_NAME(Path)
@interface IPRPath : NSObject <NSCopying>

- (instancetype)init NS_DESIGNATED_INITIALIZER;
+ (instancetype)pathWithRect:(CGRect)rect;
+ (instancetype)pathWithEllipseInRect:(CGRect)rect;
+ (instancetype)pathWithRoundedRect:(CGRect)rect cornerRadius:(CGFloat)cornerRadius;

// MARK: Building

- (void)moveToPoint:(CGPoint)point;
- (void)addLineToPoint:(CGPoint)point;
- (void)addQuadCurveToPoint:(CGPoint)point controlPoint:(CGPoint)controlPoint;
- (void)addCurveToPoint:(CGPoint)point controlPoint1:(CGPoint)controlPoint1 controlPoint2:(CGPoint)controlPoint2;
- (void)closeSubpath;
- (void)appendPath:(IPRPath *)path;
- (void)removeAllPoints;

// MARK: Queries

@property (nonatomic, readonly, getter=isEmpty) BOOL empty;
/// Control-point hull, or `CGRectNull` for an empty path.
@property (nonatomic, readonly) CGRect boundingBox;
@property (nonatomic, readonly) NSUInteger elementCount;
- (void)enumerateElementsUsingBlock:(void (NS_NOESCAPE ^)(IPRPathElementType type, const CGPoint *points, NSUInteger pointCount, BOOL *stop))block;

// MARK: Transforms

- (void)applyTransform:(CGAffineTransform)transform;
- (IPRPath *)pathByApplyingTransform:(CGAffineTransform)transform;

// MARK: Geometry (polygonal results)

- (nullable IPRPath *)unionWithPath:(IPRPath *)other fillRule:(IPRPathFillRule)fillRule tolerance:(CGFloat)tolerance error:(NSError **)error;
- (nullable IPRPath *)intersectionWithPath:(IPRPath *)other fillRule:(IPRPathFillRule)fillRule tolerance:(CGFloat)tolerance error:(NSError **)error;
- (nullable IPRPath *)differenceWithPath:(IPRPath *)other fillRule:(IPRPathFillRule)fillRule tolerance:(CGFloat)tolerance error:(NSError **)error;
- (nullable IPRPath *)symmetricDifferenceWithPath:(IPRPath *)other fillRule:(IPRPathFillRule)fillRule tolerance:(CGFloat)tolerance error:(NSError **)error;
/// The filled region of the receiver under `fillRule` as a valid polygon set.
- (nullable IPRPath *)simplifiedWithFillRule:(IPRPathFillRule)fillRule tolerance:(CGFloat)tolerance error:(NSError **)error;
/// The region covered by stroking the receiver with `style`, as a valid polygon set.
/// Circular joins, caps and fold arcs share the tolerance budget. If the requested precision
/// exceeds the subdivision or 1,048,576-vertex limit, returns PrecisionUnattainable.
- (nullable IPRPath *)strokedOutlineWithStyle:(IPRPathStrokeStyle *)style tolerance:(CGFloat)tolerance error:(NSError **)error;

/// The default tolerance of the geometry operations, in points.
@property (class, nonatomic, readonly) CGFloat defaultTolerance;
- (nullable IPRPath *)unionWithPath:(IPRPath *)other fillRule:(IPRPathFillRule)fillRule error:(NSError **)error;
- (nullable IPRPath *)intersectionWithPath:(IPRPath *)other fillRule:(IPRPathFillRule)fillRule error:(NSError **)error;
- (nullable IPRPath *)differenceWithPath:(IPRPath *)other fillRule:(IPRPathFillRule)fillRule error:(NSError **)error;
- (nullable IPRPath *)symmetricDifferenceWithPath:(IPRPath *)other fillRule:(IPRPathFillRule)fillRule error:(NSError **)error;
- (nullable IPRPath *)simplifiedWithFillRule:(IPRPathFillRule)fillRule error:(NSError **)error;
- (nullable IPRPath *)strokedOutlineWithStyle:(IPRPathStrokeStyle *)style error:(NSError **)error;

@end

NS_ASSUME_NONNULL_END
