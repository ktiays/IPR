//
//  Created by ktiays on 2026/9/5.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "PlatformTests/IPRTestSupport.h"
#import <objc/runtime.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#import "Bridge/Contents/IPRLayerContent+Private.h"
#import "Bridge/IPRLayerRenderer+Private.h"
#import "Bridge/IPRRenderContext+Private.h"
#include "Metal/LayerRenderer.h"
#include "Rendering/SceneSnapshot.h"

/// Fails every test during which scene verification (`IPR_SCENE_VERIFY=1`) found a difference
/// between the incremental scene preparation and a full walk: `-[XCTestCase invokeTest]` checks
/// the process's count after the test body, while the test can still record an issue.
@interface IPRSceneVerification : NSObject
@end

@implementation IPRSceneVerification

+ (void)load {
    Method method = class_getInstanceMethod([XCTestCase class], @selector(invokeTest));
    using InvokeTest = void (*)(id, SEL);
    const auto original = reinterpret_cast<InvokeTest>(method_getImplementation(method));
    method_setImplementation(method, imp_implementationWithBlock(^(XCTestCase *testCase) {
        const uint64_t before = ipr::rendering::sceneVerificationFailures();
        original(testCase, @selector(invokeTest));
        const uint64_t failures = ipr::rendering::sceneVerificationFailures() - before;
        if (failures != 0) {
            XCTIssue *issue = [[XCTIssue alloc] initWithType:XCTIssueTypeAssertionFailure
                compactDescription:[NSString stringWithFormat:@"scene verification found %llu differences from a full walk", (unsigned long long)failures]];
            [testCase recordIssue:issue];
        }
    }));
}

@end

CGImageRef IPRCreateTestImage(size_t width, size_t height, IPRTestImagePattern pattern, size_t checkerCell) {
    std::vector<uint8_t> bytes(width * height * 4);
    for (size_t y = 0; y < height; ++y) for (size_t x = 0; x < width; ++x) {
        uint8_t *p = bytes.data() + (y * width + x) * 4;
        if (pattern == IPRTestImageHalves) {
            bool left = x * 2 < width;
            p[0] = left ? 0 : 255; p[1] = 0; p[2] = left ? 255 : 0;
        } else if (pattern == IPRTestImageChecker) {
            p[0] = p[1] = p[2] = (((x / checkerCell) + (y / checkerCell)) & 1) ? 255 : 0;
        } else if (pattern == IPRTestImageCoordinates) {
            p[0] = uint8_t(x); p[1] = uint8_t(y); p[2] = 127;
        } else {
            p[0] = x * 255 / (width - 1); p[1] = y * 255 / (height - 1); p[2] = 127;
        }
        p[3] = 255;
    }
    CGColorSpaceRef space = CGColorSpaceCreateDeviceRGB();
    CGContextRef ctx = CGBitmapContextCreate(bytes.data(), width, height, 8, width * 4, space,
        kCGBitmapByteOrder32Little | (CGBitmapInfo)kCGImageAlphaPremultipliedFirst);
    CGImageRef image = ctx ? CGBitmapContextCreateImage(ctx) : nil;
    if (ctx) CGContextRelease(ctx);
    CGColorSpaceRelease(space);
    return image;
}

// MARK: - Pixel decoding

