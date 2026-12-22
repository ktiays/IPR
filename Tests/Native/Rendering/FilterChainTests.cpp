//
//  Created by ktiays on 2026/10/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//


#include "Rendering/FilterChain.h"
#include "Rendering/FilterNode.h"
#include "Rendering/FrameBuilder.h"
#include "Rendering/PointwiseFilterRender.h"
#include "Rendering/SurfaceRegistry.h"
#include "Scene/AlphaThresholdFilter.h"
#include "Scene/BlurFilter.h"
#include "Scene/ChromaticAberrationFilter.h"
#include "Scene/ColorAddFilter.h"
#include "Scene/ColorBrightnessFilter.h"
#include "Scene/ColorMatrixFilter.h"
#include "Scene/DisplacementMapFilter.h"
#include "Scene/GlassBackgroundFilter.h"
#include "Scene/LuminanceColorMapFilter.h"
#include "Scene/ImageContent.h"
#include "Scene/MultiplyColorFilter.h"
#include "Scene/OpacityPairFilter.h"
#include "Scene/VariableBlurFilter.h"
#include "Scene/VibrantColorMatrixFilter.h"
#include <array>
#include <bit>
#include <cmath>

#include "Support/TestSupport.h"

using namespace ipr;
using namespace ipr::rendering;

