//
//  Created by ktiays on 2026/10/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Scene/ColorMatrix.h"
#include "Scene/Filter.h"
#include "Scene/VibrantColorMatrixFilter.h"
#include <array>
#include <memory>
#include <optional>
#include <vector>

namespace ipr::rendering {

/// One node of a layer's filter chain. A node holds a render filter (such as Gaussian blur or a
/// primitive filter), a color matrix, or both (a matrix appended to a Gaussian blur).
/// A sequence of filter nodes in application order.
struct FilterChainNode {
    /// The render filter; null for a matrix node.
    std::shared_ptr<Filter> filter;
    /// The color matrix: a matrix node's, or one appended to the node's Gaussian blur.
    std::optional<ColorMatrix> colorMatrix;
    ColorMatrixMode colorMatrixMode = ColorMatrixMode::Unpremultiplied;
    bool extraFilter = false;
    bool allowsInPlace = false;
};

/// What preparing a layer's filters derives: the chain in the order it is applied,
/// the layer flags the chain sets, and the color the fold multiplies into the layer node's draw color.
struct FilterChain {
    /// The nodes from the first applied (reading the layer's rendered subtree) to the last.
    std::vector<FilterChainNode> nodes;
    bool notOpacityCommutative = false;
    bool notPerChannel = false;
    /// The factors, in order, that a first diagonal `colorMatrix` or a first `multiplyColor` folded into
    /// the layer node's draw color. A filter is first while the chain is empty, so consecutive leading folds each
    /// multiply the color (`multiplyDrawColor`).
    std::vector<std::array<float, 4>> foldedColors;
    bool foldSetsOpacityFlags = false;

    bool empty() const { return nodes.empty(); }
};

/// Which filter array is prepared: a layer's `filters`, or background filters (which never fold
/// into the node color).
enum class FilterArray : uint8_t {
    Filters,
    BackgroundFilters,
};

void addPrimitiveFilter(FilterChain &chain, std::shared_ptr<Filter> filter, bool extraFilter);

void addColorMatrix(FilterChain &chain, const ColorMatrix &matrix, ColorMatrixMode mode);

void prepareOneFilter(FilterChain &chain, const std::shared_ptr<Filter> &filter, FilterArray array, bool extraFilter);

FilterChain prepareFilters(const std::vector<std::shared_ptr<Filter>> &filters, FilterArray array, size_t start = 0);

/// The chain of a layer's `filters`.
inline FilterChain prepareFilters(const Layer &layer) {
    return prepareFilters(layer.filters(), FilterArray::Filters);
}

bool canFilterInPlace(const FilterChainNode &node);

/// The filter of an ordinary layer (not a `BackdropLayer`) whose only filter is a vibrant color
/// matrix: the layer draws the matrix applied to what lies beneath it, with its own rendered subtree
/// as coverage. Null for any other layer.
const VibrantColorMatrixFilter *vibrantCoverageFilter(const Layer &layer);

bool hasUnbuiltVibrantFilter(const Layer &layer);

std::array<float, 4> multiplyDrawColor(const std::array<float, 4> &color, const std::array<float, 4> &factor);

} // namespace ipr::rendering
