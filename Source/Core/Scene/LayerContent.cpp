//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Scene/ImageContent.h"
#include "Scene/ShapeContent.h"
#include <cmath>
#include <limits>
#include <cstring>

namespace ipr {
std::shared_ptr<LayerContent> contentForLayer(const std::shared_ptr<Layer> &layer) {
    if (!layer) {
        return nullptr;
    }
    if (layer->content()) {
        return layer->content();
    }
    std::shared_ptr<LayerContent> content;
    if (auto shape = std::dynamic_pointer_cast<ShapeLayer>(layer)) {
        content = std::make_shared<ShapeContent>(shape);
    }
    if (content) {
        layer->initializeIntrinsicContent(content);
    }
    return content;
}
bool ImageContent::setScale(double scale) {
    if (!std::isfinite(scale) || scale <= 0 || scale_ == scale) {
        return false;
    }
    scale_ = scale;
    didChange(true);
    return true;
}
Size ImageContent::contentSize(double renderScale) {
    if (!source_) {
        return emptyContentSize;
    }
    const auto size = source_->pixelSize();
    return {size.width * renderScale / scale_, size.height * renderScale / scale_};
}
Size ImageContent::rasterSize(double) {
    return source_ ? source_->pixelSize() : Size{};
}
bool ImageContent::copyPixels(size_t width, size_t height, std::vector<uint8_t> &pixels) const {
    pixels.clear();
    if (!source_ || width == 0 || height == 0 || width > std::numeric_limits<size_t>::max() / 4 ||
        height > std::numeric_limits<size_t>::max() / (width * 4)) {
        return false;
    }
    const auto size = source_->pixelSize();
    if (!(size.width > 0) || !(size.height > 0) || !std::isfinite(size.width) || !std::isfinite(size.height)) {
        return false;
    }
    if (!source_->rasterize(width, height, size, pixels) || pixels.size() < width * height * 4) {
        pixels.clear();
        return false;
    }
    const size_t bytesPerRow = width * 4;
    // Edge replication of the partial column/row.
    const size_t fullColumns = size.width >= width ? width : static_cast<size_t>(std::floor(size.width));
    const size_t fullRows = size.height >= height ? height : static_cast<size_t>(std::floor(size.height));
    if (fullColumns == 0 || fullRows == 0) {
        pixels.clear();
        return false;
    }
    for (size_t y = 0; y < fullRows; ++y) {
        uint8_t *row = pixels.data() + y * bytesPerRow;
        for (size_t x = fullColumns; x < width; ++x) {
            memcpy(row + x * 4, row + (fullColumns - 1) * 4, 4);
        }
    }
    for (size_t y = fullRows; y < height; ++y) {
        memcpy(pixels.data() + y * bytesPerRow, pixels.data() + (fullRows - 1) * bytesPerRow, bytesPerRow);
    }
    return true;
}
bool ImageSource::rasterizeRegion(Rect region, std::vector<uint8_t> &pixels) const {
    const Size size = pixelSize();
    const size_t width = static_cast<size_t>(size.width);
    const size_t height = static_cast<size_t>(size.height);
    std::vector<uint8_t> whole;
    if (!rasterize(width, height, size, whole) || whole.size() < width * height * 4) {
        return false;
    }
    const size_t x = static_cast<size_t>(region.origin.x);
    const size_t y = static_cast<size_t>(region.origin.y);
    const size_t regionWidth = static_cast<size_t>(region.size.width);
    const size_t regionHeight = static_cast<size_t>(region.size.height);
    pixels.resize(regionWidth * regionHeight * 4);
    for (size_t row = 0; row < regionHeight; ++row) {
        memcpy(pixels.data() + row * regionWidth * 4, whole.data() + ((y + row) * width + x) * 4, regionWidth * 4);
    }
    return true;
}

namespace {

/// The pixels of a source that rasterizes on the owning thread, captured there at its own size.
class CapturedImageSource final : public ImageSource {
public:
    CapturedImageSource(Size size, size_t width, size_t height, std::vector<uint8_t> pixels)
        : size_(size), width_(width), height_(height), pixels_(std::move(pixels)) {}

    Size pixelSize() const override { return size_; }

    bool rasterize(size_t width, size_t height, Size contentSize, std::vector<uint8_t> &pixels) const override {
        if (contentSize != size_ || width < width_ || height < height_ || width > std::numeric_limits<size_t>::max() / 4 ||
            height > std::numeric_limits<size_t>::max() / (width * 4)) {
            return false;
        }
        pixels.assign(width * height * 4, 0);
        for (size_t row = 0; row < height_; ++row) {
            memcpy(pixels.data() + row * width * 4, pixels_.data() + row * width_ * 4, width_ * 4);
        }
        return true;
    }