namespace {

std::shared_ptr<ColorMatrixFilter> matrixFilter(ColorMatrix matrix, bool premultiplied = false) {
    auto filter = std::make_shared<ColorMatrixFilter>();
    filter->setColorMatrix(matrix);
    filter->setPremultipliedValues(premultiplied);
    return filter;
}

ColorMatrix swapRedGreen() {
    ColorMatrix matrix;
    matrix.m11 = 0;
    matrix.m12 = 1;
    matrix.m21 = 1;
    matrix.m22 = 0;
    return matrix;
}

std::shared_ptr<BlurFilter> blur(double radius) {
    auto filter = std::make_shared<BlurFilter>();
    filter->setRadius(radius);
    return filter;
}

// MARK: - Unit 2: chain preparation

// Identity filters produce no chain nodes.
void identityFiltersAreDropped() {
    auto add = std::make_shared<ColorAddFilter>();
    auto brightness = std::make_shared<ColorBrightnessFilter>();
    auto multiply = std::make_shared<MultiplyColorFilter>();
    auto displacement = std::make_shared<DisplacementMapFilter>();
    const auto chain = prepareFilters({blur(0), matrixFilter({}), add, brightness, multiply, displacement},
        FilterArray::Filters);
    CHECK(chain.empty());
    CHECK(chain.foldedColors.empty() && !chain.foldSetsOpacityFlags);
    CHECK(!chain.notOpacityCommutative && !chain.notPerChannel);
    // A displacement with a map masks by the map's coverage at any amount, so it is never an identity.
    auto mask = std::make_shared<DisplacementMapFilter>();
    mask->setMap(std::make_shared<Layer>());
    const auto masked = prepareFilters({mask}, FilterArray::Filters);
    CHECK(masked.nodes.size() == 1 && masked.nodes.front().filter == mask);
}

// Consecutive matrices of one mode become one node by `concat`; matrices of two modes two nodes.
void matricesOfOneModeMerge() {
    ColorMatrix scale;
    scale.m12 = 0.25f;
    auto add = std::make_shared<ColorAddFilter>();
    add->setColor({1, 0.5, 0, 0.5});
    auto chain = prepareFilters({matrixFilter(swapRedGreen()), add, matrixFilter(scale)}, FilterArray::Filters);
    CHECK(chain.nodes.size() == 1);
    CHECK(chain.nodes[0].colorMatrix && !chain.nodes[0].filter);
    ColorMatrix bias;
    bias.m15 = 0.5f;
    bias.m25 = 0.25f;
    CHECK(*chain.nodes[0].colorMatrix == concat(scale, concat(bias, swapRedGreen())));
    CHECK(chain.notOpacityCommutative == false && chain.notPerChannel);
    chain = prepareFilters({matrixFilter(swapRedGreen()), matrixFilter(scale, true)}, FilterArray::Filters);
    CHECK(chain.nodes.size() == 2);
    CHECK(chain.nodes[0].colorMatrixMode == ColorMatrixMode::Unpremultiplied);
    CHECK(chain.nodes[1].colorMatrixMode == ColorMatrixMode::Premultiplied);
    // Every node is a matrix: each but the last draws in place.
    CHECK(chain.nodes[0].allowsInPlace && !chain.nodes[1].allowsInPlace);
}

// An unpremultiplied matrix after a Gaussian blur is appended to it; after a variable blur, or in the
// premultiplied mode, it is a node of its own.
void matrixAfterGaussianIsAppended() {
    auto gaussian = blur(2);
    auto chain = prepareFilters({gaussian, matrixFilter(swapRedGreen()), matrixFilter(swapRedGreen())}, FilterArray::Filters);
    CHECK(chain.nodes.size() == 1);
    CHECK(chain.nodes[0].filter == gaussian && chain.nodes[0].colorMatrix);
    CHECK(*chain.nodes[0].colorMatrix == concat(swapRedGreen(), swapRedGreen()));
    CHECK(!chain.nodes[0].allowsInPlace);
    chain = prepareFilters({gaussian, matrixFilter(swapRedGreen(), true)}, FilterArray::Filters);
    CHECK(chain.nodes.size() == 2 && !chain.nodes[0].colorMatrix);
    auto variable = std::make_shared<VariableBlurFilter>();
    chain = prepareFilters({variable, matrixFilter(swapRedGreen())}, FilterArray::Filters);
    CHECK(chain.nodes.size() == 2 && chain.nodes[0].filter == variable && !chain.nodes[0].colorMatrix);
}

// Chain flags distinguish opacity-commutativity and per-channel linearity.
void chainFlags() {
    auto chain = prepareFilters({blur(2)}, FilterArray::Filters);
    CHECK(!chain.notOpacityCommutative && !chain.notPerChannel);
    auto normalized = blur(2);
    normalized->setNormalizesEdges(true);
    chain = prepareFilters({normalized}, FilterArray::Filters);
    CHECK(chain.notOpacityCommutative && !chain.notPerChannel);
    auto displacement = std::make_shared<DisplacementMapFilter>();
    displacement->setAmount(4);
    chain = prepareFilters({displacement}, FilterArray::Filters);
    CHECK(chain.notOpacityCommutative);
    chain = prepareFilters({std::make_shared<VibrantColorMatrixFilter>()}, FilterArray::Filters);
    CHECK(!chain.notOpacityCommutative && chain.notPerChannel);
    chain = prepareFilters({std::make_shared<AlphaThresholdFilter>()}, FilterArray::Filters);
    CHECK(chain.notOpacityCommutative && chain.notPerChannel);
    ColorMatrix alpha;
    alpha.m44 = 0.5f;
    chain = prepareFilters({blur(1), matrixFilter(alpha)}, FilterArray::Filters);
    CHECK(chain.notOpacityCommutative && !chain.notPerChannel);
}

// A chain that holds a filter that is not one to one filters nothing in place.
void inPlaceNeedsEveryNodeOneToOne() {
    auto pair = std::make_shared<OpacityPairFilter>();
    auto chain = prepareFilters({std::make_shared<VibrantColorMatrixFilter>(), matrixFilter(swapRedGreen())},
        FilterArray::Filters);
    CHECK(chain.nodes.size() == 2 && chain.nodes[0].allowsInPlace && !chain.nodes[1].allowsInPlace);
    chain = prepareFilters({matrixFilter(swapRedGreen()), blur(2), matrixFilter(swapRedGreen(), true)},
        FilterArray::Filters);
    CHECK(chain.nodes.size() == 3);
    for (const auto &node : chain.nodes) {
        CHECK(!node.allowsInPlace);
    }
    CHECK(canFilterInPlace(chain.nodes[0]) && !canFilterInPlace(chain.nodes[1]));
    FilterChainNode threshold;
    threshold.filter = std::make_shared<AlphaThresholdFilter>();
    CHECK(!canFilterInPlace(threshold));
}

void concatComposesMatrices() {
    ColorMatrix a{0.3f, 0.7f, -0.1f, 0.2f, 0.05f, 0.11f, 0.9f, 0.13f, -0.3f, 0.2f, 0.17f, 0.23f, 1.1f, 0.4f, -0.25f,
        0.31f, 0.29f, 0.37f, 0.8f, 0.1f};
    ColorMatrix b{1.3f, -0.2f, 0.41f, 0.7f, 0.33f, 0.19f, 0.57f, 0.61f, -0.43f, 0.09f, 0.71f, 0.27f, 0.3f, 0.5f, 0.15f,
        0.6f, 0.21f, 0.83f, 0.44f, -0.07f};
    const auto out = std::bit_cast<std::array<float, 20>>(concat(a, b));
    const auto av = std::bit_cast<std::array<float, 20>>(a);
    const auto bv = std::bit_cast<std::array<float, 20>>(b);
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            double expected = 0.0;
            for (int k = 0; k < 4; ++k) {
                expected += static_cast<double>(av[5 * i + k]) * static_cast<double>(bv[5 * k + j]);
            }
            CHECK_NEAR(out[5 * i + j], static_cast<float>(expected), 1e-6f);
        }
        double bias = static_cast<double>(av[5 * i + 4]);
        for (int k = 0; k < 4; ++k) {
            bias += static_cast<double>(av[5 * i + k]) * static_cast<double>(bv[5 * k + 4]);
        }
        CHECK_NEAR(out[5 * i + 4], static_cast<float>(bias), 1e-6f);
    }
    CHECK(concat(ColorMatrix{}, b) == b);
    CHECK(concat(a, ColorMatrix{}) == a);
}

