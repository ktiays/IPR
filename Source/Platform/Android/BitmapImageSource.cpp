//
//  Created by ktiays on 2026/10/3.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Android/BitmapImageSource.h"
#include <android/bitmap.h>
#include <cmath>
#include <cstring>
#include <limits>

namespace ipr::android {
namespace {

class BitmapImageSource final : public ImageSource {
public:
    BitmapImageSource(size_t width, size_t height, std::vector<uint8_t> pixels, bool opaque)
        : width_(width), height_(height), pixels_(std::move(pixels)), opaque_(opaque) {}
    Size pixelSize() const override { return {double(width_), double(height_)}; }
    bool isOpaque() const override { return opaque_; }
    bool rasterize(size_t width, size_t height, Size size, std::vector<uint8_t> &pixels) const override {
        pixels.clear();
        if (size != pixelSize() || width < width_ || height < height_ ||
            width > std::numeric_limits<size_t>::max() / 4 / height) {
            return false;
        }
        pixels.assign(width * height * 4, 0);
        for (size_t row = 0; row < height_; ++row) {
            std::memcpy(pixels.data() + row * width * 4, pixels_.data() + row * width_ * 4, width_ * 4);
        }
        return true;
    }
    bool rasterizeRegion(Rect region, std::vector<uint8_t> &pixels) const override {
        pixels.clear();
        const double values[] = {region.origin.x, region.origin.y, region.size.width, region.size.height};
        for (double value : values) {
            if (!std::isfinite(value) || value < 0 || value != std::floor(value)) {
                return false;
            }
        }
        if (region.origin.x > width_ || region.origin.y > height_ || region.size.width <= 0 || region.size.height <= 0 ||
            region.size.width > width_ - region.origin.x || region.size.height > height_ - region.origin.y) {
            return false;
        }
        const size_t x = size_t(region.origin.x);
        const size_t y = size_t(region.origin.y);
        const size_t width = size_t(region.size.width);
        const size_t height = size_t(region.size.height);
        pixels.resize(width * height * 4);
        for (size_t row = 0; row < height; ++row) {
            std::memcpy(pixels.data() + row * width * 4, pixels_.data() + ((y + row) * width_ + x) * 4, width * 4);
        }
        return true;
    }
private:
    size_t width_;
    size_t height_;
    std::vector<uint8_t> pixels_;
    bool opaque_;
};

class LocalReference {
public:
    LocalReference(JNIEnv *environment, jobject object) : environment_(environment), object_(object) {}
    ~LocalReference() { environment_->DeleteLocalRef(object_); }
private:
    JNIEnv *environment_;
    jobject object_;
};

} // namespace

std::shared_ptr<const ImageSource> copyBitmapImageSource(JNIEnv *environment, jobject bitmap, DiagnosticGate &gate) {
    const auto fail = [&](const char *message) -> std::shared_ptr<const ImageSource> {
        gate.report(DiagnosticLevel::Error, "AndroidBitmap", message);
        return nullptr;
    };
    if (!environment || !bitmap) {
        return fail("A Bitmap and attached JNI environment are required");
    }
    if (environment->ExceptionCheck()) {
        return nullptr;
    }
    jclass bitmapClass = environment->FindClass("android/graphics/Bitmap");
    LocalReference bitmapClassReference(environment, bitmapClass);
    if (!bitmapClass || !environment->IsInstanceOf(bitmap, bitmapClass)) {
        return fail("Input is not an Android Bitmap");
    }
    const auto booleanProperty = [&](const char *name) {
        if (environment->ExceptionCheck()) {
            return false;
        }
        jmethodID method = environment->GetMethodID(bitmapClass, name, "()Z");
        return method && environment->CallBooleanMethod(bitmap, method) == JNI_TRUE;
    };
    const bool recycled = booleanProperty("isRecycled");
    if (environment->ExceptionCheck()) {
        return nullptr;
    }
    if (recycled) {
        return fail("Cannot capture a recycled Bitmap");
    }
    const bool hasAlpha = booleanProperty("hasAlpha");
    const bool premultiplied = booleanProperty("isPremultiplied");
    if (environment->ExceptionCheck()) {
        return nullptr;
    }
    jmethodID configMethod = environment->GetMethodID(bitmapClass, "getConfig", "()Landroid/graphics/Bitmap$Config;");
    if (!configMethod) {
        return nullptr;
    }
    jobject config = environment->CallObjectMethod(bitmap, configMethod);
    LocalReference configReference(environment, config);
    if (environment->ExceptionCheck()) {
        return nullptr;
    }
    jclass configClass = environment->FindClass("android/graphics/Bitmap$Config");
    LocalReference configClassReference(environment, configClass);
    if (!configClass) {
        return nullptr;
    }
    jfieldID hardwareField = environment->GetStaticFieldID(configClass, "HARDWARE", "Landroid/graphics/Bitmap$Config;");
    if (!hardwareField) {
        return nullptr;
    }
    jobject hardware = environment->GetStaticObjectField(configClass, hardwareField);
    LocalReference hardwareReference(environment, hardware);
    if (environment->ExceptionCheck()) {
        return nullptr;
    }
    if (environment->IsSameObject(config, hardware)) {
        return fail("Unsupported hardware Bitmap; copy to software storage before capture");
    }
    AndroidBitmapInfo info{};
    if (AndroidBitmap_getInfo(environment, bitmap, &info) != ANDROID_BITMAP_RESULT_SUCCESS) {
        return fail("Cannot inspect Bitmap pixels");
    }
    const bool alphaOnly = info.format == ANDROID_BITMAP_FORMAT_A_8;
    // Alpha-only storage has no color space. RGB storage still requires explicit sRGB.
    // Query Java metadata on every supported API level; AndroidBitmapInfo flags require API 30.
    if (!alphaOnly) {
        jmethodID colorSpaceMethod = environment->GetMethodID(bitmapClass, "getColorSpace", "()Landroid/graphics/ColorSpace;");
        if (!colorSpaceMethod) {
            return nullptr;
        }
        jobject colorSpace = environment->CallObjectMethod(bitmap, colorSpaceMethod);
        LocalReference colorSpaceReference(environment, colorSpace);
        if (environment->ExceptionCheck()) {
            return nullptr;
        }
        if (!colorSpace) {
            return fail("Bitmap must have an sRGB color space");
        }
        jclass colorClass = environment->GetObjectClass(colorSpace);
        LocalReference colorClassReference(environment, colorClass);
        if (!colorClass) {
            return nullptr;
        }
        jmethodID isSrgb = environment->GetMethodID(colorClass, "isSrgb", "()Z");
        if (!isSrgb) {
            return nullptr;
        }
        const bool srgb = environment->CallBooleanMethod(colorSpace, isSrgb) == JNI_TRUE;
        if (environment->ExceptionCheck()) {
            return nullptr;
        }
        if (!srgb) {
            return fail("Unsupported Bitmap color space; convert to sRGB before capture");
        }
    }
    const size_t bytesPerPixel = alphaOnly ? 1 : info.format == ANDROID_BITMAP_FORMAT_RGBA_8888 ? 4 : 2;
    if ((!alphaOnly && info.format != ANDROID_BITMAP_FORMAT_RGBA_8888 && info.format != ANDROID_BITMAP_FORMAT_RGB_565) ||
        info.width == 0 || info.height == 0 || size_t(info.width) > std::numeric_limits<size_t>::max() / 4 / info.height ||
        info.stride < size_t(info.width) * bytesPerPixel || size_t(info.stride) > std::numeric_limits<size_t>::max() / info.height) {
        return fail("Unsupported Bitmap format or pixel extent");
    }
    try {
        std::vector<uint8_t> pixels(size_t(info.width) * info.height * 4);
        void *address = nullptr;
        if (AndroidBitmap_lockPixels(environment, bitmap, &address) != ANDROID_BITMAP_RESULT_SUCCESS) {
            return fail("Cannot lock Bitmap pixels; use a software Bitmap");
        }
        if (!address) {
            AndroidBitmap_unlockPixels(environment, bitmap);
            return fail("Bitmap pixel storage is unavailable");
        }
        const bool opaque = !alphaOnly && (info.format == ANDROID_BITMAP_FORMAT_RGB_565 || !hasAlpha);
        for (size_t y = 0; y < info.height; ++y) {
            const auto *row = static_cast<const uint8_t *>(address) + y * info.stride;
            for (size_t x = 0; x < info.width; ++x) {
                uint8_t red, green, blue, alpha;
                if (alphaOnly) {
                    red = 0;
                    green = 0;
                    blue = 0;
                    alpha = row[x];
                } else if (info.format == ANDROID_BITMAP_FORMAT_RGB_565) {
                    uint16_t packed;
                    std::memcpy(&packed, row + x * 2, sizeof(packed));
                    const unsigned r = (packed >> 11) & 31;
                    const unsigned g = (packed >> 5) & 63;
                    const unsigned b = packed & 31;
                    red = (r << 3) | (r >> 2);
                    green = (g << 2) | (g >> 4);
                    blue = (b << 3) | (b >> 2);
                    alpha = 255;
                } else {
                    red = row[x * 4];
                    green = row[x * 4 + 1];
                    blue = row[x * 4 + 2];
                    alpha = opaque ? 255 : row[x * 4 + 3];
                    if (!opaque && !premultiplied) {
                        red = (unsigned(red) * alpha + 127) / 255;
                        green = (unsigned(green) * alpha + 127) / 255;
                        blue = (unsigned(blue) * alpha + 127) / 255;
                    }
                    if (alpha == 0) {
                        red = green = blue = 0;
                    }
                }
                auto *destination = pixels.data() + (y * info.width + x) * 4;
                destination[0] = blue;
                destination[1] = green;
                destination[2] = red;
                destination[3] = alpha;
            }
        }
        if (AndroidBitmap_unlockPixels(environment, bitmap) != ANDROID_BITMAP_RESULT_SUCCESS) {
            return fail("Cannot release Bitmap pixel lock");
        }
        auto result = std::make_shared<BitmapImageSource>(info.width, info.height, std::move(pixels), opaque);
        gate.reset();
        return result;
    } catch (const std::bad_alloc &) {
        return fail("Bitmap snapshot allocation failed");
    }
}

} // namespace ipr::android
