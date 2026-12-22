//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#include "Scene/Filter.h"
#include "Scene/Color.h"

namespace ipr {

/// Adds a constant color to every texel of its input: the color, premultiplied by its own alpha,
/// is scaled by the texel's alpha and added to the texel's premultiplied color; the alpha is
/// unchanged. The output covers the input's raster; it neither grows nor reads beyond it.
class ColorAddFilter : public Filter {
public:
    std::shared_ptr<Filter> makeCopy() const override { return std::make_shared<ColorAddFilter>(*this); }
    void copyParameters(const Filter &source) override { *this = static_cast<const ColorAddFilter &>(source); }
    bool allowsRasterCaching() const override { return true; }
    bool evaluatesPerPixel() const override { return true; }

    bool isIdentity() const override {
        const auto term = premultipliedColor();
        return term.red == 0 && term.green == 0 && term.blue == 0;
    }

    Color color() const { return color_; }
    /// Components are clamped to [0, 1]; a color with a non-finite component is rejected and the
    /// previous color kept. Returns whether the color changed.
    bool setColor(Color value);
    /// The premultiplied term added per unit of input alpha; zero means the filter passes through.
    Color premultipliedColor() const {
        return {color_.red * color_.alpha, color_.green * color_.alpha, color_.blue * color_.alpha, color_.alpha};
    }
private:
    Color color_ = {0, 0, 0, 0};
};

} // namespace ipr