// MARK: - Unit 3: the fold into the node color

// The context menu's fade: a first `multiplyColor` folds into the draw color and the blur is the only
// node. Its alpha sets the opacity flags.
void firstMultiplyColorFolds() {
    auto fade = std::make_shared<MultiplyColorFilter>();
    fade->setColor({1, 1, 1, 0.5});
    auto gaussian = blur(6);
    auto chain = prepareFilters({fade, gaussian}, FilterArray::Filters);
    CHECK(chain.nodes.size() == 1 && chain.nodes[0].filter == gaussian && !chain.nodes[0].colorMatrix);
    CHECK(chain.foldedColors.size() == 1);
    CHECK((chain.foldedColors[0] == std::array<float, 4>{0.5f, 0.5f, 0.5f, 0.5f}));
    CHECK(chain.foldSetsOpacityFlags);
    // After another filter, or among background filters, it is a matrix of the straight color.
    chain = prepareFilters({gaussian, fade}, FilterArray::Filters);
    CHECK(chain.nodes.size() == 1 && chain.nodes[0].colorMatrix && chain.foldedColors.empty());
    CHECK(chain.nodes[0].colorMatrix->m11 == 1 && chain.nodes[0].colorMatrix->m44 == 0.5f);
    chain = prepareFilters({fade, gaussian}, FilterArray::BackgroundFilters);
    CHECK(chain.nodes.size() == 2 && chain.foldedColors.empty() && !chain.foldSetsOpacityFlags);
}

// A first diagonal unpremultiplied `colorMatrix` folds as (m11 * m44, m22 * m44, m33 * m44, m44);
// with alpha one it sets no opacity flag. A non-diagonal or premultiplied matrix does not fold.
void firstDiagonalMatrixFolds() {
    ColorMatrix tint;
    tint.m11 = 0.5f;
    tint.m22 = 0.25f;
    tint.m33 = 0.1f;
    auto chain = prepareFilters({matrixFilter(tint)}, FilterArray::Filters);
    CHECK(chain.empty());
    CHECK((chain.foldedColors.at(0) == std::array<float, 4>{0.5f, 0.25f, 0.1f, 1.0f}));
    CHECK(!chain.foldSetsOpacityFlags);
    tint.m44 = 0.3f;
    chain = prepareFilters({matrixFilter(tint), matrixFilter(tint)}, FilterArray::Filters);
    CHECK(chain.empty() && chain.foldedColors.size() == 2 && chain.foldSetsOpacityFlags);
    CHECK(chain.foldedColors[0][0] == 0.5f * 0.3f && chain.foldedColors[0][3] == 0.3f);
    chain = prepareFilters({matrixFilter(tint, true)}, FilterArray::Filters);
    CHECK(chain.nodes.size() == 1 && chain.foldedColors.empty());
    chain = prepareFilters({matrixFilter(swapRedGreen()), matrixFilter(tint)}, FilterArray::Filters);
    CHECK(chain.nodes.size() == 1 && chain.foldedColors.empty());
    const auto color = multiplyDrawColor({1, 1, 1, 0.5f}, {0.1f, 0.2f, 0.3f, 0.4f});
    CHECK(color[0] == 0.1f && color[3] == 0.4f * 0.5f);
}

