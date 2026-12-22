//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Metal/Filters/FilterRegistry.h"
#include "Metal/Geometry.h"
#include "Metal/Filters/BlurFilter.h"
#include "Metal/Filters/VariableBlurFilter.h"
#include "Metal/Filters/PointwiseFilter.h"
#include "Scene/AlphaSmoothThresholdFilter.h"
#include "Scene/AlphaThresholdFilter.h"
#include "Scene/ChromaticAberrationFilter.h"
#include "Scene/DisplacementMapFilter.h"
#include "Scene/LuminanceColorMapFilter.h"
#include "Scene/LuminanceCurveMapFilter.h"
#include "Scene/OpacityPairFilter.h"
#include "Scene/VibrantColorMatrixFilter.h"
#include "Metal/Filters/GlassBackgroundFilter.h"
#include "Metal/Filters/GlassForegroundFilter.h"
#include "Metal/FrozenInput.h"
#include <algorithm>
#include <mutex>
#include <vector>

namespace ipr::metal {

namespace {

template <typename Model, typename Pass>
std::unique_ptr<FilterPass> createPass(const ipr::Filter &filter) {
    return std::make_unique<Pass>(static_cast<const Model &>(filter));
}

const FilterPassFactory builtInFactories[] = {
    {matchesFilter<ipr::GlassForegroundFilter>, createPass<ipr::GlassForegroundFilter, GlassForegroundFilter>},
    {matchesFilter<ipr::DisplacementMapFilter>, createPass<ipr::DisplacementMapFilter, PointwiseFilter>},
    {matchesFilter<ipr::BlurFilter>, createPass<ipr::BlurFilter, BlurFilter>},
    {matchesFilter<ipr::VariableBlurFilter>, createPass<ipr::VariableBlurFilter, VariableBlurFilter>},
    {matchesFilter<ipr::AlphaThresholdFilter>, createPass<ipr::AlphaThresholdFilter, PointwiseFilter>},
    {matchesFilter<ipr::AlphaSmoothThresholdFilter>, createPass<ipr::AlphaSmoothThresholdFilter, PointwiseFilter>},
    {matchesFilter<ipr::OpacityPairFilter>, createPass<ipr::OpacityPairFilter, PointwiseFilter>},
    {matchesFilter<ipr::LuminanceCurveMapFilter>, createPass<ipr::LuminanceCurveMapFilter, PointwiseFilter>},
    {matchesFilter<ipr::LuminanceColorMapFilter>, createPass<ipr::LuminanceColorMapFilter, PointwiseFilter>},
    {matchesFilter<ipr::ChromaticAberrationFilter>, createPass<ipr::ChromaticAberrationFilter, PointwiseFilter>},
    {matchesFilter<ipr::VibrantColorMatrixFilter>, createPass<ipr::VibrantColorMatrixFilter, PointwiseFilter>},
    {matchesFilter<ipr::GlassBackgroundFilter>, createPass<ipr::GlassBackgroundFilter, GlassBackgroundFilter>},
};

struct RegisteredFactories {
    std::mutex mutex;
    std::vector<FilterPassFactory> factories;
};

RegisteredFactories &registeredFactories() {
    static RegisteredFactories registered;
    return registered;
}

} // namespace

std::unique_ptr<FilterPass> filterPassForFilter(const ipr::Filter &filter) {
    for (const auto &factory : builtInFactories) {
        if (factory.matches(filter)) {
            return factory.create(filter);
        }
    }
    auto &registered = registeredFactories();
    std::vector<FilterPassFactory> factories;
    {
        std::lock_guard lock(registered.mutex);
        factories = registered.factories;
    }
    const bool frozenOnly = requiresFrozenInput();
    for (const auto &factory : factories) {
        if (factory.matches(filter) && (factory.frozenInput || !frozenOnly)) {
            return factory.create(filter);
        }
    }
    return nullptr;
}

void registerFilterPassFactory(FilterPassFactory factory) {
    checkFactoryRegistration(factory.frozenInput, "filter pass");
    auto &registered = registeredFactories();
    std::lock_guard lock(registered.mutex);
    registered.factories.push_back(factory);
}

bool registeredFilterPassFactoriesAcceptFrozenInput() {
    auto &registered = registeredFactories();
    std::lock_guard lock(registered.mutex);
    return std::all_of(registered.factories.begin(), registered.factories.end(), [](const auto &factory) {
        return factory.frozenInput;
    });
}

CGRect outputBounds(const ipr::Filter &filter, CGRect bounds) {
    return rect(filter.outputBounds(rect(bounds)));
}

} // namespace ipr::metal
