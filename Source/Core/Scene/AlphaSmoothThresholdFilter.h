//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#include "Scene/Filter.h"
#include "Scene/Color.h"

namespace ipr {

/// Paints `color` scaled by a smooth function of each texel's alpha: the alpha's position in
/// [start, end], reshaped by `amount` (Schlick's gain). See the Objective-C header for the transfer function.
/// The output covers the input's raster; it neither grows nor reads beyond it.
class AlphaSmoothThresholdFilter : public Filter {
public:
    std::shared_ptr<Filter> makeCopy() const override { return std::make_shared<AlphaSmoothThresholdFilter>(*this); }
    void copyParameters(const Filter &source) override { *this = static_cast<const AlphaSmoothThresholdFilter &>(source); }
    bool allowsRasterCaching() const override { return true; }
    bool evaluatesPerPixel() const override { return true; }
    double start() const { return start_; }
    /// A non-finite value is rejected and the previous one kept. Returns whether it changed.
    bool setStart(double value);
    double end() const { return end_; }
    bool setEnd(double value);
    double amount() const { return amount_; }
    /// Clamped to [0, 1]; a non-finite value is rejected. Returns whether the amount changed.
    bool setAmount(double value);
    Color color() const { return color_; }
    /// Components are clamped to [0, 1]; a color with a non-finite component is rejected and the
    /// previous color kept. Returns whether the color changed.
    bool setColor(Color value);
private:
    double start_ = 0.25;
    double end_ = 0.75;
    double amount_ = 0.5;
    Color color_ = {0, 0, 0, 1};
};

} // namespace ipr
