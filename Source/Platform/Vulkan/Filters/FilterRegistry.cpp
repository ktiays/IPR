//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Vulkan/Filters/FilterRegistry.h"
#include "Rendering/FilterNode.h"
#include <array>
#include <cstddef>
#include <mutex>
#include <span>
#include <type_traits>
#include <variant>
#include <vector>

namespace ipr::vulkan {

using rendering::FilterInputs;
using rendering::FilterOutput;
using rendering::RenderContent;
using Kind = FilterPipelines::Kind;

namespace {

struct ColorMatrixParameters {
    InputRegionData input;
    std::array<std::array<float, 4>, 5> columns{};
    std::array<float, 4> color{};
    uint32_t operation = 0;
    std::array<uint32_t, 3> padding{};
};
static_assert(sizeof(ColorMatrixParameters) == 160, "std430 layout of ColorMatrixParameters");

struct OpacityPairParameters {
    InputRegionData input;
    float amount = 0;
    float transparentAmount = 0;
    std::array<float, 2> padding{};
};
static_assert(sizeof(OpacityPairParameters) == 64, "std430 layout of OpacityPairParameters");

struct AlphaThresholdParameters {
    InputRegionData input;
    std::array<float, 4> color{};
    float amount = 0;
    std::array<float, 3> padding{};
};
static_assert(sizeof(AlphaThresholdParameters) == 80, "std430 layout of AlphaThresholdParameters");

struct AlphaSmoothThresholdParameters {
    InputRegionData input;
    std::array<float, 4> color{};
    float start = 0;
    float inverseRange = 0;
    float amount = 0;
    float padding = 0;
};
static_assert(sizeof(AlphaSmoothThresholdParameters) == 80, "std430 layout of AlphaSmoothThresholdParameters");

struct DisplacementParameters {
    InputRegionData input;
    std::array<float, 4> mapAtlasRect{};
    std::array<float, 4> mapSampleRect{};
    std::array<float, 2> mapFrameMin{};
    std::array<float, 2> mapFrameMax{};
    std::array<float, 2> amount{};
    int32_t hasMap = 0;
    int32_t padding = 0;
};
static_assert(sizeof(DisplacementParameters) == 112, "std430 layout of DisplacementParameters");

struct VibrantParameters {
    InputRegionData input;
    std::array<float, 4> coverageAtlasRect{};
    std::array<float, 4> coverageSampleRect{};
    std::array<float, 2> coverageFrameMin{};
    std::array<float, 2> coverageFrameMax{};
    std::array<float, 4> red{};
    std::array<float, 4> green{};
    std::array<float, 4> blue{};
    std::array<float, 4> alpha{};
    std::array<float, 4> bias{};
    float clampLimit = 0;
    int32_t preservesHue = 0;
    int32_t hasCoverage = 0;
    int32_t padding = 0;
};
static_assert(sizeof(VibrantParameters) == 192, "std430 layout of VibrantParameters");

struct LuminanceCurveMapParameters {
    InputRegionData input;
    std::array<float, 4> coefficients{};
    float amount = 0;
    std::array<float, 3> padding{};
};
static_assert(sizeof(LuminanceCurveMapParameters) == 80, "std430 layout of LuminanceCurveMapParameters");

struct LuminanceCurveColorMatrixParameters {
    LuminanceCurveMapParameters curve;
    std::array<std::array<float, 4>, 5> columns{};
    std::array<float, 4> color{};
    uint32_t operation = 0;
    uint32_t padding = 0;
    std::array<float, 2> outputScale{1, 1};
};
static_assert(offsetof(LuminanceCurveColorMatrixParameters, outputScale) == 184, "std430 offset of outputScale");
static_assert(sizeof(LuminanceCurveColorMatrixParameters) == 192, "std430 layout of LuminanceCurveColorMatrixParameters");

struct ChromaticAberrationParameters {
    InputRegionData input;
    std::array<float, 4> bounds{};
    std::array<float, 4> domain{};
    std::array<float, 2> redOffset{};
    std::array<float, 2> greenOffset{};
    std::array<float, 2> blueOffset{};
    int32_t extendsEdges = 0;
    int32_t padding = 0;
};
static_assert(sizeof(ChromaticAberrationParameters) == 112, "std430 layout of ChromaticAberrationParameters");

struct LuminanceColorMapParameters {
    InputRegionData input;
    std::array<float, 4> addColor{};
    float amount = 0;
    float overlayOpacity = 0;
    uint32_t hasColorMap = 0;
    uint32_t padding = 0;
};
static_assert(sizeof(LuminanceColorMapParameters) == 80, "std430 layout of LuminanceColorMapParameters");

template <typename Parameters>
std::span<const uint8_t> bytes(const Parameters &parameters) {
    return {reinterpret_cast<const uint8_t *>(&parameters), sizeof(parameters)};
}

std::optional<FilterOutput> recordFilterPass(
    Kind kind,
    FilterContext &context,
    const RenderContent &input,
    const rendering::SurfaceRef &secondary,
    std::span<const uint8_t> parameters,
    rendering::SurfaceRef output = nullptr,
    std::optional<std::array<uint32_t, 4>> viewport = std::nullopt
) {
    if (!output) {
        output = context.acquireOutput();
    }
    if (!output) {
        return std::nullopt;
    }
    const bool recorded = context.pipelines.record(
        kind,
        context.encoder,
        context.descriptors,
        context.uploads,
        context.storageOffsetAlignment,
        output,
        input.surface,
        secondary,
        parameters,
        viewport
    );
    if (!recorded) {
        return std::nullopt;
    }
    return FilterOutput{output, colorEncoding()};
}

InputRegionData regionData(const rendering::RenderContentRegion &region) {
    return {region.atlasRect, region.sampleRect, region.frameMinPx, region.frameMaxPx};
}

std::mutex &registryMutex() {
    static std::mutex mutex;
    return mutex;
}

std::vector<FilterPassFactory> &registeredFactories() {
    static std::vector<FilterPassFactory> factories;
    return factories;
}

} // namespace

void registerFilterPassFactory(FilterPassFactory factory) {
    if (!factory.matches || !factory.create) {
        return;
    }
    std::lock_guard<std::mutex> lock(registryMutex());
    registeredFactories().push_back(factory);
}

bool registeredFilterPassFactoriesAcceptFrozenInput() {
    std::lock_guard<std::mutex> lock(registryMutex());
    for (const FilterPassFactory &factory : registeredFactories()) {
        if (!factory.frozenInput) {
            return false;
        }
    }
    return true;
}

std::unique_ptr<FilterPass> filterPassForFilter(const ipr::Filter &filter) {
    std::lock_guard<std::mutex> lock(registryMutex());
    for (const FilterPassFactory &factory : registeredFactories()) {
        if (factory.matches(filter)) {
            return factory.create(filter);
        }
    }
    return nullptr;
}

rendering::SurfaceRef drawPointwiseFilter(const rendering::PointwiseFilterDraw &draw, FilterContext &context) {
    if (!draw.input || !draw.input->surface) {
        return nullptr;
    }
    const RenderContent &input = *draw.input;
    const rendering::SurfaceRef secondary = draw.secondary ? draw.secondary->surface : nullptr;
    const InputRegionData inputRegion = regionData(draw.inputRegion);
    const InputRegionData secondaryRegion = regionData(draw.secondaryRegion);
    const auto output = std::visit(
        [&](const auto &values) -> std::optional<FilterOutput> {
            using Values = std::decay_t<decltype(values)>;
            if constexpr (std::is_same_v<Values, rendering::AlphaThresholdDraw>) {
                AlphaThresholdParameters parameters;
                parameters.input = inputRegion;
                parameters.color = values.color;
                parameters.amount = values.amount;
                return recordFilterPass(Kind::alphaThreshold, context, input, nullptr, bytes(parameters));
            } else if constexpr (std::is_same_v<Values, rendering::AlphaSmoothThresholdDraw>) {
                AlphaSmoothThresholdParameters parameters;
                parameters.input = inputRegion;
                parameters.color = values.color;
                parameters.start = values.start;
                parameters.inverseRange = values.inverseRange;
                parameters.amount = values.amount;
                return recordFilterPass(Kind::alphaSmoothThreshold, context, input, nullptr, bytes(parameters));
            } else if constexpr (std::is_same_v<Values, rendering::OpacityPairDraw>) {
                OpacityPairParameters parameters;
                parameters.input = inputRegion;
                parameters.amount = values.amount;
                parameters.transparentAmount = values.transparentAmount;
                return recordFilterPass(Kind::opacityPair, context, input, nullptr, bytes(parameters));
            } else if constexpr (std::is_same_v<Values, rendering::VibrantColorMatrixDraw>) {
                VibrantParameters parameters;
                parameters.input = inputRegion;
                parameters.red = values.rows[0];
                parameters.green = values.rows[1];
                parameters.blue = values.rows[2];
                parameters.alpha = values.rows[3];
                parameters.bias = values.bias;
                parameters.clampLimit = values.clampLimit;
                parameters.preservesHue = values.preservesHue ? 1 : 0;
                parameters.hasCoverage = values.hasCoverage ? 1 : 0;
                parameters.coverageAtlasRect = secondaryRegion.atlasRect;
                parameters.coverageSampleRect = secondaryRegion.sampleRect;
                parameters.coverageFrameMin = secondaryRegion.frameMin;
                parameters.coverageFrameMax = secondaryRegion.frameMax;
                return recordFilterPass(Kind::vibrantColorMatrix, context, input, secondary, bytes(parameters));
            } else if constexpr (std::is_same_v<Values, rendering::DisplacementMapDraw>) {
                DisplacementParameters parameters;
                parameters.input = inputRegion;
                parameters.amount = values.amount;
                parameters.hasMap = values.hasMap ? 1 : 0;
                parameters.mapAtlasRect = secondaryRegion.atlasRect;
                parameters.mapSampleRect = secondaryRegion.sampleRect;
                parameters.mapFrameMin = secondaryRegion.frameMin;
                parameters.mapFrameMax = secondaryRegion.frameMax;
                return recordFilterPass(Kind::displacementMap, context, input, secondary, bytes(parameters));
            } else if constexpr (std::is_same_v<Values, rendering::LuminanceCurveMapDraw>) {
                LuminanceCurveMapParameters parameters;
                parameters.input = inputRegion;
                parameters.coefficients = values.coefficients;
                parameters.amount = values.amount;
                if (values.colorMatrix) {
                    const auto &matrix = *values.colorMatrix;
                    const rendering::SurfaceRef target = context.acquireOutput();
                    if (!target) {
                        return std::nullopt;
                    }
                    LuminanceCurveColorMatrixParameters combined{
                        parameters,
                        matrix.columns,
                        matrix.color,
                        static_cast<uint32_t>(matrix.operation),
                    };
                    std::optional<std::array<uint32_t, 4>> viewport;
                    const auto &size = target->description();
                    if (draw.hasClearPadding(size)) {
                        viewport = std::array<uint32_t, 4>{
                            0u,
                            0u,
                            static_cast<uint32_t>(size.requestedWidth),
                            static_cast<uint32_t>(size.requestedHeight),
                        };
                    }
                    return recordFilterPass(
                        Kind::luminanceCurveColorMatrix,
                        context,
                        input,
                        nullptr,
                        bytes(combined),
                        target,
                        viewport
                    );
                }
                return recordFilterPass(Kind::luminanceCurveMap, context, input, nullptr, bytes(parameters));
            } else if constexpr (std::is_same_v<Values, rendering::ChromaticAberrationDraw>) {
                ChromaticAberrationParameters parameters;
                parameters.input = inputRegion;
                parameters.bounds = values.bounds;
                parameters.domain = values.domain;
                parameters.redOffset = values.offsets[0];
                parameters.greenOffset = values.offsets[1];
                parameters.blueOffset = values.offsets[2];
                parameters.extendsEdges = values.extendsEdges ? 1 : 0;
                return recordFilterPass(Kind::chromaticAberration, context, input, nullptr, bytes(parameters));
            } else {
                LuminanceColorMapParameters parameters;
                parameters.input = inputRegion;
                parameters.addColor = values.addColor;
                parameters.amount = values.amount;
                parameters.overlayOpacity = values.overlayOpacity;
                parameters.hasColorMap = values.hasColorMap ? 1u : 0u;
                return recordFilterPass(Kind::luminanceColorMap, context, input, secondary, bytes(parameters));
            }
        },
        draw.values
    );
    return output ? output->surface : nullptr;
}

bool drawVibrantBatch(
    const rendering::SurfaceRef &output,
    std::span<const rendering::BatchedPointwiseDraw> draws,
    FilterContext &context
) {
    if (!output || draws.empty()) {
        return false;
    }
    std::vector<VibrantParameters> params;
    params.reserve(draws.size());
    std::vector<FilterPipelines::BatchItem> items;
    items.reserve(draws.size());
    for (const rendering::BatchedPointwiseDraw &entry : draws) {
        const auto *values = std::get_if<rendering::VibrantColorMatrixDraw>(&entry.draw.values);
        if (!values || !entry.draw.input || !entry.draw.input->surface) {
            return false;
        }
        const InputRegionData inputRegion = regionData(entry.draw.inputRegion);
        const InputRegionData secondaryRegion = regionData(entry.draw.secondaryRegion);
        VibrantParameters parameters;
        parameters.input = inputRegion;
        parameters.red = values->rows[0];
        parameters.green = values->rows[1];
        parameters.blue = values->rows[2];
        parameters.alpha = values->rows[3];
        parameters.bias = values->bias;
        parameters.clampLimit = values->clampLimit;
        parameters.preservesHue = values->preservesHue ? 1 : 0;
        parameters.hasCoverage = values->hasCoverage ? 1 : 0;
        parameters.coverageAtlasRect = secondaryRegion.atlasRect;
        parameters.coverageSampleRect = secondaryRegion.sampleRect;
        parameters.coverageFrameMin = secondaryRegion.frameMin;
        parameters.coverageFrameMax = secondaryRegion.frameMax;
        params.push_back(parameters);
    }
    for (size_t index = 0; index < draws.size(); ++index) {
        const auto &entry = draws[index];
        items.push_back({
            entry.draw.input->surface,
            entry.draw.secondary ? entry.draw.secondary->surface : nullptr,
            bytes(params[index]),
            entry.viewport,
        });
    }
    return context.pipelines.recordBatch(
        Kind::vibrantColorMatrix,
        context.encoder,
        context.descriptors,
        context.uploads,
        context.storageOffsetAlignment,
        output,
        items
    );
}

bool drawLuminanceCurveColorMatrixBatch(
    const rendering::SurfaceRef &output,
    std::span<const rendering::BatchedPointwiseDraw> draws,
    FilterContext &context
) {
    if (!output || draws.empty()) {
        return false;
    }
    const auto *first = std::get_if<rendering::LuminanceCurveMapDraw>(&draws.front().draw.values);
    if (!first) {
        return false;
    }
    if (first->colorMatrix.has_value()) {
        std::vector<LuminanceCurveColorMatrixParameters> params;
        params.reserve(draws.size());
        std::vector<FilterPipelines::BatchItem> items;
        items.reserve(draws.size());
        for (const rendering::BatchedPointwiseDraw &entry : draws) {
            const auto *values = std::get_if<rendering::LuminanceCurveMapDraw>(&entry.draw.values);
            if (!values || !values->colorMatrix || !entry.draw.input || !entry.draw.input->surface) {
                return false;
            }
            LuminanceCurveMapParameters base;
            base.input = regionData(entry.draw.inputRegion);
            base.coefficients = values->coefficients;
            base.amount = values->amount;
            const auto &matrix = *values->colorMatrix;
            LuminanceCurveColorMatrixParameters combined{
                base,
                matrix.columns,
                matrix.color,
                static_cast<uint32_t>(matrix.operation),
            };
            params.push_back(combined);
        }
        for (size_t index = 0; index < draws.size(); ++index) {
            items.push_back({
                draws[index].draw.input->surface,
                nullptr,
                bytes(params[index]),
                draws[index].viewport,
            });
        }
        return context.pipelines.recordBatch(
            Kind::luminanceCurveColorMatrix,
            context.encoder,
            context.descriptors,
            context.uploads,
            context.storageOffsetAlignment,
            output,
            items
        );
    }

    std::vector<LuminanceCurveMapParameters> params;
    params.reserve(draws.size());
    std::vector<FilterPipelines::BatchItem> items;
    items.reserve(draws.size());
    for (const rendering::BatchedPointwiseDraw &entry : draws) {
        const auto *values = std::get_if<rendering::LuminanceCurveMapDraw>(&entry.draw.values);
        if (!values || values->colorMatrix || !entry.draw.input || !entry.draw.input->surface) {
            return false;
        }
        LuminanceCurveMapParameters base;
        base.input = regionData(entry.draw.inputRegion);
        base.coefficients = values->coefficients;
        base.amount = values->amount;
        params.push_back(base);
    }
    for (size_t index = 0; index < draws.size(); ++index) {
        items.push_back({
            draws[index].draw.input->surface,
            nullptr,
            bytes(params[index]),
            draws[index].viewport,
        });
    }
    return context.pipelines.recordBatch(
        Kind::luminanceCurveMap,
        context.encoder,
        context.descriptors,
        context.uploads,
        context.storageOffsetAlignment,
        output,
        items
    );
}

std::optional<FilterOutput> drawColorMatrixNode(
    const rendering::FilterChainNode &node,
    const RenderContent &input,
    FilterContext &context
) {
    if (!input.surface || input.encoding.kind != RenderContentKind::Color || !node.colorMatrix) {
        return std::nullopt;
    }
    const rendering::ColorMatrixDraw draw = rendering::emitColorMatrix(
        *node.colorMatrix,
        node.colorMatrixMode,
        {1, 1, 1, 1},
        input.samplesOpaqueSurface()
    );
    ColorMatrixParameters parameters;
    if (!inputRegion(input, context.renderScale, parameters.input)) {
        return std::nullopt;
    }
    parameters.columns = draw.columns;
    parameters.color = draw.color;
    parameters.operation = static_cast<uint32_t>(draw.operation);
    return recordFilterPass(Kind::colorMatrix, context, input, nullptr, bytes(parameters));
}

} // namespace ipr::vulkan
