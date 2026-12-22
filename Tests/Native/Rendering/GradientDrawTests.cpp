//
//  Created by ktiays on 2026/11/14.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/GradientDraw.h"
#include "Rendering/HalfPrecision.h"
#include "Scene/GradientLayer.h"
#include "Support/TestSupport.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

using namespace ipr;
using namespace ipr::rendering;

namespace {

std::array<float, 4> texelRGBA(const GradientColorMap &map, size_t index) {
    const size_t base = index * 4;
    return {
        halfValue(map.texels[base]),
        halfValue(map.texels[base + 1]),
        halfValue(map.texels[base + 2]),
        halfValue(map.texels[base + 3])
    };
}

std::vector<Color> thirtyStops() {
    std::vector<Color> colors;
    for (int index = 0; index < 30; ++index) {
        const float alpha = index % 7 == 3 ? 0.0f : static_cast<float>((index * 37) % 29) / 28.0f;
        colors.push_back({1, 1, 1, alpha});
    }
    return colors;
}

std::vector<double> uniformLocations(int count) {
    std::vector<double> locations;
    for (int index = 0; index < count; ++index) {
        locations.push_back(static_cast<float>(index) / static_cast<float>(count - 1));
    }
    return locations;
}

void colorMapEvaluationAndModes() {
    // 1. Two-stop linear ramp: monotonic red-to-blue with full alpha.
    {
        const auto map = createGradientColorMap({{1, 0, 0, 1}, {0, 0, 1, 1}}, std::nullopt, std::nullopt, false);
        CHECK(map != nullptr);
        CHECK_EQUAL(map->texels.size(), 256u * 4u);
        for (size_t index = 1; index < 256; ++index) {
            const auto prev = texelRGBA(*map, index - 1);
            const auto curr = texelRGBA(*map, index);
            CHECK(curr[0] <= prev[0]);
            CHECK(curr[2] >= prev[2]);
            CHECK_NEAR(curr[1], 0.0f, 1e-4f);
            CHECK_NEAR(curr[3], 1.0f, 1e-4f);
        }
        const auto mid = texelRGBA(*map, 128);
        CHECK_NEAR(mid[0], 0.5f, 0.01f);
        CHECK_NEAR(mid[2], 0.5f, 0.01f);
    }

    // 2. Translucent stops: clamping outside [0.2, 0.9], and straight vs premultiplied interpolation.
    {
        const std::vector<Color> colors = {{1, 0.5f, 0, 1}, {0, 1, 0.25f, 0.25f}, {0.2f, 0.4f, 1, 0.8f}};
        const std::vector<double> locations = {0.2, 0.5, 0.9};
        const auto straight = createGradientColorMap(colors, locations, std::nullopt, false);
        const auto premul = createGradientColorMap(colors, locations, std::nullopt, true);
        CHECK(straight != nullptr && premul != nullptr);
        // Before first stop (0.2) and after last stop (0.9) both clamp to endpoint colors.
        const auto s0 = texelRGBA(*straight, 0);
        const auto s40 = texelRGBA(*straight, 40);
        CHECK_NEAR(s0[0], 1.0f, 0.005f);
        CHECK_NEAR(s0[1], 0.5f, 0.005f);
        CHECK_NEAR(s0[3], 1.0f, 0.005f);
        CHECK_NEAR(s40[0], s0[0], 0.005f);
        const auto sEnd = texelRGBA(*straight, 255);
        CHECK_NEAR(sEnd[3], 0.8f, 0.005f);
        CHECK_NEAR(sEnd[2], 0.8f, 0.005f);
        // Midpoint between (1, 0.5, 0, 1) and (0, 1, 0.25, 0.25) at t = 0.35 (index ~89):
        // premultiplied green is 0.5*(0.5 + 0.25) = 0.375; straight interpolates RGB then premultiplies:
        // straight G = 0.75 * 0.625 = 0.46875.
        const auto sMid = texelRGBA(*straight, 89);
        const auto pMid = texelRGBA(*premul, 89);
        CHECK_NEAR(sMid[3], pMid[3], 0.01f);
        CHECK(sMid[1] > pMid[1] + 0.05f);
    }

    // 3. Thirty stops with zero-alpha entries remain finite and match endpoints.
    {
        const auto stops = thirtyStops();
        const auto map = createGradientColorMap(stops, uniformLocations(30), std::nullopt, false);
        CHECK(map != nullptr);
        for (size_t index = 0; index < 256; ++index) {
            const auto rgba = texelRGBA(*map, index);
            for (float channel : rgba) {
                CHECK(std::isfinite(channel));
            }
            CHECK(rgba[3] >= 0.0f && rgba[3] <= 1.0f);
        }
        // Texel 0 samples at t = 0.5 / 256 and texel 255 samples at t = 255.5 / 256.
        const double fracStart = (0.5 / 256.0) * 29.0;
        const float expectedStartAlpha =
            static_cast<float>((1.0 - fracStart) * stops[0].alpha + fracStart * stops[1].alpha);
        const double fracEnd = (255.5 / 256.0 - 28.0 / 29.0) * 29.0;
        const float expectedEndAlpha =
            static_cast<float>((1.0 - fracEnd) * stops[28].alpha + fracEnd * stops[29].alpha);
        CHECK_NEAR(texelRGBA(*map, 0)[3], expectedStartAlpha, 0.005f);
        CHECK_NEAR(texelRGBA(*map, 255)[3], expectedEndAlpha, 0.005f);
    }

    // 4. Cubic Bezier stop interpolation shifts intermediate values relative to linear interpolation.
    {
        const std::vector<Color> colors = {{0, 0, 0, 1}, {1, 1, 1, 1}, {0.5f, 0, 0.75f, 0.5f}};
        const std::vector<double> locations = {0, 0.6, 1};
        const auto linear = createGradientColorMap(colors, locations, std::nullopt, false);
        const auto eased = createGradientColorMap(
            colors,
            locations,
            std::vector<GradientInterpolation>{{0.42, 0, 0.58, 1}, {0.25, 0.1, 0.25, 1}},
            false
        );
        CHECK(linear != nullptr && eased != nullptr);
        // At t = 0.15 (quarter of the [0, 0.6] span), ease-in-out lags behind linear.
        CHECK(texelRGBA(*eased, 38)[0] < texelRGBA(*linear, 38)[0] - 0.05f);
        // At t = 0.45 (three-quarters of [0, 0.6]), ease-in-out leads ahead of linear.
        CHECK(texelRGBA(*eased, 115)[0] > texelRGBA(*linear, 115)[0] + 0.05f);
    }

    // 5. Extended-range (HDR / negative) stop channels are preserved in half precision.
    {
        const auto map = createGradientColorMap(
            {{1.5f, -0.25f, 0.5f, 1}, {-0.5f, 2.0f, 0.5f, 0.5f}}, std::nullopt, std::nullopt, false
        );
        CHECK(map != nullptr);
        const auto first = texelRGBA(*map, 0);
        const auto last = texelRGBA(*map, 255);
        CHECK(first[0] > 1.4f && first[1] < -0.2f);
        CHECK(last[0] < -0.2f && last[1] > 0.9f);
    }

    // 6. Unordered and under-specified locations remain valid and finite.
    {
        const auto unordered = createGradientColorMap(
            {{1, 0, 0, 1}, {0, 1, 0, 1}, {0, 0, 1, 1}, {1, 1, 0, 1}},
            std::vector<double>{0.6, 0.3, 0.8, 0.7},
            std::nullopt,
            false
        );
        const auto fewLocations = createGradientColorMap(
            {{1, 0, 0, 1}, {0, 1, 0, 1}, {0, 0, 1, 1}}, std::vector<double>{0.25}, std::nullopt, false
        );
        CHECK(unordered != nullptr && fewLocations != nullptr);
        for (const auto *map : {unordered.get(), fewLocations.get()}) {
            for (size_t index = 0; index < 256; ++index) {
                for (float channel : texelRGBA(*map, index)) {
                    CHECK(std::isfinite(channel));
                }
            }
        }
        // Missing locations default to 1.0 ({0.25, 1.0, 1.0}), so texel 0 is red and texel 255 approaches green.
        CHECK_NEAR(texelRGBA(*fewLocations, 0)[0], 1.0f, 0.01f);
        CHECK_NEAR(texelRGBA(*fewLocations, 255)[1], 1.0f, 0.01f);
    }
}

// The two-stop map's first and last texels, decoded: t = 0.5/256 and 255.5/256 between red and blue.
void colorMapTexelsAreSamplesAtTexelCentres() {
    const auto map = createGradientColorMap({{1, 0, 0, 1}, {0, 0, 1, 1}}, std::nullopt, std::nullopt, false);
    CHECK(map != nullptr);
    CHECK_EQUAL(halfValue(map->texels[0]), halfValue(halfBits(1.0f - 0.5f / 256)));
    CHECK_EQUAL(halfValue(map->texels[2]), halfValue(halfBits(0.5f / 256)));
    CHECK_EQUAL(halfValue(map->texels[3]), 1.0f);
    CHECK_EQUAL(halfValue(map->texels[4 * 255 + 2]), halfValue(halfBits(1.0f - 0.5f / 256)));
}

// Fewer than two colours make no map, and the layer draws nothing.
void fewerThanTwoColorsDrawNothing() {
    CHECK(createGradientColorMap({}, std::nullopt, std::nullopt, false) == nullptr);
    CHECK(createGradientColorMap({{1, 0, 0, 1}}, std::nullopt, std::nullopt, false) == nullptr);
    GradientLayer layer;
    CHECK_FALSE(layer.drawsGradient());
    layer.setColors({{1, 0, 0, 1}});
    CHECK_FALSE(layer.drawsGradient());
    layer.setColors({{1, 0, 0, 1}, {0, 1, 0, 1}});
    CHECK(layer.drawsGradient());
}

void layerDefaults() {
    GradientLayer layer;
    CHECK(layer.type() == GradientType::Axial);
    CHECK(layer.startPoint() == (Point{0.5, 0}));
    CHECK(layer.endPoint() == (Point{0.5, 1}));
    CHECK_FALSE(layer.premultiplied());
    CHECK_EQUAL(layer.noiseScale(), 1.0f);
    CHECK(layer.colors().empty());
    CHECK_FALSE(layer.locations().has_value());
    CHECK_FALSE(layer.interpolations().has_value());
}

// Every change to the map's inputs is a content change and a new map revision; the geometry of the fill
// is a content change only; setting a value again changes nothing.
void changesAreReported() {
    auto layer = std::make_shared<GradientLayer>();
    std::vector<LayerChange> changes;
    layer->setChangeHandler([&](LayerChange change) {
        changes.push_back(change);
    });
    uint64_t revision = layer->colorMapRevision();
    const auto expectMapChange = [&](bool changed) {
        CHECK_EQUAL(layer->colorMapRevision() != revision, changed);
        revision = layer->colorMapRevision();
    };
    CHECK(layer->setColors({{1, 1, 1, 0}, {1, 1, 1, 1}}));
    expectMapChange(true);
    CHECK_FALSE(layer->setColors({{1, 1, 1, 0}, {1, 1, 1, 1}}));
    expectMapChange(false);
    CHECK(layer->setColors({{1, 1, 1, 0.5f}, {1, 1, 1, 1}}));
    expectMapChange(true);
    CHECK(layer->setLocations(std::vector<double>{0, 0.5}));
    expectMapChange(true);
    CHECK(layer->setInterpolations(std::vector<GradientInterpolation>{{0.42, 0, 0.58, 1}}));
    expectMapChange(true);
    CHECK(layer->setPremultiplied(true));
    expectMapChange(true);
    CHECK(layer->setType(GradientType::Radial));
    CHECK(layer->setStartPoint({0.5, 0.5}));
    CHECK(layer->setEndPoint({1, 1}));
    CHECK(layer->setNoiseScale(0));
    expectMapChange(false);
    CHECK_EQUAL(changes.size(), 9u);
    for (const auto change : changes) {
        CHECK(change == LayerChange::Content);
    }
}

// A render copy carries every gradient property.
void renderCopyCarriesTheGradient() {
    GradientLayer layer;
    layer.setType(GradientType::Conic);
    layer.setColors({{1, 0, 0, 1}, {0, 0, 1, 0.5f}});
    layer.setLocations(std::vector<double>{0.1, 0.9});
    layer.setInterpolations(std::vector<GradientInterpolation>{{0.25, 0.1, 0.25, 1}});
    layer.setStartPoint({0.25, 0.75});
    layer.setEndPoint({1, 0});
    layer.setPremultiplied(true);
    layer.setNoiseScale(0.5f);
    const auto copy = layer.makeRenderCopy();
    copy->copyRenderState(layer);
    const auto &gradient = dynamic_cast<const GradientLayer &>(*copy);
    CHECK(gradient.type() == GradientType::Conic);
    CHECK(gradient.colors() == layer.colors());
    CHECK(gradient.locations() == layer.locations());
    CHECK(gradient.interpolations() == layer.interpolations());
    CHECK(gradient.startPoint() == layer.startPoint());
    CHECK(gradient.endPoint() == layer.endPoint());
    CHECK(gradient.premultiplied());
    CHECK_EQUAL(gradient.noiseScale(), 0.5f);
    CHECK_EQUAL(gradient.renderID(), layer.renderID());
}

void drawCoordinates() {
    GradientLayer layer;
    layer.setColors({{1, 0, 0, 1}, {0, 0, 1, 1}});
    // Axial default: start (0.5, 0), axis (0, 1), k = 1.
    auto draw = gradientDraw(layer, {80, 40});
    CHECK(draw.function == GradientCoordinateFunction::axial);
    CHECK(draw.coordinates == (std::array<float, 4>{0.5f, 0, 0, 1}));
    CHECK_EQUAL(draw.noiseAmplitude, 1.0f);
    // Axial along a diagonal: k = 1/|d|^2.
    layer.setStartPoint({0, 0});
    layer.setEndPoint({2, 0});
    draw = gradientDraw(layer, {80, 40});
    CHECK(draw.coordinates == (std::array<float, 4>{0, 0, 0.5f, 0}));
    // A zero axis maps everything to 0.
    layer.setEndPoint({0, 0});
    draw = gradientDraw(layer, {80, 40});
    CHECK(draw.coordinates == (std::array<float, 4>{0, 0, 0, 0}));
    // Radial (0.5, 0.5) -> (1, 1): the inscribed ellipse, t = +-1 at the bounds' edges.
    layer.setType(GradientType::Radial);
    layer.setStartPoint({0.5, 0.5});
    layer.setEndPoint({1, 1});
    draw = gradientDraw(layer, {88, 72});
    CHECK(draw.function == GradientCoordinateFunction::radial);
    CHECK(draw.coordinates == (std::array<float, 4>{1, 1, -1, -1}));
    // Conic: the direction (end - start) / -|end - start| and the centre 2*start - 1.
    layer.setType(GradientType::Conic);
    layer.setStartPoint({0.5, 0.5});
    layer.setEndPoint({1.5, 0.5});
    draw = gradientDraw(layer, {88, 72});
    CHECK(draw.function == GradientCoordinateFunction::conic);
    CHECK(draw.coordinates == (std::array<float, 4>{-1, -0.0f, 0, 0}));
    // A uniform gradient draws no dither.
    layer.setColors({{0.5f, 0.5f, 0.5f, 1}, {0.5f, 0.5f, 0.5f, 1}});
    CHECK(layer.isUniform());
    CHECK_EQUAL(gradientDraw(layer, {88, 72}).noiseAmplitude, 0.0f);
}

// Verifies the gradient dither noise tile distribution, blue-noise autocorrelation, and per-format noise step.
void noiseTileProperties() {
    const auto &texels = gradientNoiseTexels();
    CHECK_EQUAL(texels.size(), 32u * 32u * 4u);
    for (size_t channel = 0; channel < 4; ++channel) {
        double sum = 0.0;
        uint8_t minByte = 255;
        uint8_t maxByte = 0;
        for (size_t pixel = 0; pixel < 32u * 32u; ++pixel) {
            const uint8_t byte = texels[pixel * 4 + channel];
            sum += byte;
            minByte = std::min(minByte, byte);
            maxByte = std::max(maxByte, byte);
        }
        const double mean = sum / static_cast<double>(32u * 32u);
        double variance = 0.0;
        double horizCov = 0.0;
        double vertCov = 0.0;
        for (size_t y = 0; y < 32; ++y) {
            for (size_t x = 0; x < 32; ++x) {
                const double v = static_cast<double>(texels[(y * 32 + x) * 4 + channel]) - mean;
                const double right = static_cast<double>(texels[(y * 32 + ((x + 1) % 32)) * 4 + channel]) - mean;
                const double down = static_cast<double>(texels[(((y + 1) % 32) * 32 + x) * 4 + channel]) - mean;
                variance += v * v;
                horizCov += v * right;
                vertCov += v * down;
            }
        }
        const double stddev = std::sqrt(variance / static_cast<double>(32u * 32u));
        CHECK_NEAR(mean, 127.5, 1.0);
        CHECK_NEAR(stddev, 255.0 / std::sqrt(24.0), 2.0);
        CHECK(minByte <= 8 && maxByte >= 247);
        CHECK(horizCov / variance < -0.1);
        CHECK(vertCov / variance < -0.1);
    }
    CHECK_NEAR(gradientNoiseStep(PixelFormat::BGRA8Unorm), 2.0f / 255.0f, 1e-6f);
    CHECK_NEAR(gradientNoiseStep(PixelFormat::RGBA16Float), 1.0f / 8192.0f, 1e-7f);
}

} // namespace

int main() {
    return iprtest::runTests({
        {"ColorMapEvaluationAndModes", colorMapEvaluationAndModes},
        {"ColorMapTexelsAreSamplesAtTexelCentres", colorMapTexelsAreSamplesAtTexelCentres},
        {"FewerThanTwoColorsDrawNothing", fewerThanTwoColorsDrawNothing},
        {"LayerDefaults", layerDefaults},
        {"ChangesAreReported", changesAreReported},
        {"RenderCopyCarriesTheGradient", renderCopyCarriesTheGradient},
        {"DrawCoordinates", drawCoordinates},
        {"NoiseTileProperties", noiseTileProperties},
    });
}
