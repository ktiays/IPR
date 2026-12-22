//
//  Created by ktiays on 2026/11/14.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Scene/Color.h"
#include "Scene/Layer.h"
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace ipr {

/// How a gradient layer maps a point of its bounds to its color map.
enum class GradientType : uint8_t {
    /// The projection onto the line from the start point to the end point.
    Axial,
    /// The distance from the start point, in units of the end point's offset on each axis: an
    /// ellipse whose half axes are that offset.
    Radial,
    /// The angle around the start point, from the direction of the end point.
    Conic,
};

/// A segment's timing curve: the cubic Bézier's two control points `(c1x, c1y, c2x, c2y)` between
/// `(0, 0)` and `(1, 1)`.
using GradientInterpolation = std::array<double, 4>;

class GradientLayer : public Layer {
    public:
    GradientLayer() = default;

    std::shared_ptr<Layer> makeRenderCopy() const override;
    void copyRenderState(const Layer &source) override;

    /// `GradientType::Axial` by default.
    GradientType type() const {
        return type_;
    }

    /// The stops' straight colours, in IPR's colour space (sRGB); none by default. Fewer than two colours draw
    /// nothing.
    const std::vector<Color> &colors() const {
        return colors_;
    }

    /// Each stop's location in [0, 1], or none for stops spread evenly from 0 to 1 (the default).
    /// Stored as floats during map generation; stops past the given locations lie at 1.
    const std::optional<std::vector<double>> &locations() const {
        return locations_;
    }

    /// Each segment's timing curve, or none for linear segments (the default). Segments past the
    /// given curves are (0, 0, 1, 1).
    const std::optional<std::vector<GradientInterpolation>> &interpolations() const {
        return interpolations_;
    }

    /// (0.5, 0) by default.
    Point startPoint() const {
        return startPoint_;
    }

    /// (0.5, 1) by default.
    Point endPoint() const {
        return endPoint_;
    }

    /// Whether the colours are interpolated premultiplied by their alpha; straight by default.
    bool premultiplied() const {
        return premultiplied_;
    }

    /// Amplitude of the dither drawn over the gradient; zero disables dither.
    float noiseScale() const {
        return noiseScale_;
    }

    bool setType(GradientType type);
    bool setColors(std::vector<Color> colors);
    bool setLocations(std::optional<std::vector<double>> locations);
    bool setInterpolations(std::optional<std::vector<GradientInterpolation>> interpolations);
    bool setStartPoint(Point point);
    bool setEndPoint(Point point);
    bool setPremultiplied(bool premultiplied);
    bool setNoiseScale(float scale);

    /// Advances whenever the colour map changes: a new colour, location, interpolation or
    /// `premultiplied`.
    uint64_t colorMapRevision() const {
        return colorMapRevision_;
    }

    /// Whether the layer draws its gradient: two colours or more.
    bool drawsGradient() const {
        return colors_.size() >= 2;
    }

    /// Whether every stop is opaque.
    bool isOpaque() const;

    /// Whether every stop equals the first: such a gradient draws no dither.
    bool isUniform() const;

    protected:
    explicit GradientLayer(RenderCopy copy) : Layer(copy) {}

    private:
    void colorMapDidChange();

    GradientType type_ = GradientType::Axial;
    std::vector<Color> colors_;
    std::optional<std::vector<double>> locations_;
    std::optional<std::vector<GradientInterpolation>> interpolations_;
    Point startPoint_{0.5, 0};
    Point endPoint_{0.5, 1};
    bool premultiplied_ = false;
    float noiseScale_ = 1;
    uint64_t colorMapRevision_ = 0;
};

} // namespace ipr
