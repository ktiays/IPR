//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#include "Scene/Filter.h"
#include "Scene/Color.h"

namespace ipr {

/// Multiplies every texel of its input, premultiplied, by `color` premultiplied by its own alpha,
/// component by component. The output covers the input's raster; it neither grows nor reads
/// beyond it.
class MultiplyColorFilter : public Filter {
public:
    std::shared_ptr<Filter> makeCopy() const override { return std::make_shared<MultiplyColorFilter>(*this); }
    void copyParameters(const Filter &source) override { *this = static_cast<const MultiplyColorFilter &>(source); }
    bool allowsRasterCaching() const override { return true; }
    bool evaluatesPerPixel() const override { return true; }

    bool isIdentity() const override {
        return color_ == Color{1, 1, 1, 1};
    }

    Color color() const { return color_; }
    /// Components are clamped to [0, 1]; a color with a non-finite component is rejected and the
    /// previous color kept. Returns whether the color changed.
    bool setColor(Color value);
    /// The factor per channel; opaque white means the filter passes through.
    Color premultipliedColor() const {
        return {color_.red * color_.alpha, color_.green * color_.alpha, color_.blue * color_.alpha, color_.alpha};
    }
private:
    Color color_ = {1, 1, 1, 1};
};

} // namespace ipr
