//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#include "Scene/Filter.h"
#include "Scene/ColorMatrix.h"

namespace ipr {

class VibrantColorMatrixFilter : public Filter {
public:
    std::shared_ptr<Filter> makeCopy() const override { return std::make_shared<VibrantColorMatrixFilter>(*this); }
    void copyParameters(const Filter &source) override { *this = static_cast<const VibrantColorMatrixFilter &>(source); }
    bool allowsDeferredReordering() const override { return true; }
    /// Valid premultiplied SDR input is unchanged only by an identity matrix without an active
    /// limit (a backdrop layer's capture passes through).
    bool preservesSDRInput() const {
        return colorMatrix_.isIdentity() && (clampLimit_ == 0 || clampLimit_ >= 1);
    }
    bool allowsRasterCaching() const override { return true; }
    bool evaluatesPerPixel() const override { return true; }
    /// The output is the mapped backdrop times the input's coverage: nothing where the input is transparent.
    bool generatesPixelsWithoutInput() const override { return false; }
    ColorMatrix colorMatrix() const { return colorMatrix_; }
    /// A matrix with a non-finite entry is rejected and the previous matrix kept.
    bool setColorMatrix(ColorMatrix value);
    double clampLimit() const { return clampLimit_; }
    /// Zero disables the limit; negative or non-finite values are rejected.
    bool setClampLimit(double value);
    bool preservesHue() const { return preservesHue_; }
    bool setPreservesHue(bool value);
    /// When true, the matrix maps the composite backdrop across all underlying surfaces instead
    /// of only the immediate destination surface.
    bool backdropAware() const { return backdropAware_; }
    bool setBackdropAware(bool value);
private:
    ColorMatrix colorMatrix_;
    double clampLimit_ = 0;
    bool preservesHue_ = false;
    bool backdropAware_ = false;
};

} // namespace ipr
