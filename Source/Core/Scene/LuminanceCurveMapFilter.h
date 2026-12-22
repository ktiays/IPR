//
//  Created by ktiays on 2026/11/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Scene/Filter.h"
#include <array>

namespace ipr {

/// Maps the saturated Rec. 709 luminance (0.2126, 0.7152, 0.0722) of each texel's unpremultiplied
/// color through the 1D cubic Bezier defined by `values`, clamps the mapped luminance to [0, 1],
/// and mixes it into the unpremultiplied RGB channels by `amount`, preserving alpha.
class LuminanceCurveMapFilter : public Filter {
public:
    LuminanceCurveMapFilter() = default;
    LuminanceCurveMapFilter(std::array<double, 4> values, double amount);

    std::shared_ptr<Filter> makeCopy() const override {
        return std::make_shared<LuminanceCurveMapFilter>(*this);
    }

    void copyParameters(const Filter &source) override {
        const auto &other = static_cast<const LuminanceCurveMapFilter &>(source);
        values_ = other.values_;
        amount_ = other.amount_;
    }

    bool allowsDeferredReordering() const override {
        return true;
    }

    bool allowsRasterCaching() const override {
        return true;
    }

    bool evaluatesPerPixel() const override {
        return true;
    }

    bool generatesPixelsWithoutInput() const override {
        return false;
    }

    bool isIdentity() const override {
        return static_cast<float>(amount_) == 0.0f;
    }

    const std::array<double, 4> &values() const {
        return values_;
    }

    /// Rejects any array containing a non-finite entry without invalidation.
    bool setValues(const std::array<double, 4> &values);

    double amount() const {
        return amount_;
    }

    /// Rejects non-finite amounts without invalidation.
    bool setAmount(double value);

private:
    std::array<double, 4> values_ = {0.0, 1.0 / 3.0, 2.0 / 3.0, 1.0};
    double amount_ = 0.0;
};

} // namespace ipr