// MARK: - Unit 4: filter nodes

void filterNodeSurfaces() {
    FilterChainNode matrix;
    matrix.colorMatrix = swapRedGreen();
    CHECK(!(FilterNode{&matrix, BlendFunction::SourceOver}.needsSurface()));
    CHECK(!(FilterNode{&matrix, BlendFunction::DestinationOut}.needsSurface()));
    CHECK((FilterNode{&matrix, BlendFunction::Copy}.needsSurface()));
    CHECK((FilterNode{&matrix, BlendFunction::DestinationIn}.needsSurface()));
    FilterChainNode gaussian;
    gaussian.filter = blur(2);
    CHECK(!(FilterNode{&gaussian, BlendFunction::SourceOver}.needsSurface()));
    CHECK((FilterNode{&gaussian, BlendFunction::SourceOver, true}.needsSurface()));
    FilterChainNode displacement;
    displacement.filter = std::make_shared<DisplacementMapFilter>();
    CHECK(!(FilterNode{&displacement, BlendFunction::DestinationOut}.needsSurface()));
    CHECK((FilterNode{&displacement, BlendFunction::Plus}.needsSurface()));
    FilterChainNode threshold;
    threshold.filter = std::make_shared<AlphaThresholdFilter>();
    CHECK(!(FilterNode{&threshold, BlendFunction::SourceOver}.needsSurface()));
    CHECK((FilterNode{&threshold, BlendFunction::Plus}.needsSurface()));
    FilterChainNode vibrant;
    vibrant.filter = std::make_shared<VibrantColorMatrixFilter>();
    CHECK(!(FilterNode{&vibrant, BlendFunction::Plus}.needsSurface()));
    CHECK(blendFunction(CompositingMode::SourceOver) == BlendFunction::SourceOver);
    CHECK(blendFunction(CompositingMode::DestinationOut) == BlendFunction::DestinationOut);
}

void filterNodeRegions() {
    Layer layer;
    layer.setBounds({0, 0, 100, 50});
    FilterChainNode gaussian;
    auto filter = blur(5);
    gaussian.filter = filter;
    const FilterNode node{&gaussian};
    CHECK(node.computeDod({10, 10, 20, 20}, layer) == Rect(-5, -5, 50, 50));
    CHECK(node.propagateRoi({10, 10, 20, 20}, layer, 1) == Rect(-5, -5, 50, 50));
    filter->setHardEdges(true);
    CHECK(node.computeDod({10, 10, 20, 20}, layer) == Rect(0, 0, 45, 45));
    // The request is bounded first, then grown.
    CHECK(node.propagateRoi({-20, -20, 30, 30}, layer, 1) == Rect(-15, -15, 40, 40));
    filter->setHardEdges(false);
    filter->setInputBounds(Rect(5, 5, 10, 10));
    CHECK(node.computeDod({0, 0, 20, 20}, layer) == Rect(5, 5, 10, 10));
    FilterChainNode matrix;
    matrix.colorMatrix = swapRedGreen();
    CHECK(FilterNode{&matrix}.computeDod({1, 2, 3, 4}, layer) == Rect(1, 2, 3, 4));
    CHECK(FilterNode{&matrix}.propagateRoi({1, 2, 3, 4}, layer, 1) == Rect(1, 2, 3, 4));
    FilterChainNode threshold;
    threshold.filter = std::make_shared<AlphaThresholdFilter>();
    CHECK(FilterNode{&threshold}.propagateRoi({1, 2, 3, 4}, layer, 0.5) == Rect(0.5, 1.5, 4, 5));
    CHECK(FilterNode{&threshold}.computeDod({1, 2, 3, 4}, layer) == Rect(1, 2, 3, 4));
}