static simd_float4 IPRDecodePixel(const uint8_t *p, MTLPixelFormat format) {
    switch (format) {
        case MTLPixelFormatBGRA8Unorm:
            return simd_make_float4(p[2] / 255.0f, p[1] / 255.0f, p[0] / 255.0f, p[3] / 255.0f);
        case MTLPixelFormatRGBA8Unorm:
            return simd_make_float4(p[0] / 255.0f, p[1] / 255.0f, p[2] / 255.0f, p[3] / 255.0f);
        case MTLPixelFormatRGBA16Unorm: {
            const uint16_t *q = reinterpret_cast<const uint16_t *>(p);
            return simd_make_float4(q[0] / 65535.0f, q[1] / 65535.0f, q[2] / 65535.0f, q[3] / 65535.0f);
        }
        case MTLPixelFormatRGBA16Float: {
            const _Float16 *q = reinterpret_cast<const _Float16 *>(p);
            return simd_make_float4(q[0], q[1], q[2], q[3]);
        }
        case MTLPixelFormatRGBA32Float: {
            const float *q = reinterpret_cast<const float *>(p);
            return simd_make_float4(q[0], q[1], q[2], q[3]);
        }
        case MTLPixelFormatRGB10A2Unorm: {
            uint32_t word = 0;
            std::memcpy(&word, p, sizeof(word));
            return simd_make_float4(
                (word & 1023) / 1023.0f, ((word >> 10) & 1023) / 1023.0f, ((word >> 20) & 1023) / 1023.0f, (word >> 30) / 3.0f
            );
        }
        default:
            return simd_make_float4(NAN, NAN, NAN, NAN);
    }
}

static NSUInteger IPRBytesPerPixel(MTLPixelFormat format) {
    switch (format) {
        case MTLPixelFormatBGRA8Unorm:
        case MTLPixelFormatRGBA8Unorm:
        case MTLPixelFormatRGB10A2Unorm:
            return 4;
        case MTLPixelFormatRGBA16Unorm:
        case MTLPixelFormatRGBA16Float:
            return 8;
        case MTLPixelFormatRGBA32Float:
            return 16;
        default:
            return 0;
    }
}

// MARK: - IPRTestOutput

@implementation IPRTestOutput {
    id<MTLTexture> _texture;
    NSData *_cachedReadback;
}

- (instancetype)init {
    self = [super init];
    if (self) {
        _pixelFormat = MTLPixelFormatBGRA8Unorm;
    }
    return self;
}

- (id<MTLTexture>)texture {
    return _texture;
}

- (void)renderInContext:(IPRRenderContext *)renderContext drawActions:(void (NS_NOESCAPE ^)(id<MTLTexture>))drawingActions {
    CGSize drawableSize = renderContext.drawableSize;
    NSUInteger width = (NSUInteger)drawableSize.width;
    NSUInteger height = (NSUInteger)drawableSize.height;
    if (width == 0 || height == 0) {
        return;
    }

    id<MTLDevice> device = renderContext.device;
    const MTLTextureUsage usage = _textureUsage ?: (MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead);
    if (!_texture || _texture.width != width || _texture.height != height || _texture.pixelFormat != _pixelFormat || _texture.usage != usage) {
        MTLTextureDescriptor *descriptor = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:_pixelFormat
                                                                                              width:width
                                                                                             height:height
                                                                                          mipmapped:NO];
        descriptor.usage = usage;
        #if TARGET_OS_OSX
        descriptor.storageMode = device.hasUnifiedMemory ? MTLStorageModeShared : MTLStorageModeManaged;
        #else
        descriptor.storageMode = MTLStorageModeShared;
        #endif
        _texture = [device newTextureWithDescriptor:descriptor];
    }

    drawingActions(_texture);
    _frameCount += 1;
    _cachedReadback = nil;

    #if TARGET_OS_OSX
    if (_texture.storageMode == MTLStorageModeManaged) {
        id<MTLCommandBuffer> commandBuffer = [renderContext.commandQueue commandBuffer];
        id<MTLBlitCommandEncoder> blit = [commandBuffer blitCommandEncoder];
        [blit synchronizeResource:_texture];
        [blit endEncoding];
        [commandBuffer commit];
        [commandBuffer waitUntilCompleted];
    }
    #endif
}

- (NSData *)readback {
    if (_cachedReadback) {
        return _cachedReadback;
    }
    if (!_texture) {
        return [NSData data];
    }
    NSUInteger bpp = IPRBytesPerPixel(_texture.pixelFormat);
    NSUInteger bytesPerRow = _texture.width * bpp;
    NSMutableData *data = [NSMutableData dataWithLength:bytesPerRow * _texture.height];
    [_texture getBytes:data.mutableBytes
           bytesPerRow:bytesPerRow
            fromRegion:MTLRegionMake2D(0, 0, _texture.width, _texture.height)
           mipmapLevel:0];
    _cachedReadback = data;
    return data;
}

