//
//  Created by ktiays on 2026/9/27.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Support/ImageComparison.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <stdexcept>

namespace ipr::testing {

namespace {

float halfToFloat(uint16_t half) {
    const uint32_t sign = (half >> 15) & 1;
    const uint32_t exponent = (half >> 10) & 0x1f;
    const uint32_t mantissa = half & 0x3ff;
    float value = 0;
    if (exponent == 0) {
        value = std::ldexp(static_cast<float>(mantissa), -24);
    } else if (exponent == 31) {
        value = mantissa ? NAN : INFINITY;
    } else {
        value = std::ldexp(static_cast<float>(mantissa | 0x400), static_cast<int>(exponent) - 25);
    }
    return sign ? -value : value;
}

size_t rowBytes(const ImageView &image) {
    return image.bytesPerRow ? image.bytesPerRow : image.width * bytesPerPixel(image.format);
}

const uint8_t *pixelAddress(const ImageView &image, size_t x, size_t y) {
    return static_cast<const uint8_t *>(image.bytes) + y * rowBytes(image) + x * bytesPerPixel(image.format);
}

/// Premultiplied RGBA in stored units, channels reordered to RGBA.
std::array<float, 4> decode(const ImageView &image, size_t x, size_t y) {
    const uint8_t *pixel = pixelAddress(image, x, y);
    std::array<float, 4> value{};
    switch (image.format) {
        case ImageFormat::rgba8Unorm:
            for (size_t channel = 0; channel < 4; ++channel) {
                value[channel] = pixel[channel] / 255.0f;
            }
            break;
        case ImageFormat::bgra8Unorm:
            value = {pixel[2] / 255.0f, pixel[1] / 255.0f, pixel[0] / 255.0f, pixel[3] / 255.0f};
            break;
        case ImageFormat::rgba16Unorm: {
            uint16_t channels[4];
            std::memcpy(channels, pixel, sizeof(channels));
            for (size_t channel = 0; channel < 4; ++channel) {
                value[channel] = channels[channel] / 65535.0f;
            }
            break;
        }
        case ImageFormat::rgba16Float: {
            uint16_t channels[4];
            std::memcpy(channels, pixel, sizeof(channels));
            for (size_t channel = 0; channel < 4; ++channel) {
                value[channel] = halfToFloat(channels[channel]);
            }
            break;
        }
        case ImageFormat::rgba32Float:
            std::memcpy(value.data(), pixel, sizeof(float) * 4);
            break;
    }
    return value;
}

int level(float value) {
    if (!(value > 0)) {
        return 0;
    }
    return static_cast<int>(std::lround(std::min(value, 1.0f) * 255));
}

/// 8-bit SDR RGB of `image` composited over `background` (RGB in [0, 1]).
std::array<int, 3> displayed(const ImageView &image, size_t x, size_t y, const std::array<float, 3> &background) {
    const auto value = decode(image, x, y);
    const float coverage = std::clamp(value[3], 0.0f, 1.0f);
    return {
        level(value[0] + (1 - coverage) * background[0]),
        level(value[1] + (1 - coverage) * background[1]),
        level(value[2] + (1 - coverage) * background[2]),
    };
}

std::array<float, 3> backdropColor(const ImageView *backdrop, size_t x, size_t y) {
    const auto value = decode(*backdrop, x, y);
    return {std::clamp(value[0], 0.0f, 1.0f), std::clamp(value[1], 0.0f, 1.0f), std::clamp(value[2], 0.0f, 1.0f)};
}

/// Absolute errors counted by level, up to the largest possible difference of two signed errors.
class Histogram {
    public:
    void add(int levels) {
        const size_t index = static_cast<size_t>(std::min(std::abs(levels), static_cast<int>(counts_.size()) - 1));
        ++counts_[index];
        ++channels_;
    }

    DisplayError result() const {
        DisplayError error;
        error.channels = channels_;
        size_t cumulative = 0;
        bool percentileFound = false;
        for (size_t index = 0; index < counts_.size(); ++index) {
            if (counts_[index] == 0) {
                continue;
            }
            error.maxLevels = static_cast<int>(index);
            if (index > 1) {
                error.channelsAboveOneLevel += counts_[index];
            }
            cumulative += counts_[index];
            if (!percentileFound && static_cast<double>(cumulative) >= 0.999 * static_cast<double>(channels_)) {
                error.p999Levels = static_cast<int>(index);
                percentileFound = true;
            }
        }
        return error;
    }