void compositingModesMapToBlendFunctions() {
    CHECK(blendFunction(CompositingMode::DestinationIn) == BlendFunction::DestinationIn);
    CHECK(blendFunction(CompositingMode::Multiply) == BlendFunction::Multiply);
    CHECK(needsTransparentSource(CompositingMode::DestinationIn));
    CHECK(needsTransparentSource(CompositingMode::Multiply));
    CHECK(!needsTransparentSource(CompositingMode::SourceOver));
    CHECK(!needsTransparentSource(CompositingMode::DestinationOut));
    for (const BlendFunction function : {
             BlendFunction::Clear,
             BlendFunction::Copy,
             BlendFunction::SourceIn,
             BlendFunction::SourceOut,
             BlendFunction::DestinationIn,
             BlendFunction::DestinationAtop,
             BlendFunction::Subtract,
             BlendFunction::Multiply,
         }) {
        CHECK(needsTransparentSource(function));
    }
    for (const BlendFunction function : {
             BlendFunction::SourceOver,
             BlendFunction::DestinationOut,
             BlendFunction::Plus,
         }) {
        CHECK(!needsTransparentSource(function));
    }
    // A color matrix as the last node of such a layer takes a surface instead of drawing into the destination.
    FilterChainNode matrix;
    matrix.colorMatrix = swapRedGreen();
    CHECK((FilterNode{&matrix, BlendFunction::Multiply}.needsSurface()));
    Layer layer;
    CHECK(layer.setCompositingMode(CompositingMode::DestinationIn));
    CHECK(layer.compositingMode() == CompositingMode::DestinationIn);
    CHECK(layer.setCompositingMode(CompositingMode::Multiply));
    CHECK(layer.compositingMode() == CompositingMode::Multiply);
}

// Contrast matrix: `amount` on the diagonal and `0.5 * (1 - amount)` as the RGB bias.
void contrastMatrix() {
    CHECK(ColorMatrix::contrast(1).isIdentity());
    const ColorMatrix matrix = ColorMatrix::contrast(2.22f);
    const float bias = 0.5f * (1.0f - 2.22f);
    CHECK(matrix.m11 == 2.22f && matrix.m22 == 2.22f && matrix.m33 == 2.22f && matrix.m44 == 1);
    CHECK_NEAR(matrix.m15, bias, 1e-6f);
    CHECK_NEAR(matrix.m25, bias, 1e-6f);
    CHECK_NEAR(matrix.m35, bias, 1e-6f);
    CHECK(matrix.m45 == 0);
    CHECK(matrix.m12 == 0 && matrix.m13 == 0 && matrix.m14 == 0 && matrix.m21 == 0 && matrix.m23 == 0 && matrix.m24 == 0);
    CHECK(matrix.m31 == 0 && matrix.m32 == 0 && matrix.m34 == 0 && matrix.m41 == 0 && matrix.m42 == 0 && matrix.m43 == 0);
    auto identity = std::make_shared<ColorMatrixFilter>();
    identity->setColorMatrix(ColorMatrix::contrast(1));
    CHECK(identity->isIdentity());
    // Applied to straight (unpremultiplied) color by default.
    auto filter = std::make_shared<ColorMatrixFilter>();
    filter->setColorMatrix(ColorMatrix::contrast(2));
    CHECK(!filter->premultipliedValues());
}

