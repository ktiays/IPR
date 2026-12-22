//
//  Created by ktiays on 2026/9/27.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#include "Scene/ImageContent.h"

namespace ipr {

class InterpolatedImageSource final : public ImageSource {
public:
    InterpolatedImageSource(std::shared_ptr<const ImageSource> from, std::shared_ptr<const ImageSource> to, double fraction);
    const std::shared_ptr<const ImageSource> &from() const { return from_; }
    const std::shared_ptr<const ImageSource> &to() const { return to_; }
    double fraction() const { return fraction_; }
    Size pixelSize() const override;
    bool rasterize(size_t width, size_t height, Size contentSize, std::vector<uint8_t> &pixels) const override;

private:
    std::shared_ptr<const ImageSource> from_;
    std::shared_ptr<const ImageSource> to_;
    double fraction_;
};

std::shared_ptr<LayerContent> interpolateContents(
    const std::shared_ptr<LayerContent> &from, const std::shared_ptr<LayerContent> &to, double fraction
);

/// The image an interpolated image is heading to, or `content` when it is not interpolated.
std::shared_ptr<LayerContent> interpolationDestination(const std::shared_ptr<LayerContent> &content);

} // namespace ipr