    private:
    std::array<size_t, 511> counts_{};
    size_t channels_ = 0;
};

void requireSameShape(const ImageView &actual, const ImageView &expected) {
    if (actual.width != expected.width || actual.height != expected.height) {
        throw std::invalid_argument("Compared images differ in size");
    }
}

DisplayError merge(const DisplayError &first, const DisplayError &second) {
    DisplayError result;
    result.channels = first.channels + second.channels;
    result.maxLevels = std::max(first.maxLevels, second.maxLevels);
    result.p999Levels = std::max(first.p999Levels, second.p999Levels);
    result.channelsAboveOneLevel = first.channelsAboveOneLevel + second.channelsAboveOneLevel;
    return result;
}

} // namespace

size_t bytesPerPixel(ImageFormat format) {
    switch (format) {
        case ImageFormat::rgba8Unorm:
        case ImageFormat::bgra8Unorm:
            return 4;
        case ImageFormat::rgba16Unorm:
        case ImageFormat::rgba16Float:
            return 8;
        case ImageFormat::rgba32Float:
            return 16;
    }
    return 4;
}

RawComparison compareRaw(const ImageView &actual, const ImageView &expected) {
    RawComparison comparison;
    comparison.sameShape =
        actual.width == expected.width && actual.height == expected.height && actual.format == expected.format;
    if (!comparison.sameShape) {
        return comparison;
    }
    const size_t pixelBytes = bytesPerPixel(actual.format);
    for (size_t y = 0; y < actual.height; ++y) {
        for (size_t x = 0; x < actual.width; ++x) {
            if (std::memcmp(pixelAddress(actual, x, y), pixelAddress(expected, x, y), pixelBytes) != 0) {
                if (comparison.differingPixels == 0) {
                    comparison.firstX = x;
                    comparison.firstY = y;
                }
                ++comparison.differingPixels;
            }
        }
    }
    return comparison;
}

DisplayError DisplayComparison::worst() const {
    DisplayError result = merge(overBlack, overWhite);
    if (overBackdrop) {
        result = merge(result, *overBackdrop);
    }
    return result;
}

DisplayComparison compareDisplaySpace(const ImageView &actual, const ImageView &expected, const ImageView *backdrop) {
    requireSameShape(actual, expected);
    if (backdrop) {
        requireSameShape(actual, *backdrop);
    }
    Histogram black;
    Histogram white;
    Histogram behind;
    for (size_t y = 0; y < actual.height; ++y) {
        for (size_t x = 0; x < actual.width; ++x) {
            const auto accumulate = [&](Histogram &histogram, const std::array<float, 3> &background) {
                const auto a = displayed(actual, x, y, background);
                const auto e = displayed(expected, x, y, background);
                for (size_t channel = 0; channel < 3; ++channel) {
                    histogram.add(a[channel] - e[channel]);
                }
            };
            accumulate(black, {0, 0, 0});
            accumulate(white, {1, 1, 1});
            if (backdrop) {
                accumulate(behind, backdropColor(backdrop, x, y));
            }
        }
    }
    DisplayComparison comparison;
    comparison.overBlack = black.result();
    comparison.overWhite = white.result();
    if (backdrop) {
        comparison.overBackdrop = behind.result();
    }
    return comparison;
}

SequenceComparison compareSequence(
    const std::vector<ImageView> &actual,
    const std::vector<ImageView> &expected,
    const ImageView *backdrop
) {
    if (actual.size() != expected.size()) {
        throw std::invalid_argument("Compared sequences differ in length");
    }
    SequenceComparison comparison;
    comparison.frames = actual.size();
    Histogram flicker;
    // The signed error of every channel in the previous frame, per background.
    std::vector<int> previous;
    const size_t backgrounds = backdrop ? 3 : 2;
    for (size_t frame = 0; frame < actual.size(); ++frame) {
        const auto frameComparison = compareDisplaySpace(actual[frame], expected[frame], backdrop);
        if (frame == 0) {
            comparison.worstFrame = frameComparison;
        } else {
            comparison.worstFrame.overBlack = merge(comparison.worstFrame.overBlack, frameComparison.overBlack);
            comparison.worstFrame.overWhite = merge(comparison.worstFrame.overWhite, frameComparison.overWhite);
            if (backdrop) {
                comparison.worstFrame.overBackdrop =
                    merge(*comparison.worstFrame.overBackdrop, *frameComparison.overBackdrop);
            }
        }
        const auto &image = actual[frame];
        std::vector<int> errors;
        errors.reserve(image.width * image.height * 3 * backgrounds);
        for (size_t y = 0; y < image.height; ++y) {
            for (size_t x = 0; x < image.width; ++x) {
                std::array<std::array<float, 3>, 3> colors{{{0, 0, 0}, {1, 1, 1}, {0, 0, 0}}};
                if (backdrop) {
                    colors[2] = backdropColor(backdrop, x, y);
                }
                for (size_t background = 0; background < backgrounds; ++background) {
                    const auto a = displayed(image, x, y, colors[background]);
                    const auto e = displayed(expected[frame], x, y, colors[background]);
                    for (size_t channel = 0; channel < 3; ++channel) {
                        errors.push_back(a[channel] - e[channel]);
                    }
                }
            }
        }
        if (!previous.empty()) {
            if (previous.size() != errors.size()) {
                throw std::invalid_argument("Frames of a sequence differ in size");
            }
            for (size_t index = 0; index < errors.size(); ++index) {
                flicker.add(errors[index] - previous[index]);
            }
        }
        previous = std::move(errors);
    }
    comparison.flicker = flicker.result();
    return comparison;
}

} // namespace ipr::testing
