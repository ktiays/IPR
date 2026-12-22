//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#include "Scene/Filter.h"
#include "Scene/ColorMatrix.h"

namespace ipr {

class ColorMatrixFilter : public Filter {
public:
    std::shared_ptr<Filter> makeCopy() const override { return std::make_shared<ColorMatrixFilter>(*this); }
    void copyParameters(const Filter &source) override { *this = static_cast<const ColorMatrixFilter &>(source); }
    bool allowsDeferredReordering() const override { return true; }
    bool allowsRasterCaching() const override { return true; }
    bool evaluatesPerPixel() const override { return true; }
    bool isIdentity() const override { return colorMatrix_.isIdentity(); }
    ColorMatrix colorMatrix() const { return colorMatrix_; }
    /// A matrix with a non-finite entry is rejected and the previous matrix is kept. Returns
    /// whether the matrix changed.
    bool setColorMatrix(ColorMatrix value);
    /// When true, the matrix operates on premultiplied RGBA values instead of straight color. Default: false.
    bool premultipliedValues() const { return premultipliedValues_; }
    bool setPremultipliedValues(bool value) {
        return assign(premultipliedValues_, value);
    }
private:
    ColorMatrix colorMatrix_;
    bool premultipliedValues_ = false;
};

} // namespace ipr
