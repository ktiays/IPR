//
//  Created by ktiays on 2026/11/14.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Scene/Filter.h"
#include <array>

namespace ipr {

class ChromaticAberrationFilter : public Filter {
public:
    ChromaticAberrationFilter() = default;

    std::shared_ptr<Filter> makeCopy() const override {
        return std::make_shared<ChromaticAberrationFilter>(*this);
    }

    void copyParameters(const Filter &source) override {
        const auto &other = static_cast<const ChromaticAberrationFilter &>(source);
        redOffset_ = other.redOffset_;
        greenOffset_ = other.greenOffset_;
        blueOffset_ = other.blueOffset_;
        extendsEdges_ = other.extendsEdges_;
    }

    bool allowsRasterCaching() const override {
        return true;
    }

    /// The offsets are distances in the layer's points, which the pass converts to pixels per axis.
    bool carriesAxisScale() const override {
        return true;
    }

    /// Every channel of a transparent input reads alpha zero: the output is transparent.
    bool generatesPixelsWithoutInput() const override {
        return false;
    }

    bool isIdentity() const override;

    /// The largest offset component, in points: how far a channel is read beyond its pixel.
    double inputMargin() const override;

    Rect outputBounds(Rect bounds) const override;

    /// The symmetric reach of `regionOfInterest`: the largest offset magnitude and one point.
    double regionOfInterestOutset() const override;

    Rect regionOfInterest(Rect request) const;

    /// Per-axis minimum and maximum channel offsets (clamped to include zero), in single precision:
    /// {minimum x, minimum y, maximum x, maximum y}.
    std::array<float, 4> offsetRange() const;

    Point redOffset() const {
        return redOffset_;
    }

    Point greenOffset() const {
        return greenOffset_;
    }

    Point blueOffset() const {
        return blueOffset_;
    }

    bool extendsEdges() const {
        return extendsEdges_;
    }

    /// Each setter rejects a non-finite component without invalidation.
    bool setRedOffset(Point value);
    bool setGreenOffset(Point value);
    bool setBlueOffset(Point value);
    bool setExtendsEdges(bool value);

private:
    Point redOffset_;
    Point greenOffset_;
    Point blueOffset_;
    bool extendsEdges_ = false;
};

} // namespace ipr
