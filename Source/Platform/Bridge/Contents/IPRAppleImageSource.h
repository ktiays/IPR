//
//  Created by ktiays on 2026/11/15.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Scene/ImageContent.h"
#import <CoreGraphics/CoreGraphics.h>
#include <algorithm>
#include <vector>

namespace ipr::bridge {

/// Wraps an immutable `CGImageRef` as a portable `ipr::ImageSource`, rasterizing into top-down premultiplied
/// BGRA8 pixels on demand.
class AppleImageSource final : public ipr::ImageSource {
public:
    explicit AppleImageSource(CGImageRef image) : image_(CGImageRetain(image)) {}
    ~AppleImageSource() override { CGImageRelease(image_); }
    AppleImageSource(const AppleImageSource &) = delete;
    AppleImageSource &operator=(const AppleImageSource &) = delete;

    CGImageRef image() const { return image_; }

    ipr::Size pixelSize() const override {
        return {static_cast<double>(CGImageGetWidth(image_)), static_cast<double>(CGImageGetHeight(image_))};
    }

    bool isOpaque() const override {
        const CGImageAlphaInfo alpha = CGImageGetAlphaInfo(image_);
        return alpha == kCGImageAlphaNone || alpha == kCGImageAlphaNoneSkipFirst || alpha == kCGImageAlphaNoneSkipLast;
    }

    bool rasterize(size_t width, size_t height, ipr::Size contentSize, std::vector<uint8_t> &buffer) const override {
        const size_t bytesPerRow = width * 4;
        buffer.assign(bytesPerRow * height, 0);

        CGColorSpaceRef colorSpace = CGColorSpaceCreateDeviceRGB();
        CGBitmapInfo bitmapInfo = kCGBitmapByteOrder32Little | (CGBitmapInfo)kCGImageAlphaPremultipliedFirst;
        CGContextRef bitmapContext = CGBitmapContextCreate(buffer.data(), width, height, 8, bytesPerRow, colorSpace, bitmapInfo);
        CGColorSpaceRelease(colorSpace);
        if (!bitmapContext) {
            buffer.clear();
            return false;
        }

        CGContextSetShouldAntialias(bitmapContext, false);
        CGContextSetInterpolationQuality(bitmapContext, kCGInterpolationHigh);
        // CGBitmapContext is y-up with bitmap row 0 at the top, and draws an image upright: the
        // image's top edge at the context's top puts image row 0 in bitmap row 0.
        CGContextDrawImage(bitmapContext, CGRectMake(0, (CGFloat)height - contentSize.height, contentSize.width, contentSize.height), image_);
        CGContextRelease(bitmapContext);

        return true;
    }

    /// Draws the whole image moved so that the region lands on a context of the region's size;
    /// only the region is rasterized.
    bool rasterizeRegion(ipr::Rect region, std::vector<uint8_t> &buffer) const override {
        const size_t width = static_cast<size_t>(region.size.width);
        const size_t height = static_cast<size_t>(region.size.height);
        const size_t bytesPerRow = width * 4;
        buffer.assign(bytesPerRow * height, 0);

        CGColorSpaceRef colorSpace = CGColorSpaceCreateDeviceRGB();
        CGBitmapInfo bitmapInfo = kCGBitmapByteOrder32Little | (CGBitmapInfo)kCGImageAlphaPremultipliedFirst;
        CGContextRef bitmapContext = CGBitmapContextCreate(buffer.data(), width, height, 8, bytesPerRow, colorSpace, bitmapInfo);
        CGColorSpaceRelease(colorSpace);
        if (!bitmapContext) {
            buffer.clear();
            return false;
        }

        CGContextSetShouldAntialias(bitmapContext, false);
        CGContextSetInterpolationQuality(bitmapContext, kCGInterpolationHigh);
        // As `rasterize`, moved so that image row `region.y` is bitmap row 0 and image column
        // `region.x` is column 0.
        const CGFloat imageWidth = CGImageGetWidth(image_);
        const CGFloat imageHeight = CGImageGetHeight(image_);
        CGContextDrawImage(bitmapContext, CGRectMake(-region.origin.x, (CGFloat)height - imageHeight + region.origin.y, imageWidth, imageHeight), image_);
        CGContextRelease(bitmapContext);

        return true;
    }

private:
    CGImageRef image_;
};

} // namespace ipr::bridge