- (simd_float4)pixelAtX:(NSUInteger)x y:(NSUInteger)y {
    if (!_texture || x >= _texture.width || y >= _texture.height) {
        return simd_make_float4(NAN, NAN, NAN, NAN);
    }
    NSData *data = [self readback];
    NSUInteger bpp = IPRBytesPerPixel(_texture.pixelFormat);
    const uint8_t *bytes = static_cast<const uint8_t *>(data.bytes);
    return IPRDecodePixel(bytes + (y * _texture.width + x) * bpp, _texture.pixelFormat);
}

@end

// MARK: - IPRIdentityFilter

@implementation IPRIdentityFilter

- (instancetype)init {
    self = [super init];
    if (self) {
        _sourceLayers = @[];
        _capturedSources = [NSMapTable mapTableWithKeyOptions:NSPointerFunctionsObjectPointerPersonality | NSPointerFunctionsStrongMemory
                                                 valueOptions:NSPointerFunctionsStrongMemory];
    }
    return self;
}

- (nullable IPRFilterOutput *)applyWithInputs:(IPRFilterInputs *)inputs context:(IPRRenderContext *)context {
    _applyCount += 1;
    _capturedInput = inputs.result;
    _capturedTexture = inputs.result.texture;
    _capturedEncoding = inputs.result.encoding;
    _capturedDrawableSize = context.drawableSize;
    [_capturedSources removeAllObjects];
    for (IPRLayer *layer in _sourceLayers) {
        IPRLayerRenderContent *source = [inputs sourceForLayer:layer];
        if (source) [_capturedSources setObject:source forKey:layer];
    }
    _inputSnapshot = nil;
    id<MTLTexture> input = inputs.result.texture;
    if (_snapshotsInput && input && context.currentCommandBuffer) {
        const CGRect sample = inputs.result.sampleRect;
        const NSUInteger x = (NSUInteger)llround(CGRectGetMinX(sample) * input.width);
        const NSUInteger y = (NSUInteger)llround(CGRectGetMinY(sample) * input.height);
        const NSUInteger w = (NSUInteger)llround(sample.size.width * input.width);
        const NSUInteger h = (NSUInteger)llround(sample.size.height * input.height);
        if (w > 0 && h > 0) {
            MTLTextureDescriptor *descriptor = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:input.pixelFormat width:w height:h mipmapped:NO];
            descriptor.usage = MTLTextureUsageShaderRead;
            descriptor.storageMode = MTLStorageModePrivate;
            id<MTLTexture> snapshot = [context.device newTextureWithDescriptor:descriptor];
            id<MTLBlitCommandEncoder> blit = [context.currentCommandBuffer blitCommandEncoder];
            [blit copyFromTexture:input sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(x, y, 0) sourceSize:MTLSizeMake(w, h, 1)
                        toTexture:snapshot destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0, 0, 0)];
            [blit endEncoding];
            _inputSnapshot = snapshot;
        }
    }
    return [IPRFilterOutput outputWithTexture:inputs.result.texture encoding:inputs.result.encoding];
}

- (CGRect)outputBoundsForInputBounds:(CGRect)inputBounds {
    return CGRectInset(inputBounds, -_outputGrowth, -_outputGrowth);
}


@end

// MARK: - IPRTextureReadback

@implementation IPRTextureReadback {
    NSData *_data;
}

- (instancetype)initWithTexture:(id<MTLTexture>)texture device:(id<MTLDevice>)device {
    return [self initWithTexture:texture device:device mipLevel:0];
}

