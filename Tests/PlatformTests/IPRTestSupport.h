//
//  Created by ktiays on 2026/9/5.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

//
//  Test support for IPRCore: headless output with pixel readback, simple contents,
//  an identity filter, and a render harness.
//

#import <XCTest/XCTest.h>

#if !TARGET_OS_OSX
// NSStringFromRect/Size/Point are only available on macOS; provide matching helpers for other targets.
inline NSString *NSStringFromRect(CGRect rect) {
    return [NSString stringWithFormat:@"{{%g, %g}, {%g, %g}}", rect.origin.x, rect.origin.y, rect.size.width, rect.size.height];
}

inline NSString *NSStringFromSize(CGSize size) {
    return [NSString stringWithFormat:@"{%g, %g}", size.width, size.height];
}

inline NSString *NSStringFromPoint(CGPoint point) {
    return [NSString stringWithFormat:@"{%g, %g}", point.x, point.y];
}

inline CGPoint NSMakePoint(CGFloat x, CGFloat y) {
    return CGPointMake(x, y);
}

@interface NSValue (IPRTestGeometry)
+ (NSValue *)valueWithPoint:(CGPoint)point;
+ (NSValue *)valueWithRect:(CGRect)rect;
+ (NSValue *)valueWithSize:(CGSize)size;
@property (nonatomic, readonly) CGPoint pointValue;
@end
#endif
#import <Metal/Metal.h>
#include <simd/simd.h>

#import "include/IPRLayer.h"
#import "include/IPRColor.h"
#import "include/IPRLayerContent.h"
#import "include/IPRLayerRenderer.h"
#import "include/IPRRenderOutput.h"
#import "include/IPRFilter.h"
#import "include/IPRSDFLayer.h"
#include "Support/ImageComparison.h"

NS_ASSUME_NONNULL_BEGIN

static inline IPRColor IPRTestColor(simd_float4 value) {
    return IPRColorMake(value.x, value.y, value.z, value.w);
}



typedef NS_ENUM(NSUInteger, IPRTestImagePattern) {
    IPRTestImageHalves,
    IPRTestImageChecker,
    IPRTestImageGradient,
    /// Blue holds the column and green the row, one 8-bit level per texel (at most 256 x 256): drawn one
    /// texel per pixel, bilinear reads of it recover sampling positions exactly.
    IPRTestImageCoordinates,
};
/// Synthetic, opaque BGRA image; caller releases the returned CGImage.
CGImageRef IPRCreateTestImage(size_t width, size_t height, IPRTestImagePattern pattern,
                             size_t checkerCell = 1) CF_RETURNS_RETAINED;

/// Render output that draws into a CPU-readable texture and exposes pixel readback.
@interface IPRTestOutput : NSObject <IPRRenderOutput>

/// The texture produced by the most recent frame.
@property (nonatomic, readonly, nullable) id<MTLTexture> texture;

/// Pixel format of the presentation texture. Default: BGRA8Unorm.
@property (nonatomic, assign) MTLPixelFormat pixelFormat;

/// Usage of the presentation texture. Default: RenderTarget | ShaderRead. Drop ShaderRead to make
/// the renderer take its full-frame path for backdrops.
@property (nonatomic, assign) MTLTextureUsage textureUsage;

/// Number of frames rendered through this output.
@property (nonatomic, readonly) NSUInteger frameCount;

/// Returns the pixel at (x, y) as straight RGBA in [0, 1] as stored (premultiplied for color targets).
- (simd_float4)pixelAtX:(NSUInteger)x y:(NSUInteger)y;

/// Copies the whole texture into `data` (row-major, texture pixel format).
- (NSData *)readback;

@end

/// A filter that returns its input unchanged and remembers what it saw (input, sources, size).
@interface IPRIdentityFilter : NSObject <IPRFilter>
@property (nonatomic, readonly) NSUInteger applyCount;
/// The most recent `inputs.result` (texture / encoding / whole content).
@property (nonatomic, readonly, nullable) id<MTLTexture> capturedTexture;
@property (nonatomic, readonly) IPRContentEncoding capturedEncoding;
@property (nonatomic, readonly, nullable) IPRLayerRenderContent *capturedInput;
@property (nonatomic, readonly) CGSize capturedDrawableSize;
/// Declared `sourceLayers` and what `sourceForLayer:` returned for each on the last apply.
@property (nonatomic, copy) NSArray<IPRLayer *> *sourceLayers;
@property (nonatomic, readonly) NSMapTable<IPRLayer *, IPRLayerRenderContent *> *capturedSources;
/// Reported `inputMargin` (points).
@property (nonatomic, assign) CGFloat inputMargin;
/// Reported output growth: `outputBoundsForInputBounds:` returns the input inset by this much on
/// every side (points). 0 declares no growth.
@property (nonatomic, assign) CGFloat outputGrowth;
/// When YES, each apply copies the input's sample region into `inputSnapshot` (the input texture
/// itself may be a live target that changes after the filter ran).
@property (nonatomic, assign) BOOL snapshotsInput;
@property (nonatomic, readonly, nullable) id<MTLTexture> inputSnapshot;
@end