    bool rasterizeRegion(Rect region, std::vector<uint8_t> &pixels) const override {
        const size_t x = static_cast<size_t>(region.origin.x);
        const size_t y = static_cast<size_t>(region.origin.y);
        const size_t regionWidth = static_cast<size_t>(region.size.width);
        const size_t regionHeight = static_cast<size_t>(region.size.height);
        if (x > width_ || regionWidth > width_ - x || y > height_ || regionHeight > height_ - y) {
            return false;
        }
        pixels.resize(regionWidth * regionHeight * 4);
        for (size_t row = 0; row < regionHeight; ++row) {
            memcpy(pixels.data() + row * regionWidth * 4, pixels_.data() + ((y + row) * width_ + x) * 4, regionWidth * 4);
        }
        return true;
    }

private:
    Size size_;
    size_t width_;
    size_t height_;
    std::vector<uint8_t> pixels_;
};

} // namespace

bool resolveOwningThreadImageSource(std::shared_ptr<const ImageSource> &source) {
    if (!source || !source->rasterizesOnOwningThread()) {
        return true;
    }
    const auto size = source->pixelSize();
    if (!(size.width > 0) || !(size.height > 0) || !std::isfinite(size.width) || !std::isfinite(size.height)) {
        return false;
    }
    const size_t width = static_cast<size_t>(std::ceil(size.width));
    const size_t height = static_cast<size_t>(std::ceil(size.height));
    if (width > std::numeric_limits<size_t>::max() / 4 || height > std::numeric_limits<size_t>::max() / (width * 4)) {
        return false;
    }
    std::vector<uint8_t> pixels;
    if (!source->rasterize(width, height, size, pixels) || pixels.size() < width * height * 4) {
        return false;
    }
    source = std::make_shared<const CapturedImageSource>(size, width, height, std::move(pixels));
    return true;
}

bool ImageContent::resolveOwningThreadInputs() {
    return resolveOwningThreadImageSource(source_);
}

bool ImageContent::rasterizesRegions() const {
    if (!source_) {
        return false;
    }
    const auto size = source_->pixelSize();
    return size.width >= 1 && size.height >= 1 && std::isfinite(size.width) && std::isfinite(size.height) &&
        size.width == std::floor(size.width) && size.height == std::floor(size.height);
}

bool ImageContent::copyRegionPixels(Rect region, std::vector<uint8_t> &pixels) const {
    pixels.clear();
    if (!rasterizesRegions()) {
        return false;
    }
    const auto size = source_->pixelSize();
    const bool whole = region.origin.x == std::floor(region.origin.x) && region.origin.y == std::floor(region.origin.y) &&
        region.size.width == std::floor(region.size.width) && region.size.height == std::floor(region.size.height);
    if (!whole || region.origin.x < 0 || region.origin.y < 0 || !(region.size.width >= 1) || !(region.size.height >= 1) ||
        region.origin.x + region.size.width > size.width || region.origin.y + region.size.height > size.height) {
        return false;
    }
    if (!source_->rasterizeRegion(region, pixels) ||
        pixels.size() < static_cast<size_t>(region.size.width) * static_cast<size_t>(region.size.height) * 4) {
        pixels.clear();
        return false;
    }
    return true;
}

Size ShapeContent::contentSize(double scale) {
    const auto owner = layer();
    // A fully transparent fill draws nothing, so a shape that only fills with alpha 0 (the
    // default view background) has no content: no atlas slot, no raster, no draw.
    const bool visibleFill = owner && owner->fills() && owner->fillColor().alpha > 0;
    if (!owner || !owner->pathData() || (!visibleFill && !owner->stroke())) {
        return emptyContentSize;
    }
    const auto size = owner->bounds().size;
    if (size.width <= 0 || size.height <= 0) {
        return emptyContentSize;
    }
    // One color over the whole bounds: a small solid raster, stretched over the bounds by the
    // default Resize gravity, draws the same pixels as a raster at the layer's size.
    if (owner->uniformFillColor()) {
        return {uniformFillRasterSize, uniformFillRasterSize};
    }
    return {size.width * scale, size.height * scale};
}
bool ShapeContent::requiresHighPrecisionTexture() const {
    const auto owner = layer();
    if (!owner) {
        return false;
    }
    const bool translucentFill = owner->fills() && owner->fillColor().alpha > 0 && owner->fillColor().alpha < 1;
    const bool translucentStroke = owner->stroke() && owner->strokeColor().alpha > 0 && owner->strokeColor().alpha < 1;
    return translucentFill || translucentStroke;
}

} // namespace ipr