- (instancetype)initWithTexture:(id<MTLTexture>)texture device:(id<MTLDevice>)device mipLevel:(NSUInteger)level {
    self = [super init];
    if (self) {
        _width = MAX((NSUInteger)1, texture.width >> level);
        _height = MAX((NSUInteger)1, texture.height >> level);
        _pixelFormat = texture.pixelFormat;

        MTLTextureDescriptor *descriptor = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:_pixelFormat width:_width height:_height mipmapped:NO];
        descriptor.usage = MTLTextureUsageShaderRead;
        #if TARGET_OS_OSX
        descriptor.storageMode = device.hasUnifiedMemory ? MTLStorageModeShared : MTLStorageModeManaged;
        #else
        descriptor.storageMode = MTLStorageModeShared;
        #endif
        id<MTLTexture> staging = [device newTextureWithDescriptor:descriptor];

        id<MTLCommandQueue> queue = [device newCommandQueue];
        id<MTLCommandBuffer> commandBuffer = [queue commandBuffer];
        id<MTLBlitCommandEncoder> blit = [commandBuffer blitCommandEncoder];
        [blit copyFromTexture:texture sourceSlice:0 sourceLevel:level sourceOrigin:MTLOriginMake(0, 0, 0)
                   sourceSize:MTLSizeMake(_width, _height, 1)
                    toTexture:staging destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0, 0, 0)];
        #if TARGET_OS_OSX
        if (staging.storageMode == MTLStorageModeManaged) {
            [blit synchronizeResource:staging];
        }
        #endif
        [blit endEncoding];
        [commandBuffer commit];
        [commandBuffer waitUntilCompleted];

        NSUInteger bpp = IPRBytesPerPixel(_pixelFormat);
        NSMutableData *data = [NSMutableData dataWithLength:_width * _height * bpp];
        [staging getBytes:data.mutableBytes bytesPerRow:_width * bpp fromRegion:MTLRegionMake2D(0, 0, _width, _height) mipmapLevel:0];
        _data = data;
    }
    return self;
}

- (NSData *)data {
    return _data;
}

- (ipr::testing::ImageView)imageView {
    ipr::testing::ImageFormat format = ipr::testing::ImageFormat::rgba8Unorm;
    switch (_pixelFormat) {
        case MTLPixelFormatRGBA8Unorm:
            format = ipr::testing::ImageFormat::rgba8Unorm;
            break;
        case MTLPixelFormatBGRA8Unorm:
            format = ipr::testing::ImageFormat::bgra8Unorm;
            break;
        case MTLPixelFormatRGBA16Unorm:
            format = ipr::testing::ImageFormat::rgba16Unorm;
            break;
        case MTLPixelFormatRGBA16Float:
            format = ipr::testing::ImageFormat::rgba16Float;
            break;
        case MTLPixelFormatRGBA32Float:
            format = ipr::testing::ImageFormat::rgba32Float;
            break;
        default:
            [NSException raise:NSInvalidArgumentException format:@"No image comparison for pixel format %lu", (unsigned long)_pixelFormat];
    }
    return {_data.bytes, _width, _height, 0, format};
}

- (simd_float4)pixelAtX:(NSUInteger)x y:(NSUInteger)y {
    if (x >= _width || y >= _height) {
        return simd_make_float4(NAN, NAN, NAN, NAN);
    }
    NSUInteger bpp = IPRBytesPerPixel(_pixelFormat);
    return IPRDecodePixel(static_cast<const uint8_t *>(_data.bytes) + (y * _width + x) * bpp, _pixelFormat);
}

- (double)distanceAtX:(NSUInteger)x y:(NSUInteger)y {
    return [self pixelAtX:x y:y].x;
}

- (simd_double2)gradientAtX:(NSUInteger)x y:(NSUInteger)y {
    simd_float4 p = [self pixelAtX:x y:y];
    return simd_make_double2(p.y, p.z);
}

- (BOOL)isValidAtX:(NSUInteger)x y:(NSUInteger)y {
    return [self pixelAtX:x y:y].w >= 0.5f;
}

@end

// MARK: - CPU-generated BGRA8 content helper

