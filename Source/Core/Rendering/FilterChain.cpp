//
//  Created by ktiays on 2026/10/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/FilterChain.h"
#include <algorithm>
#include "Scene/AlphaSmoothThresholdFilter.h"
#include "Scene/AlphaThresholdFilter.h"
#include "Scene/BlurFilter.h"
#include "Scene/ColorAddFilter.h"
#include "Scene/ColorBrightnessFilter.h"
#include "Scene/ColorMatrixFilter.h"
#include "Scene/DisplacementMapFilter.h"
#include "Scene/GlassBackgroundFilter.h"
#include "Scene/GlassForegroundFilter.h"
#include "Scene/LuminanceCurveMapFilter.h"
#include "Scene/MultiplyColorFilter.h"
#include "Scene/OpacityPairFilter.h"
#include "Scene/VariableBlurFilter.h"
#include "Scene/VibrantColorMatrixFilter.h"

namespace ipr::rendering {
namespace {

enum class Subclass : uint8_t {
    None,
    GaussianBlur,
    VariableBlur,
    DisplacementMap,
    GlassBackground,
    GlassForeground,
};

Subclass subclassOf(const Filter &filter) {
    if (dynamic_cast<const BlurFilter *>(&filter)) {
        return Subclass::GaussianBlur;
    }
    if (dynamic_cast<const VariableBlurFilter *>(&filter)) {
        return Subclass::VariableBlur;
    }
    if (dynamic_cast<const DisplacementMapFilter *>(&filter)) {
        return Subclass::DisplacementMap;
    }
    if (dynamic_cast<const GlassBackgroundFilter *>(&filter)) {
        return Subclass::GlassBackground;
    }
    if (dynamic_cast<const GlassForegroundFilter *>(&filter)) {
        return Subclass::GlassForeground;
    }
    return Subclass::None;
}

bool isOpacityCommutative(Subclass subclass, const Filter &filter) {
    switch (subclass) {
    case Subclass::GaussianBlur:
        return !static_cast<const BlurFilter &>(filter).normalizesEdges();
    case Subclass::VariableBlur:
        return !static_cast<const VariableBlurFilter &>(filter).normalizesEdges();
    default:
        return false;
    }
}

bool isOneToOne(const Filter &filter) {
    if (const auto *vibrant = dynamic_cast<const VibrantColorMatrixFilter *>(&filter)) {
        return !vibrant->backdropAware();
    }
    return dynamic_cast<const OpacityPairFilter *>(&filter) != nullptr ||
           dynamic_cast<const LuminanceCurveMapFilter *>(&filter) != nullptr;
}

bool isPrimitiveOpacityCommutative(const Filter &filter) {
    return dynamic_cast<const VibrantColorMatrixFilter *>(&filter) != nullptr ||
           dynamic_cast<const LuminanceCurveMapFilter *>(&filter) != nullptr;
}

bool isPrepared(const Filter &filter) {
    if (const auto *displacement = dynamic_cast<const DisplacementMapFilter *>(&filter)) {
        return displacement->amount() != 0 || displacement->map() != nullptr;
    }
    return !filter.isIdentity();
}

ColorMatrix biasMatrix(float red, float green, float blue) {
    ColorMatrix matrix;
    matrix.m15 = red;
    matrix.m25 = green;
    matrix.m35 = blue;
    return matrix;
}

} // namespace

std::array<float, 4> multiplyDrawColor(const std::array<float, 4> &color, const std::array<float, 4> &factor) {
    std::array<float, 4> result;
    for (size_t index = 0; index < 4; ++index) {
        result[index] = factor[index] * color[index];
    }
    return result;
}

void addPrimitiveFilter(FilterChain &chain, std::shared_ptr<Filter> filter, bool extraFilter) {
    FilterChainNode node;
    node.filter = std::move(filter);
    node.extraFilter = extraFilter;
    chain.nodes.push_back(std::move(node));
}

void addColorMatrix(FilterChain &chain, const ColorMatrix &matrix, ColorMatrixMode mode) {
    if (matrix.isIdentity()) {
        return;
    }
    if (!chain.nodes.empty()) {
        auto &head = chain.nodes.back();
        if (head.colorMatrix) {
            if (head.colorMatrixMode == mode) {
                head.colorMatrix = concat(matrix, *head.colorMatrix);
                return;
            }
        } else if (head.filter && mode == ColorMatrixMode::Unpremultiplied &&
                   subclassOf(*head.filter) == Subclass::GaussianBlur) {
            head.colorMatrix = matrix;
            head.colorMatrixMode = mode;
            return;
        }
    }
    FilterChainNode node;
    node.colorMatrix = matrix;
    node.colorMatrixMode = mode;
    chain.nodes.push_back(std::move(node));
}

void prepareOneFilter(FilterChain &chain, const std::shared_ptr<Filter> &filter, FilterArray array, bool extraFilter) {
    if (!filter || !isPrepared(*filter)) {
        return;
    }
    // A filter is first, and may fold, while the chain is empty; never among background filters.
    const bool folds = array == FilterArray::Filters && chain.nodes.empty();
    if (const Subclass subclass = subclassOf(*filter); subclass != Subclass::None) {
        addPrimitiveFilter(chain, filter, false);
        return;
    }
    if (const auto *colorMatrix = dynamic_cast<const ColorMatrixFilter *>(filter.get())) {
        // Color matrix in either unpremultiplied or premultiplied mode.
        const ColorMatrix matrix = colorMatrix->colorMatrix();
        const ColorMatrixMode mode =
            colorMatrix->premultipliedValues() ? ColorMatrixMode::Premultiplied : ColorMatrixMode::Unpremultiplied;
        if (!folds || mode != ColorMatrixMode::Unpremultiplied || !matrix.isDiagonal()) {
            addColorMatrix(chain, matrix, mode);
            return;
        }
        const float alpha = matrix.m44;
        chain.foldedColors.push_back({matrix.m11 * alpha, matrix.m22 * alpha, matrix.m33 * alpha, alpha});
        if (alpha != 1.0f) {
            chain.foldSetsOpacityFlags = true;
        }
        return;
    }
    if (const auto *multiply = dynamic_cast<const MultiplyColorFilter *>(filter.get())) {
        // Multiply by premultiplied constant color.
        const Color color = multiply->premultipliedColor();
        const std::array<float, 4> factor{color.red, color.green, color.blue, color.alpha};
        if (factor == std::array<float, 4>{1, 1, 1, 1}) {
            return;
        }
        if (folds) {
            chain.foldedColors.push_back(factor);
            if (factor[3] != 1.0f) {
                chain.foldSetsOpacityFlags = true;
            }
            return;
        }
        float red = color.red;
        float green = color.green;
        float blue = color.blue;
        if (color.alpha > 0) {
            const float reciprocal = 1.0f / color.alpha;
            red *= reciprocal;
            green *= reciprocal;
            blue *= reciprocal;
        }
        ColorMatrix matrix;
        matrix.m11 = red;
        matrix.m22 = green;
        matrix.m33 = blue;
        matrix.m44 = color.alpha;
        addColorMatrix(chain, matrix, ColorMatrixMode::Unpremultiplied);
        return;
    }
    if (const auto *add = dynamic_cast<const ColorAddFilter *>(filter.get())) {
        // Add premultiplied RGB bias; skip zero color.
        const Color color = add->premultipliedColor();
        if (color.red == 0 && color.green == 0 && color.blue == 0) {
            return;
        }
        addColorMatrix(chain, biasMatrix(color.red, color.green, color.blue), ColorMatrixMode::Unpremultiplied);
        return;
    }
    if (const auto *brightness = dynamic_cast<const ColorBrightnessFilter *>(filter.get())) {
        // Uniform RGB bias; skip zero amount.
        const float amount = static_cast<float>(brightness->amount());
        if (amount == 0) {
            return;
        }
        addColorMatrix(chain, biasMatrix(amount, amount, amount), ColorMatrixMode::Unpremultiplied);
        return;
    }
    // Pointwise and specialized primitive filters (vibrant matrix, alpha threshold, opacity pair, etc.).
    addPrimitiveFilter(chain, filter, extraFilter);
}

const VibrantColorMatrixFilter *vibrantCoverageFilter(const Layer &layer) {
    if (layer.capturesBackdrop() || layer.filters().size() != 1) {
        return nullptr;
    }
    return dynamic_cast<const VibrantColorMatrixFilter *>(layer.filters().front().get());
}

bool hasUnbuiltVibrantFilter(const Layer &layer) {
    if (layer.capturesBackdrop() || layer.filters().size() < 2) {
        return false;
    }
    return std::any_of(layer.filters().begin(), layer.filters().end(), [](const auto &filter) {
        return dynamic_cast<const VibrantColorMatrixFilter *>(filter.get()) != nullptr;
    });
}

bool canFilterInPlace(const FilterChainNode &node) {
    if (node.colorMatrix) {
        return !node.filter;
    }
    return node.filter && isOneToOne(*node.filter);
}

FilterChain prepareFilters(const std::vector<std::shared_ptr<Filter>> &filters, FilterArray array, size_t start) {
    FilterChain chain;
    for (size_t index = start; index < filters.size(); ++index) {
        prepareOneFilter(chain, filters[index], array, false);
    }
    const bool inPlace = std::all_of(chain.nodes.begin(), chain.nodes.end(), [](const auto &node) {
        return canFilterInPlace(node);
    });
    for (size_t index = 0; index < chain.nodes.size(); ++index) {
        auto &node = chain.nodes[index];
        node.allowsInPlace = inPlace && index + 1 < chain.nodes.size();
        if (node.colorMatrix && !node.colorMatrix->isAlphaIdentity()) {
            chain.notOpacityCommutative = true;
        } else if (node.filter) {
            const Subclass subclass = subclassOf(*node.filter);
            if (subclass != Subclass::None ? !isOpacityCommutative(subclass, *node.filter)
                                           : !isPrimitiveOpacityCommutative(*node.filter)) {
                chain.notOpacityCommutative = true;
            }
        }
        if ((node.colorMatrix && !node.colorMatrix->isDiagonal()) ||
            (node.filter && !node.colorMatrix && subclassOf(*node.filter) == Subclass::None)) {
            chain.notPerChannel = true;
        }
    }
    return chain;
}

} // namespace ipr::rendering
