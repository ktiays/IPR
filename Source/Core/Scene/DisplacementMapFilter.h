//
//  Created by ktiays on 2026/9/15.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Scene/Filter.h"
#include <cmath>

namespace ipr {

/// Samples the input at position + amount * map.rg and multiplies it by map.b.
class DisplacementMapFilter : public Filter {
public:
    std::shared_ptr<Filter> makeCopy() const override { return std::make_shared<DisplacementMapFilter>(*this); }
    void copyParameters(const Filter &source) override { *this = static_cast<const DisplacementMapFilter &>(source); }
    std::vector<std::shared_ptr<Layer>> referencedLayers() const override { return {map_}; }
    void setReferencedLayers(const std::vector<std::shared_ptr<Layer>> &layers) override {
        map_ = referencedLayer<Layer>(layers, 0);
    }
    bool allowsRasterCaching() const override { return true; }
    std::vector<std::shared_ptr<Layer>> sourceLayers() const override {
        return map_ ? std::vector<std::shared_ptr<Layer>>{map_} : std::vector<std::shared_ptr<Layer>>{};
    }
    std::shared_ptr<Layer> map() const { return map_; }
    bool setMap(std::shared_ptr<Layer> value);
    double amount() const { return amount_; }
    bool setAmount(double value);
    /// The neutral map value on each axis. Defaults to (0, 0). Non-finite components are rejected.
    Point offset() const { return offset_; }
    bool setOffset(Point value);
    double inputMargin() const override { return std::abs(amount_); }
    double regionOfInterestOutset() const override { return std::abs(amount_); }
    Rect outputBounds(Rect bounds) const override;
    /// The input sampled anywhere transparent gives a transparent result.
    bool generatesPixelsWithoutInput() const override { return false; }
    bool carriesAxisScale() const override { return true; }
private:
    std::shared_ptr<Layer> map_;
    double amount_ = 0;
    Point offset_;
};

} // namespace ipr
