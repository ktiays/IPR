//
//  Created by ktiays on 2026/9/7.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Metal/Geometry.h"
#import "Bridge/Shapes/IPRPath+Private.h"

#include <cmath>

using namespace ipr::path;

NSErrorDomain const IPRPathErrorDomain = @"IPRPathErrorDomain";

static NSError *IPRPathError(IPRPathErrorCode code, NSString *message) {
    return [NSError errorWithDomain:IPRPathErrorDomain code:code userInfo:@{ NSLocalizedDescriptionKey: message }];
}

static inline Vec2 IPRVec(CGPoint p) {
    return { (double)p.x, (double)p.y };
}

@implementation IPRPathStrokeStyle {
    StrokeStyle _value;
}

- (instancetype)initWithWidth:(CGFloat)width lineJoin:(IPRPathLineJoin)lineJoin lineCap:(IPRPathLineCap)lineCap miterLimit:(CGFloat)miterLimit {
    self = [super init];
    if (self) {
        _value.width = width;
        _value.join = static_cast<LineJoin>(lineJoin);
        _value.cap = static_cast<LineCap>(lineCap);
        _value.miterLimit = miterLimit;
    }
    return self;
}

- (instancetype)initWithWidth:(CGFloat)width {
    return [self initWithWidth:width lineJoin:IPRPathLineJoinMiter lineCap:IPRPathLineCapButt miterLimit:10.0];
}

- (id)copyWithZone:(NSZone *)zone {
    return self;  // immutable
}

- (BOOL)isEqual:(id)object {
    if (![object isKindOfClass:[IPRPathStrokeStyle class]]) {
        return NO;
    }
    IPRPathStrokeStyle *other = object;
    return _value.width == other->_value.width && _value.join == other->_value.join && _value.cap == other->_value.cap && _value.miterLimit == other->_value.miterLimit;
}

- (NSUInteger)hash {
    return [@(_value.width) hash] ^ ((NSUInteger)_value.join << 8) ^ ((NSUInteger)_value.cap << 12) ^ [@(_value.miterLimit) hash];
}

- (CGFloat)width { return _value.width; }
- (IPRPathLineJoin)lineJoin { return static_cast<IPRPathLineJoin>(_value.join); }
- (IPRPathLineCap)lineCap { return static_cast<IPRPathLineCap>(_value.cap); }
- (CGFloat)miterLimit { return _value.miterLimit; }
- (StrokeStyle)_style {
    auto style = _value;
    if (style.join != LineJoin::Miter && style.join != LineJoin::Bevel && style.join != LineJoin::Round) {
        style.join = LineJoin::Miter;
    }
    if (style.cap != LineCap::Butt && style.cap != LineCap::Square && style.cap != LineCap::Round) {
        style.cap = LineCap::Butt;
    }
    return style;
}

@end


@implementation IPRPath {
    ipr::Path _path;
}
- (instancetype)init {
    return [super init];
}
+ (instancetype)_pathWithData:(const Data &)data {
    return [self _pathWithCppPath:ipr::Path(data)];
}
+ (instancetype)_pathWithCppPath:(ipr::Path)path {
    IPRPath *bridge = [[self alloc] init];
    bridge->_path = std::move(path);
    return bridge;
}
+ (instancetype)pathWithRect:(CGRect)rect {
    return [self _pathWithCppPath:ipr::Path::rectangle(ipr::metal::rect(rect))];
}
+ (instancetype)pathWithEllipseInRect:(CGRect)rect {
    return [self _pathWithCppPath:ipr::Path::ellipse(ipr::metal::rect(rect))];
}
+ (instancetype)pathWithRoundedRect:(CGRect)rect cornerRadius:(CGFloat)radius {
    return [self _pathWithCppPath:ipr::Path::roundedRectangle(ipr::metal::rect(rect), radius)];
}
- (id)copyWithZone:(NSZone *)zone {
    IPRPath *copy = [[IPRPath allocWithZone:zone] init];
    copy->_path = _path;
    return copy;
}
- (const Data &)_data { return _path.data(); }
- (void)moveToPoint:(CGPoint)point { _path.moveToPoint(IPRVec(point)); }
- (void)addLineToPoint:(CGPoint)point { _path.addLineToPoint(IPRVec(point)); }
- (void)addQuadCurveToPoint:(CGPoint)point controlPoint:(CGPoint)control { _path.addQuadCurveToPoint(IPRVec(point), IPRVec(control)); }
- (void)addCurveToPoint:(CGPoint)point controlPoint1:(CGPoint)first controlPoint2:(CGPoint)second { _path.addCurveToPoint(IPRVec(point), IPRVec(first), IPRVec(second)); }
- (void)closeSubpath { _path.closeSubpath(); }
- (void)appendPath:(IPRPath *)path { _path.appendPath(path->_path); }
- (void)removeAllPoints { _path.removeAllPoints(); }
- (BOOL)isEmpty { return _path.empty(); }
- (NSUInteger)elementCount { return _path.elementCount(); }
- (CGRect)boundingBox {
    const auto bounds = _path.boundingBox();
    return bounds ? CGRectMake(bounds->origin.x, bounds->origin.y, bounds->size.width, bounds->size.height) : CGRectNull;
}
- (void)enumerateElementsUsingBlock:(void (NS_NOESCAPE ^)(IPRPathElementType, const CGPoint *, NSUInteger, BOOL *))block {
    _path.enumerateElements([block](Verb verb, const Vec2 *values, size_t count) {
        CGPoint points[3];
        for (size_t index = 0; index < count; ++index) {
            points[index] = CGPointMake(values[index].x, values[index].y);
        }
        BOOL stop = NO;
        block(static_cast<IPRPathElementType>(verb), points, count, &stop);
        return !stop;
    });
}
- (void)applyTransform:(CGAffineTransform)t {
    _path.applyTransform(t.a, t.b, t.c, t.d, t.tx, t.ty);
}
- (IPRPath *)pathByApplyingTransform:(CGAffineTransform)t {
    IPRPath *copy = [self copy];
    [copy applyTransform:t];
    return copy;
}
+ (CGFloat)defaultTolerance { return ipr::Path::defaultTolerance; }
static IPRPath *pathResult(std::optional<ipr::Path> result, const ipr::PathError &failure, NSError **error) {
    if (!result) {
        if (error) {
            *error = IPRPathError(static_cast<IPRPathErrorCode>(failure.code), [NSString stringWithUTF8String:failure.message.c_str()]);
        }
        return nil;
    }
    return [IPRPath _pathWithCppPath:std::move(*result)];
}
- (IPRPath *)_booleanWithPath:(IPRPath *)other operation:(BooleanOperation)op fillRule:(IPRPathFillRule)rule tolerance:(CGFloat)tolerance error:(NSError **)error {
    ipr::PathError failure{};
    auto result = _path.booleanWithPath(other ? &other->_path : nullptr, op, IPRFillRuleFromPublic(rule), tolerance, &failure);
    return pathResult(std::move(result), failure, error);
}
- (IPRPath *)strokedOutlineWithStyle:(IPRPathStrokeStyle *)style tolerance:(CGFloat)tolerance error:(NSError **)error {
    ipr::PathError failure{};
    const auto value = style ? [style _style] : StrokeStyle();
    auto result = _path.strokedOutline(style ? &value : nullptr, tolerance, &failure);
    return pathResult(std::move(result), failure, error);
}
- (nullable IPRPath *)unionWithPath:(IPRPath *)other fillRule:(IPRPathFillRule)fillRule tolerance:(CGFloat)tolerance error:(NSError **)error {
    return [self _booleanWithPath:other operation:BooleanOperation::Union fillRule:fillRule tolerance:tolerance error:error];
}

