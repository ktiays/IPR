//
//  Created by ktiays on 2026/11/14.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/GradientDraw.h"
#include "Rendering/HalfPrecision.h"
#include <algorithm>
#include <cmath>
#include <utility>

namespace ipr::rendering {

namespace {

struct CurveAxis {
    double a;
    double b;
    double c;
    double c3;
    double b2;
};

CurveAxis curveAxis(double p, double q) {
    CurveAxis axis;
    axis.a = p * 3.0;
    const double span = (q - p) * 3.0;
    axis.b = span - axis.a;
    axis.c = 1.0 - span;
    axis.c3 = axis.c * 3.0;
    axis.b2 = axis.b + axis.b;
    return axis;
}

double solveCurve(const CurveAxis &axis, double value, double epsilon) {
    double s = value;
    for (int iteration = 0; iteration < 8; ++iteration) {
        const double error = ((axis.c * s + axis.b) * s + axis.a) * s - value;
        if (std::fabs(error) < epsilon) {
            return s;
        }
        const double slope = (axis.c3 * s + axis.b2) * s + axis.a;
        if (std::fabs(slope) < 1e-6) {
            break;
        }
        s -= error / slope;
    }
    if (value < 0.0) {
        return 0.0;
    }
    if (value > 1.0) {
        return 1.0;
    }
    double low = 0.0;
    double high = 1.0;
    s = value;
    for (int iteration = 0; iteration < 1024 && low < high; ++iteration) {
        const double error = ((axis.c * s + axis.b) * s + axis.a) * s - value;
        if (std::fabs(error) < epsilon) {
            return s;
        }
        if (error < 0.0) {
            low = s;
        } else {
            high = s;
        }
        s = 0.5 * (low + high);
    }
    return s;
}

double evaluateTimingCurve(const double *points, double x, double epsilon) {
    const CurveAxis xAxis = curveAxis(points[0], points[2]);
    const double s = solveCurve(xAxis, x, epsilon);
    const CurveAxis yAxis = curveAxis(points[1], points[3]);
    return ((yAxis.c * s + yAxis.b) * s + yAxis.a) * s;
}

} // namespace

std::shared_ptr<const GradientColorMap> createGradientColorMap(
    const std::vector<Color> &colors,
    const std::optional<std::vector<double>> &locations,
    const std::optional<std::vector<GradientInterpolation>> &interpolations,
    bool premultiplied
) {
    const size_t stops = colors.size();
    if (stops < 2) {
        return nullptr;
    }
    std::vector<float> storedLocations;
    if (locations) {
        storedLocations.assign(stops, 1.0f);
        for (size_t index = 0; index < stops && index < locations->size(); ++index) {
            storedLocations[index] = static_cast<float>((*locations)[index]);
        }
    }
    std::vector<double> curves;
    if (interpolations) {
        curves.reserve(4 * stops);
        for (size_t segment = 0; segment + 1 < stops; ++segment) {
            const GradientInterpolation curve =
                segment < interpolations->size() ? (*interpolations)[segment] : GradientInterpolation{0, 0, 1, 1};
            curves.insert(curves.end(), curve.begin(), curve.end());
        }
        curves.insert(curves.end(), {0.0, 0.0, 1.0, 1.0});
    }
    const float *stopLocations = locations ? storedLocations.data() : nullptr;
    const double *curveTable = interpolations ? curves.data() : nullptr;

    auto map = std::make_shared<GradientColorMap>();
    const uint32_t width = kGradientColorMapWidth;
    const float step = 1.0f / static_cast<float>(width);
    float t = step * 0.5f;
    float nextLocation = stopLocations ? stopLocations[0] : 0.0f;
    const float spacing = 1.0f / static_cast<float>(stops - 1);
    float scale = 0.0f;
    const size_t curveStride = curveTable ? 4 : 0;
    size_t nextStop = 0;
    size_t stop = nextStop;
    const double *nextCurve = curveTable;
    const double *curve = curveTable;
    float location = nextLocation;
    size_t index = 0;
    const auto component = [&](size_t which, int channel) {
        const Color &color = colors[which];
        switch (channel) {
            case 0:
                return color.red;
            case 1:
                return color.green;
            case 2:
                return color.blue;
            default:
                return color.alpha;
        }
    };
    for (uint32_t pixel = 0; pixel != width; pixel++) {
        // Advance to the segment that holds `t`; past the last stop both ends are the last stop. An unordered
        // comparison advances too.
        while (!(t < nextLocation)) {
            stop = nextStop;
            index++;
            float following = 2.0f;
            const double *advanced;
            if (stops <= index) {
                advanced = nextCurve;
                nextStop = stop;
            } else {
                following = stopLocations ? stopLocations[index] : nextLocation + spacing;
                scale = 1.0f / (following - nextLocation);
                nextStop = stop + 1;
                advanced = nextCurve + curveStride;
                if (!curveTable) {
                    nextCurve = curve;
                }
            }
            curve = nextCurve;
            location = nextLocation;
            nextCurve = advanced;
            nextLocation = following;
        }
        float r;
        float g;
        float b;
        float alpha;
        const bool mixed = nextLocation > location;
        if (mixed) {
            float f = scale * (t - location);
            if (curveTable) {
                f = static_cast<float>(evaluateTimingCurve(curve, static_cast<double>(f), 0.00001));
            }
            alpha = component(stop, 3);
            const float nextAlpha = component(nextStop, 3);
            if (premultiplied) {
                const float r0 = component(stop, 0) * alpha;
                const float g0 = component(stop, 1) * alpha;
                const float b0 = component(stop, 2) * alpha;
                const float r1 = component(nextStop, 0) * nextAlpha;
                const float g1 = component(nextStop, 1) * nextAlpha;
                const float b1 = component(nextStop, 2) * nextAlpha;
                r = r0 + (r1 - r0) * f;
                g = g0 + (g1 - g0) * f;
                b = b0 + (b1 - b0) * f;
            } else {
                r = component(stop, 0) + (component(nextStop, 0) - component(stop, 0)) * f;
                g = component(stop, 1) + (component(nextStop, 1) - component(stop, 1)) * f;
                b = component(stop, 2) + (component(nextStop, 2) - component(stop, 2)) * f;
            }
            alpha += (nextAlpha - alpha) * f;
        } else {
            r = component(stop, 0);
            g = component(stop, 1);
            b = component(stop, 2);
            alpha = component(stop, 3);
        }
        // Premultiplied output: the colour is multiplied by alpha unless the mix already was.
        if (!mixed || !premultiplied) {
            r = alpha * r;
            g = g * alpha;
            b = b * alpha;
        }
        // Extended formats convert the four floats to binary16 unclamped.
        uint16_t *texel = map->texels.data() + 4 * pixel;
        texel[0] = halfBits(r);
        texel[1] = halfBits(g);
        texel[2] = halfBits(b);
        texel[3] = halfBits(alpha);
        t = t + step;
    }
    return map;
}

std::shared_ptr<const GradientColorMap> createGradientColorMap(const GradientLayer &layer) {
    return createGradientColorMap(layer.colors(), layer.locations(), layer.interpolations(), layer.premultiplied());
}

float gradientNoiseStep(PixelFormat format) {
    // Quantization step for dithering: 1/8192 for RGBA16Float, 2/255 for 8-bit formats.
    return format == PixelFormat::RGBA16Float ? (1.0f / 8192.0f) : (2.0f / 255.0f);
}

GradientDraw gradientDraw(const GradientLayer &layer, Size boundsSize) {
    GradientDraw draw;
    const Point start = layer.startPoint();
    const Point end = layer.endPoint();
    switch (layer.type()) {
        case GradientType::Axial: {
            const float pointX = static_cast<float>(start.x);
            const float pointY = static_cast<float>(start.y);
            const float axisX = static_cast<float>(end.x - static_cast<double>(pointX));
            const float axisY = static_cast<float>(end.y - static_cast<double>(pointY));
            const float squared = axisX * axisX + axisY * axisY;
            const float k = squared > 0.0f ? (1.0f / squared) : 0.0f;
            draw.function = GradientCoordinateFunction::axial;
            draw.coordinates = {pointX, pointY, k * axisX, k * axisY};
            break;
        }
        case GradientType::Radial: {
            const double width = boundsSize.width;
            const double height = boundsSize.height;
            const double axisX = static_cast<float>((end.x - start.x) * width);
            const double axisY = static_cast<float>((end.y - start.y) * height);
            const double farX = (start.x - 1.0) * width;
            const double farY = (start.y - 1.0) * height;
            const double nearX = width * start.x;
            const double nearY = height * start.y;
            draw.function = GradientCoordinateFunction::radial;
            draw.coordinates = {
                static_cast<float>(nearX / axisX),
                static_cast<float>(nearY / axisY),
                static_cast<float>(farX / axisX),
                static_cast<float>(farY / axisY)
            };
            break;
        }
        case GradientType::Conic: {
            // Normalize the direction vector and map the center to [-1, 1] for unit quad coordinates.
            const double axisX = end.x - start.x;
            const double axisY = end.y - start.y;
            const float length = static_cast<float>(std::sqrt(axisX * axisX + axisY * axisY));
            const double scale = length != 0.0f ? static_cast<double>(-1.0f / length) : 0.0;
            draw.function = GradientCoordinateFunction::conic;
            draw.coordinates = {
                static_cast<float>(axisX * scale),
                static_cast<float>(axisY * scale),
                static_cast<float>(2.0 * start.x - 1.0),
                static_cast<float>(2.0 * start.y - 1.0)
            };
            break;
        }
    }
    draw.noiseAmplitude = layer.isUniform() ? 0.0f : layer.noiseScale();
    return draw;
}

namespace {

uint64_t nextSplitMix64(uint64_t &state) {
    state += 0x9e3779b97f4a7c15ULL;
    uint64_t z = state;
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
}

std::array<uint8_t, 4 * kGradientNoiseWidth * kGradientNoiseWidth> buildGradientNoiseTile() {
    constexpr size_t side = kGradientNoiseWidth;
    constexpr size_t count = side * side;
    std::array<uint8_t, 4 * count> texels{};
    uint64_t state = 0x517cc1b727220a95ULL;
    std::array<double, count> field{};
    std::array<std::pair<double, size_t>, count> ranked{};

    for (size_t channel = 0; channel < 4; ++channel) {
        for (size_t index = 0; index < count; ++index) {
            const uint64_t bits = nextSplitMix64(state);
            field[index] = static_cast<double>(bits >> 11) * (1.0 / 9007199254740992.0);
        }
        // Apply a toroidal 3x3 high-pass filter so adjacent samples anticorrelate across tile edges.
        for (size_t y = 0; y < side; ++y) {
            const size_t yPrev = (y + side - 1) % side;
            const size_t yNext = (y + 1) % side;
            for (size_t x = 0; x < side; ++x) {
                const size_t xPrev = (x + side - 1) % side;
                const size_t xNext = (x + 1) % side;
                const double cardinal = field[yPrev * side + x] + field[yNext * side + x] +
                    field[y * side + xPrev] + field[y * side + xNext];
                const double diagonal = field[yPrev * side + xPrev] + field[yPrev * side + xNext] +
                    field[yNext * side + xPrev] + field[yNext * side + xNext];
                const double highPass = field[y * side + x] - (0.15 * cardinal + 0.05 * diagonal);
                ranked[y * side + x] = {highPass, y * side + x};
            }
        }
        std::sort(ranked.begin(), ranked.end(), [](const auto &a, const auto &b) {
            return a.first < b.first;
        });
        // Map ranks through the triangular inverse CDF for zero-bias TPDF dithering.
        for (size_t rank = 0; rank < count; ++rank) {
            const double p = (static_cast<double>(rank) + 0.5) / static_cast<double>(count);
            const double value =
                p < 0.5 ? 0.5 * std::sqrt(2.0 * p) : 1.0 - 0.5 * std::sqrt(2.0 * (1.0 - p));
            const int quantized = static_cast<int>(std::lround(value * 255.0));
            texels[ranked[rank].second * 4 + channel] = static_cast<uint8_t>(std::clamp(quantized, 0, 255));
        }
    }
    return texels;
}

} // namespace

const std::array<uint8_t, 4 * kGradientNoiseWidth * kGradientNoiseWidth> &gradientNoiseTexels() {
    static const auto tile = buildGradientNoiseTile();
    return tile;
}

} // namespace ipr::rendering
