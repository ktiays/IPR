//
//  Created by ktiays on 2026/9/27.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Scene/InterpolatedContent.h"
#include "Scene/ShapeContent.h"
#include "Scene/ShapeLayer.h"
#include <array>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <vector>

#include "Support/TestSupport.h"
using iprtest::require;

namespace {
// A uniformly colored premultiplied BGRA image.
class SolidSource final : public ipr::ImageSource {
public:
    SolidSource(ipr::Size size, std::array<uint8_t, 4> bgra) : size_(size), bgra_(bgra) {}
    ipr::Size pixelSize() const override { return size_; }
    bool rasterize(size_t width, size_t height, ipr::Size, std::vector<uint8_t> &pixels) const override {
        pixels.resize(width * height * 4);
        for (size_t index = 0; index < width * height; ++index) {
            std::copy(bgra_.begin(), bgra_.end(), pixels.begin() + index * 4);
        }
        return true;
    }

private:
    ipr::Size size_;
    std::array<uint8_t, 4> bgra_;
};

// A horizontal ramp: the left pixel column is black and opaque, the right one white and opaque.
class RampSource final : public ipr::ImageSource {
public:
    explicit RampSource(size_t width) : width_(width) {}
    ipr::Size pixelSize() const override { return {double(width_), 1}; }
    bool rasterize(size_t width, size_t height, ipr::Size, std::vector<uint8_t> &pixels) const override {
        pixels.resize(width * height * 4);
        for (size_t y = 0; y < height; ++y) {
            for (size_t x = 0; x < width; ++x) {
                const auto value = static_cast<uint8_t>(x * 255 / (width_ - 1));
                uint8_t *pixel = pixels.data() + (y * width + x) * 4;
                pixel[0] = pixel[1] = pixel[2] = value;
                pixel[3] = 255;
            }
        }
        return true;
    }

private:
    size_t width_;
};

std::shared_ptr<ipr::ImageContent> image(std::shared_ptr<ipr::ImageSource> source, double scale = 3) {
    auto content = std::make_shared<ipr::ImageContent>(std::move(source));
    content->setScale(scale);
    return content;
}

std::vector<uint8_t> pixels(const std::shared_ptr<ipr::LayerContent> &content) {
    auto image = std::dynamic_pointer_cast<ipr::ImageContent>(content);
    require(image != nullptr, "an interpolation of images is an image");
    const auto size = image->rasterSize(1);
    std::vector<uint8_t> result;
    require(image->copyPixels(size_t(size.width), size_t(size.height), result), "the interpolation rasterizes");
    return result;
}
} // namespace

int main() {
    try {
        const auto from = image(std::make_shared<SolidSource>(ipr::Size{4, 2}, std::array<uint8_t, 4>{0, 0, 200, 200}));
        const auto to = image(std::make_shared<SolidSource>(ipr::Size{6, 3}, std::array<uint8_t, 4>{100, 50, 0, 255}));
        {
            require(ipr::interpolateContents(from, to, 0) == from, "fraction 0 shows the source image");
            require(ipr::interpolateContents(from, to, 0.000001) == from, "a fraction within 1e-5 of 0 shows the source image");
            require(ipr::interpolateContents(from, to, 1) == to, "fraction 1 shows the destination image");
            require(ipr::interpolateContents(nullptr, to, 0.5) == nullptr, "no source image shows nothing");
            require(ipr::interpolateContents(from, nullptr, 0.5) == nullptr, "no destination image shows nothing");
            auto shape = std::make_shared<ipr::ShapeLayer>();
            auto shapeContent = std::make_shared<ipr::ShapeContent>(shape);
            require(ipr::interpolateContents(from, shapeContent, 0.5) == nullptr, "only images mix");
        }
        {
            // The mix takes the destination's raster and scale, and blends premultiplied values
            // linearly: from + (to - from) * fraction.
            const auto half = ipr::interpolateContents(from, to, 0.25);
            const auto content = std::dynamic_pointer_cast<ipr::ImageContent>(half);
            require(content && content->rasterSize(1) == ipr::Size{6, 3}, "the mix has the destination's raster size");
            require(content->scale() == 3, "the mix has the destination's scale");
            const auto values = pixels(half);
            for (size_t index = 0; index < 6 * 3; ++index) {
                const uint8_t *pixel = values.data() + index * 4;
                require(pixel[0] == 25 && pixel[1] == 13 && pixel[2] == 150 && pixel[3] == 214, "premultiplied linear mix");
            }
            require(ipr::interpolationDestination(half) == to, "an interpolation heads to its destination");
            require(ipr::interpolationDestination(to) == to, "an image is its own destination");
        }
        {
            // An interpolation interrupted by another takes part as its destination.
            const auto third = image(std::make_shared<SolidSource>(ipr::Size{6, 3}, std::array<uint8_t, 4>{0, 0, 0, 0}));
            const auto running = ipr::interpolateContents(from, to, 0.5);
            const auto next = ipr::interpolateContents(running, third, 0.5);
            const auto values = pixels(next);
            require(values[0] == 50 && values[1] == 25 && values[2] == 0 && values[3] == 128,
                    "the interrupted interpolation contributes its destination");
            require(ipr::interpolationDestination(next) == third, "the new interpolation heads to the new image");
        }
        {
            // Both images fill one rectangle: the source is resampled bilinearly over the
            // destination's pixels.
            const auto ramp = image(std::make_shared<RampSource>(3), 1);
            const auto wide = image(std::make_shared<SolidSource>(ipr::Size{6, 1}, std::array<uint8_t, 4>{0, 0, 0, 0}), 1);
            const auto values = pixels(ipr::interpolateContents(ramp, wide, 0.5));
            // Pixel centers 0.5...5.5 of six map to 0.25...2.75 of three, sampled from 0...2.
            const std::array<uint8_t, 6> expected{0, 16, 48, 80, 112, 128};
            for (size_t x = 0; x < 6; ++x) {
                require(values[x * 4] == expected[x] && values[x * 4 + 3] == 128, "bilinear resampling of the source image");
            }
        }
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