- (nullable IPRPath *)intersectionWithPath:(IPRPath *)other fillRule:(IPRPathFillRule)fillRule tolerance:(CGFloat)tolerance error:(NSError **)error {
    return [self _booleanWithPath:other operation:BooleanOperation::Intersection fillRule:fillRule tolerance:tolerance error:error];
}

- (nullable IPRPath *)differenceWithPath:(IPRPath *)other fillRule:(IPRPathFillRule)fillRule tolerance:(CGFloat)tolerance error:(NSError **)error {
    return [self _booleanWithPath:other operation:BooleanOperation::Difference fillRule:fillRule tolerance:tolerance error:error];
}

- (nullable IPRPath *)symmetricDifferenceWithPath:(IPRPath *)other fillRule:(IPRPathFillRule)fillRule tolerance:(CGFloat)tolerance error:(NSError **)error {
    return [self _booleanWithPath:other operation:BooleanOperation::SymmetricDifference fillRule:fillRule tolerance:tolerance error:error];
}

- (nullable IPRPath *)simplifiedWithFillRule:(IPRPathFillRule)fillRule tolerance:(CGFloat)tolerance error:(NSError **)error {
    return [self _booleanWithPath:nil operation:BooleanOperation::Union fillRule:fillRule tolerance:tolerance error:error];
}

- (nullable IPRPath *)unionWithPath:(IPRPath *)other fillRule:(IPRPathFillRule)fillRule error:(NSError **)error {
    return [self unionWithPath:other fillRule:fillRule tolerance:IPRPath.defaultTolerance error:error];
}

- (nullable IPRPath *)intersectionWithPath:(IPRPath *)other fillRule:(IPRPathFillRule)fillRule error:(NSError **)error {
    return [self intersectionWithPath:other fillRule:fillRule tolerance:IPRPath.defaultTolerance error:error];
}

- (nullable IPRPath *)differenceWithPath:(IPRPath *)other fillRule:(IPRPathFillRule)fillRule error:(NSError **)error {
    return [self differenceWithPath:other fillRule:fillRule tolerance:IPRPath.defaultTolerance error:error];
}

- (nullable IPRPath *)symmetricDifferenceWithPath:(IPRPath *)other fillRule:(IPRPathFillRule)fillRule error:(NSError **)error {
    return [self symmetricDifferenceWithPath:other fillRule:fillRule tolerance:IPRPath.defaultTolerance error:error];
}

- (nullable IPRPath *)simplifiedWithFillRule:(IPRPathFillRule)fillRule error:(NSError **)error {
    return [self simplifiedWithFillRule:fillRule tolerance:IPRPath.defaultTolerance error:error];
}

- (nullable IPRPath *)strokedOutlineWithStyle:(IPRPathStrokeStyle *)style error:(NSError **)error {
    return [self strokedOutlineWithStyle:style tolerance:IPRPath.defaultTolerance error:error];
}

@end