static BOOL IPRUploadBGRA8(const std::vector<uint8_t> &bytes,
                           NSUInteger width,
                           NSUInteger height,
                           id<MTLTexture> texture,
                           CGRect atlasRect,
                           IPRRenderContext *context) {
    id<MTLTexture> tempTexture = [context acquireTemporaryTextureWithWidth:width
                                                                    height:height
                                                               pixelFormat:MTLPixelFormatBGRA8Unorm
                                                                     usage:MTLTextureUsageShaderRead];
    if (!tempTexture) {
        return NO;
    }
    [tempTexture replaceRegion:MTLRegionMake2D(0, 0, width, height)
                   mipmapLevel:0
                     withBytes:bytes.data()
                   bytesPerRow:width * 4];

    id<MTLCommandBuffer> commandBuffer = context.currentCommandBuffer;
    id<MTLBlitCommandEncoder> blit = [commandBuffer blitCommandEncoder];
    [blit copyFromTexture:tempTexture
              sourceSlice:0
              sourceLevel:0
             sourceOrigin:MTLOriginMake(0, 0, 0)
               sourceSize:MTLSizeMake(width, height, 1)
                toTexture:texture
         destinationSlice:0
         destinationLevel:0
        destinationOrigin:MTLOriginMake((NSUInteger)atlasRect.origin.x, (NSUInteger)atlasRect.origin.y, 0)];
    [blit endEncoding];
    return YES;
}

static inline void IPRWriteBGRA8(uint8_t *p, simd_float4 color) {
    p[0] = (uint8_t)lrintf(color.z * 255.0f);
    p[1] = (uint8_t)lrintf(color.y * 255.0f);
    p[2] = (uint8_t)lrintf(color.x * 255.0f);
    p[3] = (uint8_t)lrintf(color.w * 255.0f);
}

// MARK: - IPRSolidColorContent

@implementation IPRSolidColorContent

- (instancetype)initWithPixelSize:(CGSize)pixelSize color:(simd_float4)color {
    self = [super init];
    if (self) {
        _pixelSize = pixelSize;
        _color = color;
    }
    return self;
}

- (CGSize)contentSizeForRenderScale:(CGFloat)renderScale {
    if (_pixelSize.width <= 0 || _pixelSize.height <= 0) {
        return IPRLayerContentEmptyContentSize;
    }
    return _pixelSize;
}

- (BOOL)renderContentToTexture:(id<MTLTexture>)texture atlasRect:(CGRect)atlasRect inContext:(IPRRenderContext *)context {
    if (_failRendering) {
        return NO;
    }
    NSUInteger width = (NSUInteger)_pixelSize.width;
    NSUInteger height = (NSUInteger)_pixelSize.height;
    std::vector<uint8_t> bytes(width * height * 4);
    for (NSUInteger i = 0; i < width * height; ++i) {
        IPRWriteBGRA8(bytes.data() + i * 4, _color);
    }
    return IPRUploadBGRA8(bytes, width, height, texture, atlasRect, context);
}

@end

// MARK: - IPRQuadrantContent

@implementation IPRQuadrantContent {
    CGSize _pixelSize;
    simd_float4 _colors[4];
}

- (instancetype)initWithPixelSize:(CGSize)pixelSize
                          topLeft:(simd_float4)tl
                         topRight:(simd_float4)tr
                       bottomLeft:(simd_float4)bl
                      bottomRight:(simd_float4)br {
    self = [super init];
    if (self) {
        _pixelSize = pixelSize;
        _colors[0] = tl;
        _colors[1] = tr;
        _colors[2] = bl;
        _colors[3] = br;
    }
    return self;
}

- (CGSize)contentSizeForRenderScale:(CGFloat)renderScale {
    return _pixelSize;
}

- (BOOL)renderContentToTexture:(id<MTLTexture>)texture atlasRect:(CGRect)atlasRect inContext:(IPRRenderContext *)context {
    NSUInteger width = (NSUInteger)_pixelSize.width;
    NSUInteger height = (NSUInteger)_pixelSize.height;
    std::vector<uint8_t> bytes(width * height * 4);
    for (NSUInteger y = 0; y < height; ++y) {
        for (NSUInteger x = 0; x < width; ++x) {
            NSUInteger quadrant = (y * 2 >= height ? 2 : 0) + (x * 2 >= width ? 1 : 0);
            IPRWriteBGRA8(bytes.data() + (y * width + x) * 4, _colors[quadrant]);
        }
    }
    return IPRUploadBGRA8(bytes, width, height, texture, atlasRect, context);
}

