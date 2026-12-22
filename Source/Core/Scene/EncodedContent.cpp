//
//  Created by ktiays on 2026/11/14.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Scene/EncodedContent.h"
#include "Diagnostics/Diagnostics.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace ipr {

namespace {

constexpr double kMaximumPixelDimension = 16384;

} // namespace

EncodedContent::EncodedContent(std::string encoder) : encoder_(std::move(encoder)) {}

bool EncodedContent::setPixelFormat(PixelFormat format) {
    switch (format) {
        case PixelFormat::BGRA8Unorm:
        case PixelFormat::RGB10A2Unorm:
        case PixelFormat::RG16Float:
        case PixelFormat::RGBA16Float:
            break;
        default:
            IPR_REPORT_MISUSE("EncodedContent", "an encoded content's pixel format must be BGRA8Unorm, RGB10A2Unorm, RG16Float or RGBA16Float");
            return false;
    }
    if (pixelFormat_ != format) {
        pixelFormat_ = format;
        didChange();
    }
    return true;
}

void EncodedContent::setAlpha(EncodedContentAlpha alpha) {
    if (alpha_ != alpha) {
        alpha_ = alpha;
        didChange();
    }
}

bool EncodedContent::isOpaque() const {
    return alpha_ == EncodedContentAlpha::Opaque || pixelFormat_ == PixelFormat::RGB10A2Unorm;
}

bool EncodedContent::setPixelSize(std::optional<Size> size) {
    if (size) {
        if (!(size->width >= 1 && size->width <= kMaximumPixelDimension) ||
            !(size->height >= 1 && size->height <= kMaximumPixelDimension)) {
            IPR_REPORT_MISUSE("EncodedContent", "an encoded content's pixel size must lie in [1, 16384] on both axes");
            return false;
        }
        size = Size{std::trunc(size->width), std::trunc(size->height)};
    }
    if (pixelSize_ != size) {
        pixelSize_ = size;
        didChange();
    }
    return true;
}

bool EncodedContent::setScale(double scale) {
    if (!std::isfinite(scale) || scale <= 0) {
        return false;
    }
    if (scale_ != scale) {
        scale_ = scale;
        didChange(true);
    }
    return true;
}

void EncodedContent::setParameters(EncodedContentParameters parameters) {
    parameters_ = std::make_shared<const EncodedContentParameters>(std::move(parameters));
    parametersRevision_ += 1;
    didChange();
}

void EncodedContent::setParameters(const void *bytes, size_t size) {
    EncodedContentParameters parameters(size);
    if (size > 0 && bytes) {
        std::memcpy(parameters.data(), bytes, size);
    }
    setParameters(std::move(parameters));
}

std::array<uint32_t, 2> EncodedContent::drawnPixelSize(Size boundsSize, double renderScale) const {
    if (pixelSize_) {
        return {static_cast<uint32_t>(pixelSize_->width), static_cast<uint32_t>(pixelSize_->height)};
    }
    const auto truncated = [renderScale](double length) -> uint32_t {
        const double pixels = length * renderScale;
        if (!std::isfinite(pixels) || pixels < 1) {
            return 0;
        }
        return static_cast<uint32_t>(std::min(std::trunc(pixels), 1.0e9));
    };
    return {truncated(boundsSize.width), truncated(boundsSize.height)};
}

Size EncodedContent::contentSize(double renderScale) {
    if (!pixelSize_) {
        return emptyContentSize;
    }
    return {pixelSize_->width * renderScale / scale_, pixelSize_->height * renderScale / scale_};
}

} // namespace ipr
