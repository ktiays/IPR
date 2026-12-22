//
//  Created by ktiays on 2026/11/15.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Scene/Color.h"
#include "Scene/Filter.h"
#include "Scene/ImageContent.h"
#include <memory>
#include <optional>

namespace ipr {

/// Maps the input's Rec. 709 luminance through a 1D `colorMap` texture, adds `addColor` (or
/// `addWhite` grayscale), mixes into the input by `amount`, and overlays the result over itself
/// by `overlayOpacity`.
class LuminanceColorMapFilter : public Filter {
public:
    LuminanceColorMapFilter() = default;

    std::shared_ptr<Filter> makeCopy() const override {
        return std::make_shared<LuminanceColorMapFilter>(*this);
    }

    void copyParameters(const Filter &source) override {
        const auto &other = static_cast<const LuminanceColorMapFilter &>(source);
        colorMap_ = other.colorMap_;
        amount_ = other.amount_;
        overlayOpacity_ = other.overlayOpacity_;
        addWhite_ = other.addWhite_;
        addColor_ = other.addColor_;
    }

    bool resolveOwningThreadInputs() override;
    bool allowsDeferredReordering() const override { return true; }
    bool allowsRasterCaching() const override { return true; }
    bool evaluatesPerPixel() const override { return true; }
    bool isIdentity() const override { return false; }

    bool generatesPixelsWithoutInput() const override {
        return static_cast<float>(amount_) != 0.0f && colorMap_ != nullptr;
    }

    const std::shared_ptr<const ImageSource> &colorMap() const { return colorMap_; }
    bool setColorMap(std::shared_ptr<const ImageSource> value);

    double amount() const { return amount_; }
    bool setAmount(double value);

    double overlayOpacity() const { return overlayOpacity_; }
    bool setOverlayOpacity(double value);

    double addWhite() const { return addWhite_; }
    bool setAddWhite(double value);

    const std::optional<Color> &addColor() const { return addColor_; }
    bool setAddColor(std::optional<Color> value);

private:
    std::shared_ptr<const ImageSource> colorMap_;
    double amount_ = 0.0;
    double overlayOpacity_ = 0.0;
    double addWhite_ = 0.0;
    std::optional<Color> addColor_;
};

} // namespace ipr
