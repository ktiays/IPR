//
//  Created by ktiays on 2026/9/27.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Scene/InterpolatedContent.h"
#include <algorithm>
#include <cmath>

namespace ipr {
namespace {
// An interpolated image and the two images it mixes, so a later interpolation can take part as its
// destination.
class InterpolatedImageContent final : public ImageContent {
public:
    InterpolatedImageContent(std::shared_ptr<const InterpolatedImageSource> source, std::shared_ptr<ImageContent> from,
                             std::shared_ptr<ImageContent> to)
        : ImageContent(std::move(source)), from_(std::move(from)), to_(std::move(to)) {}
    const std::shared_ptr<ImageContent> &to() const { return to_; }

private:
    std::shared_ptr<ImageContent> from_;
    std::shared_ptr<ImageContent> to_;
};

bool validSize(Size size) {
    return size.width > 0 && size.height > 0 && std::isfinite(size.width) && std::isfinite(size.height);
}

// Whole pixels holding an image of `size` pixels; a partial last column or row is rasterized whole.
size_t pixelCount(double size) {
    return static_cast<size_t>(std::ceil(size));
}
} // namespace

InterpolatedImageSource::InterpolatedImageSource(std::shared_ptr<const ImageSource> from, std::shared_ptr<const ImageSource> to,
                                                 double fraction)
    : from_(std::move(from)), to_(std::move(to)), fraction_(std::isfinite(fraction) ? std::clamp(fraction, 0.0, 1.0) : 0) {}

Size InterpolatedImageSource::pixelSize() const {
    return to_ ? to_->pixelSize() : Size{};
}

bool InterpolatedImageSource::rasterize(size_t width, size_t height, Size contentSize, std::vector<uint8_t> &pixels) const {
    if (!from_ || !to_ || !to_->rasterize(width, height, contentSize, pixels) || pixels.size() < width * height * 4) {
        return false;
    }
    const Size fromSize = from_->pixelSize();
    if (!validSize(fromSize) || !validSize(contentSize)) {
        return false;
    }
    const size_t fromWidth = pixelCount(fromSize.width);
    const size_t fromHeight = pixelCount(fromSize.height);
    std::vector<uint8_t> fromPixels;
    if (!from_->rasterize(fromWidth, fromHeight, fromSize, fromPixels) || fromPixels.size() < fromWidth * fromHeight * 4) {
        return false;
    }
    // Both images cover the same rectangle: a pixel of `to` samples `from` bilinearly at the same
    // position of the rectangle, clamped to the pixels `from` covers.
    const double scaleX = fromSize.width / contentSize.width;
    const double scaleY = fromSize.height / contentSize.height;
    const double maxX = std::max(0.0, std::ceil(fromSize.width) - 1);
    const double maxY = std::max(0.0, std::ceil(fromSize.height) - 1);
    const size_t coveredWidth = std::min(width, pixelCount(contentSize.width));
    const size_t coveredHeight = std::min(height, pixelCount(contentSize.height));
    const double fraction = fraction_;
    for (size_t y = 0; y < coveredHeight; ++y) {
        const double sy = std::clamp((static_cast<double>(y) + 0.5) * scaleY - 0.5, 0.0, maxY);
        const size_t y0 = static_cast<size_t>(std::floor(sy));
        const size_t y1 = std::min(y0 + 1, fromHeight - 1);
        const double wy = sy - static_cast<double>(y0);
        for (size_t x = 0; x < coveredWidth; ++x) {
            const double sx = std::clamp((static_cast<double>(x) + 0.5) * scaleX - 0.5, 0.0, maxX);
            const size_t x0 = static_cast<size_t>(std::floor(sx));
            const size_t x1 = std::min(x0 + 1, fromWidth - 1);
            const double wx = sx - static_cast<double>(x0);
            uint8_t *destination = pixels.data() + (y * width + x) * 4;
            for (size_t channel = 0; channel < 4; ++channel) {
                const auto sample = [&](size_t px, size_t py) {
                    return static_cast<double>(fromPixels[(py * fromWidth + px) * 4 + channel]);
                };
                const double top = sample(x0, y0) + (sample(x1, y0) - sample(x0, y0)) * wx;
                const double bottom = sample(x0, y1) + (sample(x1, y1) - sample(x0, y1)) * wx;
                const double source = top + (bottom - top) * wy;
                const double target = destination[channel];
                destination[channel] = static_cast<uint8_t>(std::clamp(std::round(source + (target - source) * fraction), 0.0, 255.0));
            }
        }
    }
    return true;
}

std::shared_ptr<LayerContent> interpolationDestination(const std::shared_ptr<LayerContent> &content) {
    if (const auto interpolated = std::dynamic_pointer_cast<InterpolatedImageContent>(content)) {
        return interpolated->to();
    }
    return content;
}

std::shared_ptr<LayerContent> interpolateContents(
    const std::shared_ptr<LayerContent> &from, const std::shared_ptr<LayerContent> &to, double fraction
) {
    if (!from || !to || !std::isfinite(fraction)) {
        return nullptr;
    }
    if (std::abs(fraction) < 0.00001) {
        return from;
    }
    if (std::abs(fraction - 1) < 0.00001) {
        return to;
    }
    const auto a = std::dynamic_pointer_cast<ImageContent>(interpolationDestination(from));
    const auto b = std::dynamic_pointer_cast<ImageContent>(interpolationDestination(to));
    if (!a || !b || !a->source() || !b->source()) {
        return nullptr;
    }
    auto source = std::make_shared<InterpolatedImageSource>(a->source(), b->source(), fraction);
    auto result = std::make_shared<InterpolatedImageContent>(std::move(source), a, b);
    result->setScale(b->scale());
    return result;
}
} // namespace ipr
