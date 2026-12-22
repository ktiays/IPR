//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#include "Scene/Filter.h"
#include <optional>

namespace ipr {

/// Gaussian blur quality preset: "low" and "high" select quality flags, default uses standard levels.
enum class BlurQuality : uint8_t {
    Default,
    Low,
    High,
};

/// Bit depth of the blur's intermediate pyramid surfaces ("medium", "high", or default).
enum class BlurIntermediateBitDepth : uint8_t {
    Default,
    Medium,
    High,
};

/// A Gaussian blur with optional bounds and edge handling.
class BlurFilter : public Filter {
public:
    std::shared_ptr<Filter> makeCopy() const override { return std::make_shared<BlurFilter>(*this); }
    void copyParameters(const Filter &source) override { *this = static_cast<const BlurFilter &>(source); }
    bool allowsDeferredReordering() const override { return true; }
    bool allowsRasterCaching() const override { return true; }
    bool carriesAxisScale() const override { return true; }
    /// The blur pyramid lies on the target's pixel grid divided by its downsample factor.
    bool readsTargetPixelGrid() const override { return true; }
    bool isIdentity() const override { return !(radius_ > 0); }
    /// Standard deviation of the Gaussian blur, in points. Default: 8.
    double radius() const { return radius_; }
    bool setRadius(double radius) {
        return assign(radius_, radius);
    }
    /// Optional bounding rectangle in layer coordinates within which edge texels are replicated.
    /// None (default) leaves the blur unbounded unless `hardEdges` or `normalizesEdges` bound it
    /// by the layer's bounds. Non-finite rectangles are rejected.
    std::optional<Rect> inputBounds() const { return inputBounds_; }
    bool setInputBounds(std::optional<Rect> value);
    /// Whether the blur is bounded by the layer's bounds with edge texels replicated.
    /// Default: false.
    bool hardEdges() const { return hardEdges_; }
    bool setHardEdges(bool value) {
        return assign(hardEdges_, value);
    }
    /// Whether the blur is bounded by the layer's bounds and divided by its alpha.
    /// Default: false.
    bool normalizesEdges() const { return normalizesEdges_; }
    bool setNormalizesEdges(bool value) {
        return assign(normalizesEdges_, value);
    }
    /// Quality preset. Default: `BlurQuality::Default`.
    BlurQuality quality() const { return quality_; }
    bool setQuality(BlurQuality value) {
        return assign(quality_, value);
    }
    /// Intermediate pyramid bit depth. Default: `BlurIntermediateBitDepth::Default`.
    BlurIntermediateBitDepth intermediateBitDepth() const { return intermediateBitDepth_; }
    bool setIntermediateBitDepth(BlurIntermediateBitDepth value) {
        return assign(intermediateBitDepth_, value);
    }
    double inputMargin() const override;
    Rect outputBounds(Rect bounds) const override;
    /// Blur region of interest outset: 3.0 * radius (standard deviation in points).
    double regionOfInterestOutset() const override;
    /// A blur of transparent pixels is transparent.
    bool generatesPixelsWithoutInput() const override { return false; }
private:
    double radius_ = 8;
    std::optional<Rect> inputBounds_;
    bool hardEdges_ = false;
    bool normalizesEdges_ = false;
    BlurQuality quality_ = BlurQuality::Default;
    BlurIntermediateBitDepth intermediateBitDepth_ = BlurIntermediateBitDepth::Default;
};
} // namespace ipr
