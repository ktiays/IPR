//
//  Created by ktiays on 2026/9/22.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#include "Scene/Filter.h"

namespace ipr {

/// Compensates the lower copy of a source-over pair. For premultiplied input C
/// with alpha a, the output is C * (1 - amount) / (1 - amount * a). The upper
/// copy uses opacity = amount. Above `kTransparentAmount`, output is
/// transparent, including opaque input. This pointwise color operation
/// preserves the raster extent and stored RGB working space.
class OpacityPairFilter : public Filter {
    public:
    std::shared_ptr<Filter> makeCopy() const override { return std::make_shared<OpacityPairFilter>(*this); }
    void copyParameters(const Filter &source) override { *this = static_cast<const OpacityPairFilter &>(source); }
    static constexpr float kTransparentAmount = 1.0f - 0.5f / 255.0f;

    bool evaluatesPerPixel() const override { return true; }
    bool allowsRasterCaching() const override {
        return true;
    }

    /// At amount 0 the output is `C * 1 / 1`.
    bool isIdentity() const override {
        return amount_ == 0;
    }

    bool producesTransparentOutput() const {
        return static_cast<float>(amount_) > kTransparentAmount;
    }

    double amount() const {
        return amount_;
    }

    /// Clamps finite values to [0, 1]; rejects non-finite values without
    /// invalidation.
    bool setAmount(double value);

    private:
    double amount_ = 0;
};

} // namespace ipr