@end

// MARK: - SDF elements

IPRSDFElementLayer *IPRMakeSDFElement(CGRect frame, CGFloat cornerRadius, IPRCornerCurve cornerCurve) {
    IPRSDFElementLayer *element = [IPRSDFElementLayer new];
    element.frame = frame;
    element.cornerRadius = cornerRadius;
    element.cornerCurve = cornerCurve;
    return element;
}

IPRSDFElementLayer *IPRMakeSDFCircle(CGPoint center, CGFloat radius) {
    return IPRMakeSDFElement(CGRectMake(center.x - radius, center.y - radius, 2 * radius, 2 * radius), radius,
        IPRCornerCurveCircular);
}

#if !TARGET_OS_OSX
@implementation NSValue (IPRTestGeometry)
+ (NSValue *)valueWithPoint:(CGPoint)point {
    return [NSValue valueWithBytes:&point objCType:@encode(CGPoint)];
}

+ (NSValue *)valueWithRect:(CGRect)rect {
    return [NSValue valueWithBytes:&rect objCType:@encode(CGRect)];
}

+ (NSValue *)valueWithSize:(CGSize)size {
    return [NSValue valueWithBytes:&size objCType:@encode(CGSize)];
}

- (CGPoint)pointValue {
    CGPoint point = CGPointZero;
    [self getValue:&point size:sizeof(point)];
    return point;
}
@end
#endif

// MARK: - Frame digest log

// `IPR_TEST_DIGEST_LOG=<path>`: every frame a harness renders appends the test's name, the frame's index
// within the test and a 64-bit FNV-1a hash of the output texture's bytes to <path>, allowing
// pixel-preserving refactors to compare two logs directly.
@interface IPRDigestTestObserver : NSObject <XCTestObservation>
@property (nonatomic, copy) NSString *testName;
@property (nonatomic) NSUInteger frameIndex;
@end

@implementation IPRDigestTestObserver
- (void)testCaseWillStart:(XCTestCase *)testCase {
    self.testName = testCase.name;
    self.frameIndex = 0;
}
@end

namespace {

IPRDigestTestObserver *IPRDigestObserver() {
    static IPRDigestTestObserver *observer = nil;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        if (std::getenv("IPR_TEST_DIGEST_LOG")) {
            observer = [IPRDigestTestObserver new];
            [[XCTestObservationCenter sharedTestObservationCenter] addTestObserver:observer];
        }
    });
    return observer;
}

void IPRAppendFrameDigest(id<MTLTexture> texture, id<MTLDevice> device) {
    IPRDigestTestObserver *observer = IPRDigestObserver();
    const char *path = std::getenv("IPR_TEST_DIGEST_LOG");
    if (!observer || !path || !texture) {
        return;
    }
    const NSUInteger bytesPerPixel = texture.pixelFormat == MTLPixelFormatRGBA16Unorm || texture.pixelFormat == MTLPixelFormatRGBA16Float
        ? 8
        : (texture.pixelFormat == MTLPixelFormatRGBA32Float ? 16 : 4);
    const NSUInteger rowBytes = texture.width * bytesPerPixel;
    id<MTLBuffer> buffer = [device newBufferWithLength:rowBytes * texture.height options:MTLResourceStorageModeShared];
    id<MTLCommandQueue> queue = [device newCommandQueue];
    id<MTLCommandBuffer> commands = [queue commandBuffer];
    id<MTLBlitCommandEncoder> blit = [commands blitCommandEncoder];
    [blit copyFromTexture:texture sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0)
               sourceSize:MTLSizeMake(texture.width, texture.height, 1) toBuffer:buffer destinationOffset:0
      destinationBytesPerRow:rowBytes destinationBytesPerImage:rowBytes * texture.height];
    [blit endEncoding];
    [commands commit];
    [commands waitUntilCompleted];
    uint64_t hash = 0xcbf29ce484222325ull;
    const uint8_t *bytes = static_cast<const uint8_t *>(buffer.contents);
    for (NSUInteger index = 0; index < buffer.length; ++index) {
        hash = (hash ^ bytes[index]) * 0x100000001b3ull;
    }
    FILE *file = std::fopen(path, "a");
    if (file) {
        std::fprintf(file, "%s %lu %016llx\n", observer.testName.UTF8String, (unsigned long)observer.frameIndex,
            (unsigned long long)hash);
        std::fclose(file);
    }
    observer.frameIndex += 1;
}

} // namespace