/// Reads back any texture (including private / pooled ones) through a shared staging copy.
@interface IPRTextureReadback : NSObject
- (instancetype)initWithTexture:(id<MTLTexture>)texture device:(id<MTLDevice>)device;
- (instancetype)initWithTexture:(id<MTLTexture>)texture device:(id<MTLDevice>)device mipLevel:(NSUInteger)level;
@property (nonatomic, readonly) NSUInteger width;
@property (nonatomic, readonly) NSUInteger height;
@property (nonatomic, readonly) MTLPixelFormat pixelFormat;
/// Raw channel values as stored (unorm normalised to [0,1]; float as is).
- (simd_float4)pixelAtX:(NSUInteger)x y:(NSUInteger)y;
/// The signed distance at (x, y) of a field texture (`IPRRenderContentKindField`), in the SDF
/// layer's points.
- (double)distanceAtX:(NSUInteger)x y:(NSUInteger)y;
/// The unit gradient at (x, y) of a field texture.
- (simd_double2)gradientAtX:(NSUInteger)x y:(NSUInteger)y;
/// Whether an element wrote the field texel at (x, y).
- (BOOL)isValidAtX:(NSUInteger)x y:(NSUInteger)y;
/// The texels as stored, tightly packed rows.
@property (nonatomic, readonly) NSData *data;
/// The texels for `ipr::testing::compareRaw` and `compareDisplaySpace`, borrowed from `data`.
/// Raises for a format those comparisons do not decode.
- (ipr::testing::ImageView)imageView;
@end

/// An SDF element: a rounded rectangle at `frame` (in its SDF layer's coordinates when it is a
/// direct sublayer) with `cornerRadius` and `cornerCurve`.
IPRSDFElementLayer *IPRMakeSDFElement(CGRect frame, CGFloat cornerRadius, IPRCornerCurve cornerCurve);
/// An SDF element drawing a circle: a square around `center` with circular corners of `radius`.
IPRSDFElementLayer *IPRMakeSDFCircle(CGPoint center, CGFloat radius);

/// Content that fills its slot with one premultiplied color.
@interface IPRSolidColorContent : NSObject <IPRLayerContent>
- (instancetype)initWithPixelSize:(CGSize)pixelSize color:(simd_float4)color;
@property (nonatomic, assign) CGSize pixelSize;
@property (nonatomic, assign) simd_float4 color;
/// When YES, `renderContentToTexture:` returns NO without writing.
@property (nonatomic, assign) BOOL failRendering;
@end

/// Content whose four quadrants have four different colors (TL, TR, BL, BR).
@interface IPRQuadrantContent : NSObject <IPRLayerContent>
- (instancetype)initWithPixelSize:(CGSize)pixelSize
                          topLeft:(simd_float4)tl
                         topRight:(simd_float4)tr
                       bottomLeft:(simd_float4)bl
                      bottomRight:(simd_float4)br;
@end

/// Creates a headless renderer; frames are produced on demand with `-render`.
@interface IPRTestHarness : NSObject
+ (nullable instancetype)harnessWithLayer:(IPRLayer *)layer renderScale:(CGFloat)renderScale;
@property (nonatomic, readonly) id<MTLDevice> device;
@property (nonatomic, readonly) IPRLayerRenderer *renderer;
@property (nonatomic, readonly) IPRTestOutput *output;
/// Requests a redraw and renders one frame synchronously.
- (IPRTestOutput *)render;
@end

/// Renders `layer` into a `format` target twice, once with every composite through the general
/// variant and once with variant selection, clip omission and splits, and compares the readbacks
/// byte for byte. `omittedClips` and `splitEntries` receive the second frame's counts.
ipr::testing::RawComparison IPRCompareCompositeVariants(IPRLayer *layer, CGFloat renderScale, MTLPixelFormat format,
    uint64_t *_Nullable omittedClips = nullptr, uint64_t *_Nullable splitEntries = nullptr);

/// Convenience: XCTSkip when no Metal device is available.
#define IPR_REQUIRE_METAL() \
    do { if (!MTLCreateSystemDefaultDevice()) { XCTSkip(@"No Metal device"); } } while (0)

static inline BOOL IPRPixelEquals(simd_float4 a, simd_float4 b, float tolerance) {
    return fabsf(a.x - b.x) <= tolerance && fabsf(a.y - b.y) <= tolerance &&
           fabsf(a.z - b.z) <= tolerance && fabsf(a.w - b.w) <= tolerance;
}

#define IPRAssertPixel(output, px, py, expected, tol) \
    do { \
        simd_float4 _actual = [(output) pixelAtX:(px) y:(py)]; \
        simd_float4 _expected = (expected); \
        XCTAssertTrue(IPRPixelEquals(_actual, _expected, (tol)), \
            @"pixel (%lu, %lu) = (%.3f, %.3f, %.3f, %.3f), expected (%.3f, %.3f, %.3f, %.3f)", \
            (unsigned long)(px), (unsigned long)(py), _actual.x, _actual.y, _actual.z, _actual.w, \
            _expected.x, _expected.y, _expected.z, _expected.w); \
    } while (0)

static const simd_float4 IPRClear = { 0, 0, 0, 0 };
static const simd_float4 IPRRed = { 1, 0, 0, 1 };
static const simd_float4 IPRGreen = { 0, 1, 0, 1 };
static const simd_float4 IPRBlue = { 0, 0, 1, 1 };
static const simd_float4 IPRWhite = { 1, 1, 1, 1 };

NS_ASSUME_NONNULL_END
