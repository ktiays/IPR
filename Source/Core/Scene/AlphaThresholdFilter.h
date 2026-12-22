//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#include "Scene/Filter.h"
#include "Scene/Color.h"

namespace ipr {

/// Replaces its input by `color` where the input's alpha exceeds `amount`, with the edge of that
/// region antialiased. See the Objective-C header for the coverage rule. The output covers the input's
/// raster; it neither grows nor reads beyond it.
class AlphaThresholdFilter : public Filter {
public:
    std::shared_ptr<Filter> makeCopy() const override { return std::make_shared<AlphaThresholdFilter>(*this); }
    void copyParameters(const Filter &source) override { *this = static_cast<const AlphaThresholdFilter &>(source); }
    bool allowsRasterCaching() const override { return true; }
    bool evaluatesPerPixel() const override { return true; }
    double amount() const { return amount_; }
    /// A non-finite amount is rejected and the previous amount kept. Returns whether it changed.
    bool setAmount(double value);
    Color color() const { return color_; }
    /// Components are clamped to [0, 1]; a color with a non-finite component is rejected and the
    /// previous color kept. Returns whether the color changed.
    bool setColor(Color value);
private:
    double amount_ = 0.5;
    Color color_ = {0, 0, 0, 1};
};

} // namespace ipr
