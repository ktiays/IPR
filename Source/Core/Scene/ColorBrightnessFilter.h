//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#include "Scene/Filter.h"

namespace ipr {

/// Adds `amount`, scaled by the texel's alpha, to the premultiplied red, green and blue of every
/// texel of its input; the alpha is unchanged. A negative amount darkens. The output covers the
/// input's raster; it neither grows nor reads beyond it.
class ColorBrightnessFilter : public Filter {
public:
    std::shared_ptr<Filter> makeCopy() const override { return std::make_shared<ColorBrightnessFilter>(*this); }
    void copyParameters(const Filter &source) override { *this = static_cast<const ColorBrightnessFilter &>(source); }
    bool allowsRasterCaching() const override { return true; }
    bool evaluatesPerPixel() const override { return true; }

    bool isIdentity() const override {
        return amount_ == 0;
    }

    double amount() const { return amount_; }
    /// A non-finite amount is rejected and the previous amount kept. Returns whether it changed.
    bool setAmount(double value);
private:
    double amount_ = 0;
};

} // namespace ipr
