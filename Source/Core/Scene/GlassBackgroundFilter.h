//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#include "Scene/Filter.h"
#include "Scene/SDFLayer.h"
#include "Scene/GlassBackgroundInputs.h"
#include "Scene/GlassConfiguration.h"
#include "Scene/GlassVisualization.h"
#include "Scene/KeyFillHighlightConfiguration.h"

namespace ipr {
class GlassBackgroundFilter : public Filter {
public:
    GlassBackgroundFilter();
    std::shared_ptr<Filter> makeCopy() const override { return std::make_shared<GlassBackgroundFilter>(*this); }
    void copyParameters(const Filter &source) override { *this = static_cast<const GlassBackgroundFilter &>(source); }
    std::vector<std::shared_ptr<Layer>> referencedLayers() const override { return {shape_}; }
    void setReferencedLayers(const std::vector<std::shared_ptr<Layer>> &layers) override {
        shape_ = referencedLayer<SDFLayer>(layers, 0);
    }
    bool allowsDeferredReordering() const override { return true; }
    std::vector<std::shared_ptr<Layer>> sourceLayers() const override { return shape_ ? std::vector<std::shared_ptr<Layer>>{shape_} : std::vector<std::shared_ptr<Layer>>{}; }
    /// Reads only its capture, its shape source and its parameters; verified deterministic by
    /// `IPRBackdropCacheTests` under texture poisoning.
    bool allowsRasterCaching() const override { return true; }
    std::shared_ptr<SDFLayer> shape() const { return shape_; }
    bool setShape(std::shared_ptr<SDFLayer> value);

    /// Complete parameter block for the glass background filter.
    const GlassBackgroundInputs &inputs() const { return inputs_; }
    bool setInputs(const GlassBackgroundInputs &value);

    // Adapters: each reads or writes the inputs it names.
    GlassInnerRefraction innerRefraction() const;
    bool setInnerRefraction(GlassInnerRefraction value);
    GlassOuterRefraction outerRefraction() const;
    bool setOuterRefraction(GlassOuterRefraction value);
    GlassBlur blur() const;
    bool setBlur(GlassBlur value);
    GlassBlurFill blurFill() const;
    bool setBlurFill(GlassBlurFill value);
    bool hasBlurFill() const;
    GlassRingShadow ringShadow() const;
    bool setRingShadow(GlassRingShadow value);
    bool hasRingShadow() const;
    /// The drop shadow; its colour is the shadow colour matrix's fill (white 1, black 0, saturation 1).
    /// It sets no vibrancy contribution.
    GlassDropShadow dropShadow() const;
    bool setDropShadow(GlassDropShadow value);
    bool hasDropShadow() const;
    GlassHighlightResponse keyFillHighlight() const;
    bool setKeyFillHighlight(GlassHighlightResponse value);
    GlassFace face() const;
    bool setFace(GlassFace value);
    GlassBleed bleed() const;
    bool setBleed(GlassBleed value);
    bool hasBlur() const;

    /// Output bounding rectangle expanded for the key-fill highlight effect offset, drop shadow,
    /// and ring shadow.
    Rect outputBounds(Rect bounds) const override;
    double regionOfInterestOutset() const override;
    /// Output domain given the layer domain, layer bounds, and backdrop bounds: the domain grown by
    /// the blur reach within the layer bounds, united with the drop shadow region (clipped to the
    /// backdrop bounds when vibrant), the key-fill highlight effect offset region (within the
    /// backdrop bounds), and the ring shadow region (clipped to the bounds when masked).
    Rect domainOfDefinition(Rect domain, Rect bounds, Rect backdropBounds) const;
    /// The capture's margin beyond the region the glass draws: the same reach.
    double inputMargin() const override { return regionOfInterestOutset(); }

    ipr::GlassVisualization visualization() const { return visualization_; }
    /// Debug visualization mode (not part of normal glass compositing).
    bool setVisualization(ipr::GlassVisualization value);
    bool carriesAxisScale() const override { return true; }
private:
    std::shared_ptr<SDFLayer> shape_ = nullptr;
    GlassBackgroundInputs inputs_;
    /// The structured highlight while its amount is zero, which the inputs hold as no highlight.
    GlassHighlightResponse dormantHighlight_;
    ipr::GlassVisualization visualization_ = ipr::GlassVisualization::None;
};
} // namespace ipr