void chromaticAberrationRegions() {
    ChromaticAberrationFilter filter;
    CHECK(filter.isIdentity());
    CHECK(filter.setRedOffset({-3, 0}));
    CHECK(filter.setGreenOffset({0, 2}));
    CHECK(filter.setBlueOffset({3, -1}));
    CHECK(!filter.setRedOffset({NAN, 0}));
    CHECK(!filter.isIdentity());
    CHECK(filter.offsetRange() == (std::array<float, 4>{-3, -1, 3, 2}));
    CHECK(filter.outputBounds({16, 16, 64, 64}) == Rect(13, 15, 70, 67));
    Layer layer;
    FilterChainNode node;
    node.filter = std::make_shared<ChromaticAberrationFilter>(filter);
    CHECK(FilterNode{&node}.computeDod({16, 16, 64, 64}, layer) == Rect(13, 15, 70, 67));
    CHECK(FilterNode{&node}.propagateRoi({16, 16, 64, 64}, layer, 0.5) == Rect(12, 13, 72, 69));
    // The inset applies to the grown rectangle, which an empty request becomes.
    CHECK(FilterNode{&node}.propagateRoi({16, 16, 0, 0}, layer, 0.5) == Rect(12, 13, 8, 5));
    ChromaticAberrationFilter vertical;
    vertical.setGreenOffset({0, 2});
    // A rectangle that stays empty is not inset.
    CHECK(vertical.regionOfInterest({16, 16, 0, 0}) == Rect(16, 14, 0, 2));
    CHECK(!(FilterNode{&node, BlendFunction::SourceOver}.needsSurface()));
    CHECK((FilterNode{&node, BlendFunction::SourceOver, true}.needsSurface()));
    CHECK(filter.carriesAxisScale() && !filter.generatesPixelsWithoutInput());
}

// MARK: - Unit 5: color-matrix emission

void colorOperationPerShape() {
    ColorMatrix diagonal;
    diagonal.m11 = 0.5f;
    diagonal.m44 = 0.5f;
    auto draw = colorMatrixFunction(diagonal, false, ColorMatrixMode::Unpremultiplied);
    CHECK(draw.operation == ColorOperation::Modulate);
    CHECK((draw.color == std::array<float, 4>{0.25f, 0.5f, 0.5f, 0.5f}));
    // A diagonal outside [0, 1] draws through a matrix form.
    diagonal.m11 = 2;
    draw = colorMatrixFunction(diagonal, false, ColorMatrixMode::Unpremultiplied);
    CHECK(draw.operation == ColorOperation::Matrix3x3BiasAlphaScale && draw.color[3] == 0.5f);
    draw = colorMatrixFunction(swapRedGreen(), false, ColorMatrixMode::Unpremultiplied);
    CHECK(draw.operation == ColorOperation::Matrix3x3);
    CHECK((draw.columns[0] == std::array<float, 4>{0, 1, 0, 0}) && (draw.columns[1] == std::array<float, 4>{1, 0, 0, 0}));
    ColorMatrix bias = swapRedGreen();
    bias.m25 = 0.25f;
    draw = colorMatrixFunction(bias, false, ColorMatrixMode::Unpremultiplied);
    CHECK(draw.operation == ColorOperation::Matrix3x3BiasAlphaScale && draw.color[3] == 1);
    CHECK((draw.columns[4] == std::array<float, 4>{0, 0.25f, 0, 0}));
    // An opaque identity draws through the 3 × 3 form only over an opaque surface.
    ColorMatrix opaque = swapRedGreen();
    opaque.m44 = 0;
    opaque.m45 = 1;
    CHECK(colorMatrixFunction(opaque, true, ColorMatrixMode::Unpremultiplied).operation == ColorOperation::Matrix3x3Bias);
    CHECK(colorMatrixFunction(opaque, false, ColorMatrixMode::Unpremultiplied).operation == ColorOperation::Matrix4x4Bias);
    CHECK(colorMatrixFunction(opaque, false, ColorMatrixMode::Premultiplied).operation ==
        ColorOperation::Matrix4x4BiasPremultiplied);
    ColorMatrix alphaFromRed;
    alphaFromRed.m41 = 1;
    alphaFromRed.m44 = 0;
    CHECK(colorMatrixFunction(alphaFromRed, true, ColorMatrixMode::Unpremultiplied).operation == ColorOperation::Matrix4x4Bias);
}