// MARK: - IPRTestHarness

@implementation IPRTestHarness

+ (nullable instancetype)harnessWithLayer:(IPRLayer *)layer renderScale:(CGFloat)renderScale {
    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    if (!device) {
        return nil;
    }
    IPRTestHarness *harness = [[IPRTestHarness alloc] init];
    harness->_device = device;
    harness->_renderer = [[IPRLayerRenderer alloc] initWithDevice:device];
    // Tests read pixels back right after a frame.
    harness->_renderer.waitsForCompletion = YES;
    harness->_output = [[IPRTestOutput alloc] init];
    harness->_renderer.renderScale = renderScale;
    harness->_renderer.layer = layer;
    harness->_renderer.output = harness->_output;
    return harness;
}

- (IPRTestOutput *)render {
    [_renderer setNeedsRedraw];
    [_renderer renderIfNeeded];
    IPRAppendFrameDigest(_output.texture, _device);
    if (ipr::metal::attachmentVerificationRequested() && [_renderer _cppRenderer].attachmentViolationCount() > 0) {
        @throw [NSException exceptionWithName:NSInternalInconsistencyException
                                       reason:@"attachment verification: a discarded or memoryless attachment was read"
                                     userInfo:nil];
    }
    if (ipr::metal::attachmentVerificationRequested() && [_renderer _cppRenderer].taskRecorder().invalidBlitStepCount() > 0) {
        @throw [NSException exceptionWithName:NSInternalInconsistencyException
                                       reason:@"attachment verification: a blit step names a region outside its surfaces"
                                     userInfo:nil];
    }
    if (ipr::metal::attachmentVerificationRequested() && [_renderer _cppRenderer].taskRecorder().invalidDrawStepCount() > 0) {
        @throw [NSException exceptionWithName:NSInternalInconsistencyException
                                       reason:@"attachment verification: a draw operation's steps do not match its draws"
                                     userInfo:nil];
    }
    if (ipr::metal::attachmentVerificationRequested() && [_renderer _cppRenderer].undeclaredTaskAccessCount() > 0) {
        @throw [NSException exceptionWithName:NSInternalInconsistencyException
                                       reason:@"attachment verification: a task read or wrote a texture it did not declare"
                                     userInfo:nil];
    }
    return _output;
}

@end

ipr::testing::RawComparison IPRCompareCompositeVariants(IPRLayer *layer, CGFloat renderScale, MTLPixelFormat format,
    uint64_t *omittedClips, uint64_t *splitEntries) {
    IPRTextureReadback *readbacks[2] = {nil, nil};
    for (int variants = 0; variants < 2; ++variants) {
        IPRTestHarness *harness = [IPRTestHarness harnessWithLayer:layer renderScale:renderScale];
        if (!harness) {
            return {};
        }
        harness.output.pixelFormat = format;
        [harness.renderer _setRecordsFrameMetrics:YES];
        [harness.renderer _setRasterCacheEnabled:NO];
        [harness.renderer _cppRenderer].setCompositeVariantsEnabled(variants != 0);
        id<MTLTexture> texture = [harness render].texture;
        readbacks[variants] = [[IPRTextureReadback alloc] initWithTexture:texture device:harness.device];
        if (variants) {
            const auto metrics = [harness.renderer _lastFrameMetrics];
            if (omittedClips) {
                *omittedClips = metrics.compositeOmittedClips;
            }
            if (splitEntries) {
                *splitEntries = metrics.compositeSplitEntries;
            }
        }
    }
    return ipr::testing::compareRaw(readbacks[1].imageView, readbacks[0].imageView);
}
