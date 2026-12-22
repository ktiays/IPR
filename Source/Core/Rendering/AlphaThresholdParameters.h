//
//  Created by ktiays on 2026/10/3.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Scene/AlphaThresholdFilter.h"
#include "Scene/AlphaSmoothThresholdFilter.h"
#include <cmath>
#include <optional>
#include <typeinfo>

namespace ipr::rendering {

/// Immutable parameters of one color threshold in the frame's task/draw description.
struct AlphaThresholdParameters {
    Color color_;
    float start_ = 0;
    float end_ = 1;
    float amount_ = 0.5;
    bool smooth_ = false;

    bool isFinite() const {
        return std::isfinite(start_) && std::isfinite(end_) && std::isfinite(amount_) &&
            std::isfinite(color_.red) && std::isfinite(color_.green) && std::isfinite(color_.blue) && std::isfinite(color_.alpha);
    }
};

inline std::optional<AlphaThresholdParameters> alphaThresholdParameters(const Filter &filter) {
    AlphaThresholdParameters result;
    if (typeid(filter) == typeid(AlphaThresholdFilter)) {
        const auto &model = static_cast<const AlphaThresholdFilter &>(filter);
        result.color_ = model.color();
        result.amount_ = static_cast<float>(model.amount());
    } else if (typeid(filter) == typeid(AlphaSmoothThresholdFilter)) {
        const auto &model = static_cast<const AlphaSmoothThresholdFilter &>(filter);
        result.color_ = model.color();
        result.start_ = static_cast<float>(model.start());
        result.end_ = static_cast<float>(model.end());
        result.amount_ = static_cast<float>(model.amount());
        result.smooth_ = true;
    } else {
        return std::nullopt;
    }
    return result.isFinite() ? std::optional<AlphaThresholdParameters>{result} : std::nullopt;
}

} // namespace ipr::rendering