void emitColorMatrixAppliesTheDrawColor() {
    auto draw = emitColorMatrix(swapRedGreen(), ColorMatrixMode::Unpremultiplied, {0.5f, 0.5f, 0.5f, 0.5f}, false);
    // The alpha row times 0.5 makes it an alpha scale: the 3 × 3 form with the alpha in the color.
    CHECK(draw.operation == ColorOperation::Matrix3x3BiasAlphaScale);
    CHECK(draw.color[3] == 0.5f);
    CHECK((draw.columns[0] == std::array<float, 4>{0, 1, 0, 0}) && (draw.columns[3] == std::array<float, 4>{0, 0, 0, 0.5f}));
    draw = emitColorMatrix(swapRedGreen(), ColorMatrixMode::Unpremultiplied, {0.25f, 0.5f, 0.5f, 0.5f}, false);
    CHECK(draw.columns[1][0] == 0.5f && draw.columns[0][1] == 1);
    draw = emitColorMatrix(swapRedGreen(), ColorMatrixMode::Unpremultiplied, {1, 1, 1, 1}, false);
    CHECK(draw.operation == ColorOperation::Matrix3x3);
    // A zero alpha zeroes the color rows.
    draw = emitColorMatrix(swapRedGreen(), ColorMatrixMode::Unpremultiplied, {0, 0, 0, 0}, false);
    CHECK(draw.operation == ColorOperation::Modulate && (draw.color == std::array<float, 4>{0, 0, 0, 0}));
}

