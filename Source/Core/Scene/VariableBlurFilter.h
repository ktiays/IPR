//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#include "Scene/Filter.h"

namespace ipr {

/// A blur whose radius varies over the input: `radius` times the alpha of a bound mask layer at
/// each pixel (without one it draws nothing, unless the radius and fill are zero). The output covers
/// the input's raster and does not grow, and the blur reads nothing beyond it: the chain holds
/// transparency outside the input, so a backdrop reads only its capture, and the edges are
/// normalised by the coverage inside when requested.
class VariableBlurFilter : public Filter {
public:
    std::shared_ptr<Filter> makeCopy() const override { return std::make_shared<VariableBlurFilter>(*this); }
    void copyParameters(const Filter &source) override { *this = static_cast<const VariableBlurFilter &>(source); }
    std::vector<std::shared_ptr<Layer>> referencedLayers() const override { return {mask_, fillMask_}; }
    void setReferencedLayers(const std::vector<std::shared_ptr<Layer>> &layers) override {
        mask_ = referencedLayer<Layer>(layers, 0);
        fillMask_ = referencedLayer<Layer>(layers, 1);
    }
    std::vector<std::shared_ptr<Layer>> sourceLayers() const override {
        std::vector<std::shared_ptr<Layer>> result;
        if (mask_) {
            result.push_back(mask_);
        }
        if (fillMask_ && fillMask_ != mask_) {
            result.push_back(fillMask_);
        }
        return result;
    }
    bool allowsRasterCaching() const override { return true;
    }

    bool readsTargetPixelGrid() const override {
        return true;
    }
    double radius() const { return radius_; }
    /// Negative values count as zero; a non-finite value is rejected.
    bool setRadius(double value);
    /// Effective Gaussian standard deviation in points (twice the radius); backends sample a mip chain.
    double standardDeviation() const { return 2.0 * radius_; }
    std::shared_ptr<Layer> mask() const { return mask_; }
    bool setMask(std::shared_ptr<Layer> value);
    bool normalizesEdges() const { return normalizesEdges_; }
    bool setNormalizesEdges(bool value);
    /// Whether nothing is drawn where the mask is transparent.
    bool fade() const { return fade_; }
    bool setFade(bool value);

    /// Optional blur fill: reads the same mip chain at `fillRadius`, blending over the variable blur
    /// by darken and lighten together, then normal, each weighted by its opacity times the alpha of
    /// `fillMask` at the pixel (one everywhere without a fill mask). Disabled while radius or all
    /// opacities are zero (the default).
    double fillRadius() const { return fillRadius_; }
    /// The fill's standard deviation as a Gaussian, in points: twice its radius (see
    /// `standardDeviation`).
    double fillStandardDeviation() const { return 2.0 * fillRadius_; }
    /// Negative values count as zero; a non-finite value is rejected.
    bool setFillRadius(double value);
    double fillLightenOpacity() const { return fillLightenOpacity_; }
    bool setFillLightenOpacity(double value);
    double fillDarkenOpacity() const { return fillDarkenOpacity_; }
    bool setFillDarkenOpacity(double value);
    double fillNormalOpacity() const { return fillNormalOpacity_; }
    bool setFillNormalOpacity(double value);
    std::shared_ptr<Layer> fillMask() const { return fillMask_; }
    bool setFillMask(std::shared_ptr<Layer> value);
    /// Whether the fill contributes anything.
    bool drawsFill() const {
        return fillRadius_ > 0 && (fillLightenOpacity_ > 0 || fillDarkenOpacity_ > 0 || fillNormalOpacity_ > 0);
    }

private:
    double radius_ = 8;
    std::shared_ptr<Layer> mask_;
    bool normalizesEdges_ = false;
    bool fade_ = false;
    double fillRadius_ = 0;
    double fillLightenOpacity_ = 0;
    double fillDarkenOpacity_ = 0;
    double fillNormalOpacity_ = 0;
    std::shared_ptr<Layer> fillMask_;
};

} // namespace ipr