void luminanceColorMapNodeAndDraw() {
    class MockBackend final : public FilterChainBackend {
    public:
        explicit MockBackend(SurfaceRegistry &registry) : registry_(registry) {
            context_.drawablePixelSize = {16, 16};
            context_.renderScale = 1.0;
        }
        const ipr::RenderContext &context() const override { return context_; }
        std::optional<FilterOutput> applyFilter(const std::shared_ptr<Filter> &, const FilterInputs &) override {
            return std::nullopt;
        }
        std::optional<FilterOutput> drawColorMatrix(const FilterChainNode &, const RenderContent &, bool) override {
            return std::nullopt;
        }
        void releaseSurface(const SurfaceRef &) override {}
        DestinationPrecision destinationPrecision() const override { return DestinationPrecision::Unknown; }
        BlurCapabilities blurCapabilities() const override { return {}; }
        SurfaceRef prepareBlurSource(const RenderContent &, const PixelBounds &) override { return nullptr; }
        SurfaceRef drawBlur(const BlurDraw &) override { return nullptr; }
        SurfaceRef drawVariableBlur(const VariableBlurDraw &) override { return nullptr; }
        SurfaceRef drawPointwiseFilter(const PointwiseFilterDraw &draw) override {
            lastDraw = draw;
            SurfaceDescription description;
            description.requestedWidth = description.allocatedWidth = 16;
            description.requestedHeight = description.allocatedHeight = 16;
            return registry_.add(description, std::make_shared<int>(0));
        }
        SurfaceRef colorMapSurface(const std::shared_ptr<const ImageSource> &source) override {
            if (!source) {
                return nullptr;
            }
            const Size size = source->pixelSize();
            SurfaceDescription description;
            description.requestedWidth = description.allocatedWidth = static_cast<size_t>(std::ceil(size.width));
            description.requestedHeight = description.allocatedHeight = static_cast<size_t>(std::ceil(size.height));
            return registry_.add(description, std::make_shared<int>(0));
        }
        const BackdropChain *backdropChainFor(const SurfaceRef &) const override { return nullptr; }
        SurfaceRef drawGlassBackground(const GlassBackgroundFilterDraw &) override { return nullptr; }
        SurfaceRef drawGlassForeground(const GlassForegroundFilterDraw &) override { return nullptr; }
        bool isPlaceholderSurface(const SurfaceRef &) const override { return false; }
        bool supportsProgrammableBlending() const override { return false; }

        ipr::RenderContext context_;
        SurfaceRegistry &registry_;
        std::optional<PointwiseFilterDraw> lastDraw;
    };

    class DummyRamp final : public ImageSource {
    public:
        Size pixelSize() const override { return {256, 1}; }
        bool rasterize(size_t w, size_t h, Size, std::vector<uint8_t> &out) const override {
            out.assign(w * h * 4, 255);
            return true;
        }
    };

    LuminanceColorMapFilter filter;
    CHECK(pointwiseFilterKind(filter) == PointwiseFilterKind::luminanceColorMap);

    const auto chain = prepareFilters({std::make_shared<LuminanceColorMapFilter>(filter)}, FilterArray::Filters);
    CHECK(chain.nodes.size() == 1);
    CHECK(chain.notOpacityCommutative && chain.notPerChannel);
    CHECK(!canFilterInPlace(chain.nodes[0]));
    CHECK(!(FilterNode{&chain.nodes[0], BlendFunction::SourceOver}.needsSurface()));
    CHECK((FilterNode{&chain.nodes[0], BlendFunction::Plus}.needsSurface()));
    CHECK((FilterNode{&chain.nodes[0], BlendFunction::Copy}.needsSurface()));

    SurfaceRegistry registry;
    SurfaceDescription inputDescription;
    inputDescription.requestedWidth = inputDescription.allocatedWidth = 16;
    inputDescription.requestedHeight = inputDescription.allocatedHeight = 16;
    auto inputContent = std::make_shared<RenderContent>();
    inputContent->surface = registry.add(inputDescription, std::make_shared<int>(0));
    inputContent->encoding = colorEncoding();
    inputContent->frame = {0, 0, 16, 16};
    inputContent->atlasRect = {0, 0, 1, 1};
    inputContent->sampleRect = {0, 0, 1, 1};

    FilterInputs inputs;
    inputs.result = inputContent;

    MockBackend backend(registry);
    DiagnosticGate diagnostics;

    // Nil colorMap keeps hasColorMap == false rather than failing the node.
    filter.setAmount(1.0);
    filter.setAddWhite(2.5);
    auto output = drawPointwiseFilter(filter, inputs, backend, diagnostics);
    CHECK(output.has_value() && backend.lastDraw.has_value());
    const auto *noMapDraw = std::get_if<LuminanceColorMapDraw>(&backend.lastDraw->values);
    CHECK(noMapDraw && !noMapDraw->hasColorMap);
    CHECK(noMapDraw->addColor == (std::array<float, 4>{1.0f, 1.0f, 1.0f, 1.0f}));

    // Bound colorMap + premultiplied addColor binds a 256x1 secondary region.
    filter.setColorMap(std::make_shared<DummyRamp>());
    filter.setOverlayOpacity(0.4);
    filter.setAddColor(Color{1.0f, 0.5f, 0.0f, 0.5f});
    output = drawPointwiseFilter(filter, inputs, backend, diagnostics);
    CHECK(output.has_value() && backend.lastDraw.has_value());
    const auto *mappedDraw = std::get_if<LuminanceColorMapDraw>(&backend.lastDraw->values);
    CHECK(mappedDraw && mappedDraw->hasColorMap);
    CHECK(mappedDraw->amount == 1.0f && mappedDraw->overlayOpacity == 0.4f);
    CHECK(mappedDraw->addColor == (std::array<float, 4>{0.5f, 0.25f, 0.0f, 0.5f}));
    CHECK(backend.lastDraw->secondary != nullptr);
    CHECK(backend.lastDraw->secondaryRegion.framePixelWidth == 256 && backend.lastDraw->secondaryRegion.framePixelHeight == 1);
}

} // namespace

int main() {
    return iprtest::runTests({
        {"identityFiltersAreDropped", identityFiltersAreDropped},
        {"matricesOfOneModeMerge", matricesOfOneModeMerge},
        {"matrixAfterGaussianIsAppended", matrixAfterGaussianIsAppended},
        {"chainFlags", chainFlags},
        {"inPlaceNeedsEveryNodeOneToOne", inPlaceNeedsEveryNodeOneToOne},
        {"concatComposesMatrices", concatComposesMatrices},
        {"firstMultiplyColorFolds", firstMultiplyColorFolds},
        {"firstDiagonalMatrixFolds", firstDiagonalMatrixFolds},
        {"filterNodeSurfaces", filterNodeSurfaces},
        {"filterNodeRegions", filterNodeRegions},
        {"compositingModesMapToBlendFunctions", compositingModesMapToBlendFunctions},
        {"contrastMatrix", contrastMatrix},
        {"chromaticAberrationRegions", chromaticAberrationRegions},
        {"colorOperationPerShape", colorOperationPerShape},
        {"emitColorMatrixAppliesTheDrawColor", emitColorMatrixAppliesTheDrawColor},
        {"luminanceColorMapNodeAndDraw", luminanceColorMapNodeAndDraw},
    });
}
