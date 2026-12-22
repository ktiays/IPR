//
//  Created by ktiays on 2026/11/8.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/BlurPassSequence.h"
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <limits>

namespace ipr::rendering {

namespace {

constexpr int kSourceLevel = -1;
constexpr int kDestinationLevel = -2;
constexpr int32_t kCoordinateLimit = 1 << 28;

// Exact discrete uniform box filter variance in output texel^2 units: (s^2 - 1) / (12 * s^2).
constexpr double kBoxDownsampleTwoVariance = 1.0 / 16.0;
constexpr double kBoxDownsampleFourVariance = 5.0 / 64.0;
constexpr double kBoxDownsampleEightVariance = 21.0 / 256.0;
// Expected variance contributed by hardware bilinear upsampling reconstruction (1 / 6 texel^2).
constexpr double kBilinearReconstructionVariance = 1.0 / 6.0;

// Maximum single-pass separable Gaussian sigma (variance = 25, covered to ~3 sigma by 7 bilinear pairs).
constexpr double kMaxPassSigmaPerPair[kSeparableBlurMaxPairs + 1] = {
    0.0, 0.75, 1.5, 2.25, 3.0, 3.75, 4.4, 5.0,
};

struct DoubleRect {
    double x = 0;
    double y = 0;
    double width = 0;
    double height = 0;
};

int32_t clampCoordinate(double value) {
    if (!std::isfinite(value)) {
        return 0;
    }
    return static_cast<int32_t>(
        std::clamp(value, static_cast<double>(-kCoordinateLimit), static_cast<double>(kCoordinateLimit))
    );
}

PixelBounds roundOutward(double x, double y, double width, double height) {
    if (!(width > 0.0) || !(height > 0.0) || !std::isfinite(x) || !std::isfinite(y)) {
        return {};
    }
    const int32_t x0 = clampCoordinate(std::floor(x));
    const int32_t y0 = clampCoordinate(std::floor(y));
    const int32_t x1 = clampCoordinate(std::ceil(x + width));
    const int32_t y1 = clampCoordinate(std::ceil(y + height));
    if (x1 <= x0 || y1 <= y0) {
        return {};
    }
    return {x0, y0, x1 - x0, y1 - y0};
}

PixelBounds roundOutward(const DoubleRect &rect) {
    return roundOutward(rect.x, rect.y, rect.width, rect.height);
}

DoubleRect toDoubleRect(const PixelBounds &bounds) {
    return {
        static_cast<double>(bounds.x),
        static_cast<double>(bounds.y),
        static_cast<double>(bounds.width),
        static_cast<double>(bounds.height),
    };
}

PixelBounds insetRect(PixelBounds rect, int32_t dx, int32_t dy) {
    if (rect.width <= 0 || rect.height <= 0) {
        return {};
    }
    const int64_t x0 = static_cast<int64_t>(rect.x) + dx;
    const int64_t y0 = static_cast<int64_t>(rect.y) + dy;
    const int64_t w = static_cast<int64_t>(rect.width) - 2 * static_cast<int64_t>(dx);
    const int64_t h = static_cast<int64_t>(rect.height) - 2 * static_cast<int64_t>(dy);
    if (w <= 0 || h <= 0) {
        return {};
    }
    return {
        static_cast<int32_t>(std::clamp<int64_t>(x0, -kCoordinateLimit, kCoordinateLimit)),
        static_cast<int32_t>(std::clamp<int64_t>(y0, -kCoordinateLimit, kCoordinateLimit)),
        static_cast<int32_t>(std::min<int64_t>(w, 2LL * kCoordinateLimit)),
        static_cast<int32_t>(std::min<int64_t>(h, 2LL * kCoordinateLimit)),
    };
}

PixelBounds intersectRect(const PixelBounds &a, const PixelBounds &b) {
    if (a.width <= 0 || a.height <= 0 || b.width <= 0 || b.height <= 0) {
        return {};
    }
    const int64_t x0 = std::max<int64_t>(a.x, b.x);
    const int64_t y0 = std::max<int64_t>(a.y, b.y);
    const int64_t x1 = std::min<int64_t>(static_cast<int64_t>(a.x) + a.width, static_cast<int64_t>(b.x) + b.width);
    const int64_t y1 = std::min<int64_t>(static_cast<int64_t>(a.y) + a.height, static_cast<int64_t>(b.y) + b.height);
    if (x1 <= x0 || y1 <= y0) {
        return {};
    }
    return {
        static_cast<int32_t>(x0),
        static_cast<int32_t>(y0),
        static_cast<int32_t>(x1 - x0),
        static_cast<int32_t>(y1 - y0),
    };
}

PixelBounds uniteRect(const PixelBounds &a, const PixelBounds &b) {
    if (a.width <= 0 || a.height <= 0) {
        return b;
    }
    if (b.width <= 0 || b.height <= 0) {
        return a;
    }
    const int64_t x0 = std::min<int64_t>(a.x, b.x);
    const int64_t y0 = std::min<int64_t>(a.y, b.y);
    const int64_t x1 = std::max<int64_t>(static_cast<int64_t>(a.x) + a.width, static_cast<int64_t>(b.x) + b.width);
    const int64_t y1 = std::max<int64_t>(static_cast<int64_t>(a.y) + a.height, static_cast<int64_t>(b.y) + b.height);
    return {
        static_cast<int32_t>(x0),
        static_cast<int32_t>(y0),
        static_cast<int32_t>(x1 - x0),
        static_cast<int32_t>(y1 - y0),
    };
}

PixelBounds boundingBox(const std::vector<PixelBounds> &rects) {
    PixelBounds box;
    for (const PixelBounds &r : rects) {
        box = uniteRect(box, r);
    }
    return box;
}

std::vector<PixelBounds> scaleAndDilateRects(
    const std::vector<PixelBounds> &rects,
    float sx,
    float sy,
    int32_t dx,
    int32_t dy
) {
    std::vector<PixelBounds> result;
    result.reserve(rects.size());
    for (const PixelBounds &rect : rects) {
        if (rect.width <= 0 || rect.height <= 0) {
            continue;
        }
        const int32_t x0 = clampCoordinate(std::floor(static_cast<double>(rect.x) * sx)) - dx;
        const int32_t y0 = clampCoordinate(std::floor(static_cast<double>(rect.y) * sy)) - dy;
        const int32_t x1 = clampCoordinate(std::ceil(static_cast<double>(rect.x + rect.width) * sx)) + dx;
        const int32_t y1 = clampCoordinate(std::ceil(static_cast<double>(rect.y + rect.height) * sy)) + dy;
        if (x1 > x0 && y1 > y0) {
            result.push_back({x0, y0, x1 - x0, y1 - y0});
        }
    }
    return result;
}

struct PyramidState {
    PixelBounds sourceBounds;
    int passIndex = -1;
    std::optional<std::vector<PixelBounds>> shape;
    std::array<float, 4> bounds{};
    std::array<float, 2> scale{1.0f, 1.0f};
    std::array<std::optional<PixelBounds>, 2> levels;
    int32_t maxTextureExtent = 16384;

    void scaleAndDilate(float sx, float sy, int32_t dx, int32_t dy) {
        scale[0] *= sx;
        scale[1] *= sy;
        bounds[0] = std::floor(bounds[0] * sx) - static_cast<float>(dx);
        bounds[1] = std::floor(bounds[1] * sy) - static_cast<float>(dy);
        bounds[2] = std::ceil(bounds[2] * sx) + static_cast<float>(dx);
        bounds[3] = std::ceil(bounds[3] * sy) + static_cast<float>(dy);
        if (shape.has_value()) {
            shape = scaleAndDilateRects(*shape, sx, sy, dx, dy);
        }
    }

    int readLevel() const {
        return passIndex < 0 ? kSourceLevel : (passIndex & 1);
    }

    PixelBounds readBounds() const {
        if (passIndex < 0) {
            return sourceBounds;
        }
        const auto &level = levels[static_cast<size_t>(passIndex & 1)];
        return level.value_or(PixelBounds{});
    }

    bool allocateNextLevel(int &outLevel, PixelBounds &outBounds) {
        outLevel = (passIndex & 1) == 0 ? 1 : 0;
        const double width = static_cast<double>(bounds[2] - bounds[0]);
        const double height = static_cast<double>(bounds[3] - bounds[1]);
        outBounds = insetRect(roundOutward(bounds[0], bounds[1], width, height), -1, -1);
        const bool valid = outBounds.width >= 1 && outBounds.height >= 1 &&
            outBounds.width <= maxTextureExtent && outBounds.height <= maxTextureExtent;
        if (!valid) {
            levels[static_cast<size_t>(outLevel)].reset();
            return false;
        }
        levels[static_cast<size_t>(outLevel)] = outBounds;
        return true;
    }
};

class SequenceBuilder {
public:
    SequenceBuilder(
        const BlurParameters &parameters,
        const BlurSurfaces &surfaces,
        BlurPassSequence &sequence,
        PyramidState &pyramid
    ) : parameters_(parameters), surfaces_(surfaces), sequence_(sequence), pyramid_(pyramid) {}

    bool boundsGiven = false;
    bool readsReinterpreted = false;
    bool reinterpretsDestination = false;
    bool colorMatrixApplied = false;
    BlurEdgeMode edgeMode = BlurEdgeMode::clear;
    PixelBounds finalDestinationBounds;
    std::vector<PixelBounds> finalDestinationClip;

    BlurEdgeTreatment edgeTreatment() const {
        return edgeMode == BlurEdgeMode::replicate ? BlurEdgeTreatment::replicate : BlurEdgeTreatment::clear;
    }

    float defaultBand() const {
        return boundsGiven ? 16.0f : 24.0f;
    }

    void emitSourceToLinear() {
        BlurPass pass = makePass(BlurPassKind::sourceToLinear);
        pass.target = BlurPassTarget::inPlace;
        pass.readLevel = kSourceLevel;
        pass.writeLevel = kSourceLevel;
        pass.readSurfaceBounds = pyramid_.sourceBounds;
        pass.sourceClip = parameters_.sourceClip;
        sequence_.passes.push_back(std::move(pass));
    }

    void emitCopy(float band) {
        BlurPass pass = makePass(BlurPassKind::copy);
        if (!attachLevel(pass, true, static_cast<int32_t>(std::ceil(band)))) {
            return;
        }
        pass.edges = edgeTreatment();
        pass.edgeBand = band;
        commitLevel(std::move(pass));
    }

    void emitPrefilteredDownsample(int factor, float sx, float sy, bool horizontal) {
        const bool four = factor == 4;
        BlurPass pass = makePass(
            four ? BlurPassKind::prefilteredDownsampleByFour : BlurPassKind::prefilteredDownsampleByTwo
        );
        const int pairs = four ? 6 : 3;
        const float band = static_cast<float>(2 * pairs + 4);
        if (!attachLevel(pass, true, static_cast<int32_t>(band))) {
            return;
        }
        const float *offsets =
            (four ? downsampleBlur4Offsets().data() : downsampleBlur2Offsets().data()) + (horizontal ? 1 : 0);
        const float *weights = four ? downsampleBlur4Weights().data() : downsampleBlur2Weights().data();
        pass.pairCount = pairs;
        pass.hasCenter = true;
        pass.offsetCount = 2 * pairs;
        pass.weightCount = pairs + 1;
        std::copy(offsets, offsets + pass.offsetCount, pass.offsets.begin());
        std::copy(weights, weights + pass.weightCount, pass.weights.begin());
        pass.horizontal = horizontal;
        pass.samplingScaleX = sx;
        pass.samplingScaleY = sy;
        pass.edges = edgeTreatment();
        pass.edgeBand = band;
        commitLevel(std::move(pass));
    }

    void emitBoxDownsampleByEight() {
        BlurPass pass = makePass(BlurPassKind::boxDownsampleByEight);
        const float band = defaultBand();
        if (!attachLevel(pass, true, static_cast<int32_t>(band))) {
            return;
        }
        constexpr float kOffsets[8] = {1.0f, 1.0f, 1.0f, 3.0f, 3.0f, 1.0f, 3.0f, 3.0f};
        std::copy(kOffsets, kOffsets + 8, pass.offsets.begin());
        pass.offsetCount = 8;
        pass.samplingScaleX = 8.0f;
        pass.samplingScaleY = 8.0f;
        pass.edges = edgeTreatment();
        pass.edgeBand = band;
        commitLevel(std::move(pass));
    }

    void emitBoxDownsampleByFour() {
        BlurPass pass = makePass(BlurPassKind::boxDownsampleByFour);
        const float band = defaultBand();
        if (!attachLevel(pass, true, static_cast<int32_t>(band))) {
            return;
        }
        constexpr float kOffsets[8] = {-1.0f, 1.0f, 1.0f, 1.0f, -1.0f, -1.0f, 1.0f, -1.0f};
        std::copy(kOffsets, kOffsets + 8, pass.offsets.begin());
        pass.offsetCount = 8;
        for (int i = 0; i < 4; ++i) {
            pass.weights[static_cast<size_t>(i)] = 0.25f;
        }
        pass.weightCount = 4;
        pass.samplingScaleX = 4.0f;
        pass.samplingScaleY = 4.0f;
        pass.edges = edgeTreatment();
        pass.edgeBand = band;
        commitLevel(std::move(pass));
    }

    void emitBoxDownsampleByTwo(float sx, float sy) {
        BlurPass pass = makePass(BlurPassKind::boxDownsampleByTwo);
        const float band = defaultBand();
        if (!attachLevel(pass, true, static_cast<int32_t>(band))) {
            return;
        }
        pass.samplingScaleX = sx;
        pass.samplingScaleY = sy;
        pass.edges = edgeTreatment();
        pass.edgeBand = band;
        commitLevel(std::move(pass));
    }

    void emitSeparableBlur(
        int pairCount,
        const float *offsets,
        const float *weights,
        bool horizontal,
        bool final
    ) {
        BlurPass pass = makePass(BlurPassKind::separableBlur);
        const float band = std::max(defaultBand(), static_cast<float>(2 * pairCount + 4));
        if (!final && !attachLevel(pass, true, static_cast<int32_t>(band))) {
            return;
        }
        pass.pairCount = pairCount;
        pass.hasCenter = false;
        pass.offsetCount = 2 * pairCount;
        pass.weightCount = pairCount;
        std::copy(offsets, offsets + pass.offsetCount, pass.offsets.begin());
        std::copy(weights, weights + pass.weightCount, pass.weights.begin());
        pass.horizontal = horizontal;
        pass.divides = shouldDivide(final);
        if (final) {
            commitDestination(std::move(pass));
        } else {
            pass.edges = edgeTreatment();
            pass.edgeBand = band;
            commitLevel(std::move(pass));
        }
    }

    // Exact 3x3 separable discrete Gaussian factored into 4 equally weighted bilinear samples.
    // For 1-D weights [w1, w0, w1] with w0 + 2 * w1 = 1, averaging bilinear samples at +-2*w1
    // evaluates (1 - 2*w1)*c(0) + w1*(c(-1) + c(+1)) = w0*c(0) + w1*(c(-1) + c(+1)).
    void emitSinglePassBlur(float vx, float vy, bool final) {
        BlurPass pass = makePass(BlurPassKind::singlePassBlur);
        if (!final && !attachLevel(pass, true, 0)) {
            return;
        }
        const auto axisOffset = [](float variance) -> float {
            if (!(variance > 1e-6f)) {
                return 0.0f;
            }
            const double g = std::exp(-0.5 / static_cast<double>(variance));
            return static_cast<float>((2.0 * g) / (1.0 + 2.0 * g));
        };
        const float ox = axisOffset(vx);
        const float oy = (vx == vy) ? ox : axisOffset(vy);
        const float offsets[8] = {-ox, oy, ox, oy, -ox, -oy, ox, -oy};
        std::copy(offsets, offsets + 8, pass.offsets.begin());
        pass.offsetCount = 8;
        pass.weights[0] = 0.25f;
        pass.weightCount = 4;
        pass.divides = shouldDivide(final);
        if (final) {
            commitDestination(std::move(pass));
        } else {
            commitLevel(std::move(pass));
        }
    }

    void emitColorMatrix(bool final) {
        if (!parameters_.hasColorMatrix || (!final && pyramid_.passIndex < 0)) {
            return;
        }
        emitInPlace(BlurPassKind::colorMatrix, final);
        colorMatrixApplied = true;
    }

    void emitLinearToSRGB(bool final) {
        if (!final && pyramid_.passIndex < 0) {
            return;
        }
        emitInPlace(BlurPassKind::linearToSRGB, final);
    }

    void configureDestinationBounds(float sx, float sy) {
        finalDestinationBounds = surfaces_.destinationBounds;
        finalDestinationClip = surfaces_.destinationClip;
        if ((sx == 1.0f && sy == 1.0f) || !surfaces_.requestsFinalScale) {
            return;
        }
        DoubleRect rect = toDoubleRect(surfaces_.destinationBounds);
        rect.x *= sx;
        rect.width *= sx;
        rect.y *= sy;
        rect.height *= sy;
        finalDestinationBounds = roundOutward(rect);
        finalDestinationClip = scaleAndDilateRects(surfaces_.destinationClip, sx, sy, 1, 1);
    }

private:
    const BlurParameters &parameters_;
    const BlurSurfaces &surfaces_;
    BlurPassSequence &sequence_;
    PyramidState &pyramid_;

    BlurPass makePass(BlurPassKind kind) const {
        BlurPass pass;
        pass.kind = kind;
        pass.readLevel = pyramid_.readLevel();
        pass.readSurfaceBounds = pyramid_.readBounds();
        pass.levelBounds = pyramid_.bounds;
        pass.levelScale = pyramid_.scale;
        pass.shape = pyramid_.shape;
        return pass;
    }

    bool attachLevel(BlurPass &pass, bool clear, int32_t extension) {
        int level = 0;
        PixelBounds bounds;
        if (!pyramid_.allocateNextLevel(level, bounds)) {
            return false;
        }
        pass.target = BlurPassTarget::level;
        pass.writeLevel = level;
        pass.levelSurfaceBounds = bounds;
        pass.extension = extension;
        pass.clearsOnAttach = clear;
        return true;
    }

    void commitLevel(BlurPass &&pass) {
        sequence_.passes.push_back(std::move(pass));
        ++pyramid_.passIndex;
    }

    void commitDestination(BlurPass &&pass) {
        pass.target = BlurPassTarget::destination;
        pass.writeLevel = -1;
        pass.reinterpretsDestination = reinterpretsDestination;
        pass.destinationBounds = finalDestinationBounds;
        pass.destinationRects = expandedDestinationRects();
        sequence_.passes.push_back(std::move(pass));
    }

    std::vector<PixelBounds> expandedDestinationRects() const {
        std::vector<PixelBounds> rects;
        rects.reserve(finalDestinationClip.size());
        const int32_t targetFarX = finalDestinationBounds.x + finalDestinationBounds.width;
        const int32_t targetFarY = finalDestinationBounds.y + finalDestinationBounds.height;
        for (PixelBounds rect : finalDestinationClip) {
            if (rect.x + rect.width == targetFarX) {
                rect.width += 1;
            }
            if (rect.y + rect.height == targetFarY) {
                rect.height += 1;
            }
            rects.push_back(rect);
        }
        return rects;
    }

    bool shouldDivide(bool final) const {
        if (edgeMode != BlurEdgeMode::normalize) {
            return false;
        }
        return final || readsReinterpreted;
    }

    void emitInPlace(BlurPassKind kind, bool final) {
        BlurPass pass = makePass(kind);
        if (final) {
            pass.readLevel = kDestinationLevel;
            pass.readSurfaceBounds = finalDestinationBounds;
            pass.target = BlurPassTarget::destination;
            pass.destinationBounds = finalDestinationBounds;
            pass.destinationRects = expandedDestinationRects();
        } else {
            pass.target = BlurPassTarget::inPlace;
            pass.writeLevel = pass.readLevel;
        }
        sequence_.passes.push_back(std::move(pass));
    }
};

BlurUpsample buildUpsample(
    const BlurParameters &parameters,
    const BlurSurfaces &surfaces,
    const PyramidState &pyramid,
    const SequenceBuilder &builder
) {
    BlurUpsample upsample;
    const float ratio = surfaces.sourceScale / surfaces.destinationScale;
    upsample.readLevel = pyramid.readLevel();
    upsample.readSurfaceBounds = pyramid.readBounds();
    upsample.reinterpretsRead = builder.readsReinterpreted;

    const float ox = static_cast<float>(upsample.readSurfaceBounds.x);
    const float oy = static_cast<float>(upsample.readSurfaceBounds.y);
    const auto &b = pyramid.bounds;
    const float rx = ratio / pyramid.scale[0];
    const float ry = ratio / pyramid.scale[1];

    upsample.texcoords = {b[0] - ox, b[1] - oy, b[2] - ox, b[3] - oy};
    upsample.quad = {
        b[0] * rx + parameters.offsetX,
        b[1] * ry + parameters.offsetY,
        b[2] * rx + parameters.offsetX,
        b[3] * ry + parameters.offsetY,
    };

    if (parameters.resolvesField) {
        upsample.function = BlurUpsampleFunction::fieldResolve;
        upsample.blends = true;
        for (const PixelBounds &rect : surfaces.destinationClip) {
            const PixelBounds clipped = intersectRect(rect, parameters.fieldScissor);
            upsample.scissors.push_back(clipped.width > 0 && clipped.height > 0 ? clipped : PixelBounds{rect.x, rect.y, 0, 0});
        }
        return upsample;
    }

    upsample.marksDither = parameters.dither && pyramid.passIndex >= 0;
    upsample.bindsKeptSource = parameters.keepSource;
    upsample.composite = surfaces.compositeFunction;

    const bool normalize = builder.edgeMode == BlurEdgeMode::normalize;
    const BlurCompositeFunction comp = surfaces.compositeFunction;
    if (builder.colorMatrixApplied || !parameters.hasColorMatrix) {
        if (normalize && comp == BlurCompositeFunction::sourceTimesColor) {
            upsample.function = BlurUpsampleFunction::unpremultipliedSourceTimesColor;
        } else if (normalize && comp == BlurCompositeFunction::source) {
            upsample.function = BlurUpsampleFunction::unpremultipliedSource;
        }
    } else if (comp == BlurCompositeFunction::sourceTimesColor) {
        upsample.function = BlurUpsampleFunction::colorMatrixScaledByColor;
        upsample.colorMatrixUnpremultiplies = normalize;
    } else if (comp == BlurCompositeFunction::source) {
        upsample.function = BlurUpsampleFunction::colorMatrix;
        upsample.colorMatrixUnpremultiplies = normalize;
    }

    const bool grow = parameters.destinationShape.has_value();
    const PixelBounds &dest = surfaces.destinationBounds;
    const int32_t destFarX = dest.x + dest.width;
    const int32_t destFarY = dest.y + dest.height;
    for (PixelBounds rect : surfaces.destinationClip) {
        if (grow) {
            if (rect.x == dest.x) {
                rect.x -= 1;
                rect.width += 1;
            }
            if (rect.y == dest.y) {
                rect.y -= 1;
                rect.height += 1;
            }
            if (rect.x + rect.width == destFarX) {
                rect.width += 1;
            }
            if (rect.y + rect.height == destFarY) {
                rect.height += 1;
            }
        }
        upsample.scissors.push_back(rect);
    }

    bool keptSourceMask = false;
    if (parameters.keepSource) {
        const float sx = static_cast<float>(surfaces.sourceBounds.x);
        const float sy = static_cast<float>(surfaces.sourceBounds.y);
        upsample.keptSourceTexcoords = {
            upsample.quad[0] - sx,
            upsample.quad[1] - sy,
            upsample.quad[2] - sx,
            upsample.quad[3] - sy,
        };
        if (!surfaces.destinationClip.empty()) {
            upsample.function = BlurUpsampleFunction::keptSourceMask;
            keptSourceMask = true;
        }
    }
    upsample.drawsSurround = comp == BlurCompositeFunction::colorTimesInverseSourceAlpha && !keptSourceMask;
    return upsample;
}

void appendEdgeBandQuads(
    std::vector<BlurQuad> &quads,
    bool replicate,
    float band,
    float x0,
    float y0,
    float x1,
    float y1,
    float s0,
    float t0,
    float s1,
    float t1
) {
    if (replicate) {
        const float left = s0 + 0.5f;
        const float right = s1 - 0.5f;
        const float top = t0 + 0.5f;
        const float bottom = t1 - 0.5f;
        quads.push_back({{x0 - band, y0, x0, y1}, {left, top, left, bottom}});
        quads.push_back({{x1, y0, x1 + band, y1}, {right, top, right, bottom}});
        quads.push_back({{x0, y0 - band, x1, y0}, {left, top, right, top}});
        quads.push_back({{x0, y1, x1, y1 + band}, {left, bottom, right, bottom}});
        quads.push_back({{x0 - band, y0 - band, x0, y0}, {left, top, left, top}});
        quads.push_back({{x1, y0 - band, x1 + band, y0}, {right, top, right, top}});
        quads.push_back({{x0 - band, y1, x0, y1 + band}, {left, bottom, left, bottom}});
        quads.push_back({{x1, y1, x1 + band, y1 + band}, {right, bottom, right, bottom}});
        return;
    }
    quads.push_back({{x0 - band, y0, x0, y1}, {}});
    quads.push_back({{x1, y0, x1 + band, y1}, {}});
    quads.push_back({{x0, y0 - band, x1, y0}, {}});
    quads.push_back({{x0, y1, x1, y1 + band}, {}});
    quads.push_back({{x0 - band, y0 - band, x0, y0}, {}});
    quads.push_back({{x1, y0 - band, x1 + band, y0}, {}});
    quads.push_back({{x0 - band, y1, x0, y1 + band}, {}});
    quads.push_back({{x1, y1, x1 + band, y1 + band}, {}});
}

} // namespace

PixelFormat blurLevelPixelFormat(const BlurParameters &parameters, DestinationPrecision destination) {
    if (parameters.requestsFloatLevels) {
        return PixelFormat::RGBA16Float;
    }
    if (!parameters.prefilteredPerAxis && destination != DestinationPrecision::ExtendedRange) {
        return PixelFormat::BGRA8Unorm;
    }
    return intermediatePixelFormat(destination);
}

BlurPassSequence createBlurPassSequence(
    const BlurParameters &parameters,
    const BlurSurfaces &surfaces,
    const BlurCapabilities &capabilities
) {
    BlurPassSequence sequence;
    if (surfaces.sourceAllocatedWidth <= 0 || surfaces.sourceAllocatedHeight <= 0 ||
        !std::isfinite(parameters.sigmaX) || !std::isfinite(parameters.sigmaY)) {
        return sequence;
    }

    const bool reinterpretDestination = parameters.linear && !surfaces.destinationLinear;
    const bool convertDestination = parameters.linear && surfaces.destinationLinear;
    const bool reinterpretedSource = parameters.linear && !surfaces.sourceLinear;
    const bool linearInPlaceSource = parameters.linear && surfaces.sourceLinear;
    const bool hasShape = parameters.destinationShape.has_value();

    PixelBounds givenBounds;
    if (parameters.bounds.has_value()) {
        DoubleRect rect{
            parameters.bounds->origin.x * surfaces.destinationScale,
            parameters.bounds->origin.y * surfaces.destinationScale,
            parameters.bounds->size.width * surfaces.destinationScale,
            parameters.bounds->size.height * surfaces.destinationScale,
        };
        givenBounds = roundOutward(rect);
        if (hasShape) {
            givenBounds = uniteRect(givenBounds, boundingBox(*parameters.destinationShape));
        }
        if (!parameters.noBoundsInset) {
            givenBounds = insetRect(givenBounds, 1, 1);
        }
        sequence.boundsRect = givenBounds;
    }

    sequence.levelFormat.requestsEightBitFormat = !parameters.prefilteredPerAxis;
    sequence.levelFormat.srgbVariant = reinterpretedSource;
    sequence.levelFormat.linear = surfaces.sourceLinear;

    const PixelBounds clip = intersectRect(boundingBox(surfaces.destinationClip), surfaces.destinationBounds);
    DoubleRect work = toDoubleRect(clip);
    work.x -= parameters.offsetX;
    work.y -= parameters.offsetY;
    const double ratio = static_cast<double>(surfaces.destinationScale) / static_cast<double>(surfaces.sourceScale);
    work.x *= ratio;
    work.y *= ratio;
    work.width *= ratio;
    work.height *= ratio;

    PixelBounds region = roundOutward(work);
    const int32_t growX = static_cast<int32_t>(std::ceil(static_cast<double>(parameters.sigmaX) * kGaussianDomainSigmaFactor));
    const int32_t growY = static_cast<int32_t>(std::ceil(static_cast<double>(parameters.sigmaY) * kGaussianDomainSigmaFactor));
    region = insetRect(region, -growX, -growY);

    const bool boundsGiven = parameters.bounds.has_value();
    if (boundsGiven) {
        region = intersectRect(region, givenBounds);
    }
    const PixelBounds own = intersectRect(surfaces.sourceBounds, region);
    sequence.workBounds = own;
    if (!surfaces.requestsFinalScale && (own.width < 1 || own.height < 1)) {
        return sequence;
    }
    sequence.passClip = hasShape ? *parameters.destinationShape : std::vector<PixelBounds>{insetRect(own, -1, -1)};

    PyramidState pyramid;
    pyramid.sourceBounds = surfaces.sourceBounds;
    pyramid.shape = parameters.destinationShape;
    pyramid.maxTextureExtent = capabilities.maxTextureExtent;
    pyramid.bounds = {
        static_cast<float>(own.x),
        static_cast<float>(own.y),
        static_cast<float>(own.x + own.width),
        static_cast<float>(own.y + own.height),
    };

    SequenceBuilder builder(parameters, surfaces, sequence, pyramid);
    builder.boundsGiven = boundsGiven;
    builder.readsReinterpreted = reinterpretedSource;
    builder.reinterpretsDestination = reinterpretDestination;
    builder.edgeMode = parameters.edgeMode;

    if (linearInPlaceSource) {
        builder.emitSourceToLinear();
    }

    if (boundsGiven && !parameters.noBoundsInset &&
        (surfaces.sourceBounds.x != givenBounds.x || surfaces.sourceBounds.y != givenBounds.y ||
         surfaces.sourceBounds.width != givenBounds.width || surfaces.sourceBounds.height != givenBounds.height ||
         surfaces.sourceAllocatedWidth != givenBounds.width || surfaces.sourceAllocatedHeight != givenBounds.height)) {
        builder.emitCopy(builder.defaultBand());
    }
    if (builder.edgeMode == BlurEdgeMode::normalize) {
        pyramid.scaleAndDilate(1.0f, 1.0f, 1, 1);
    }

    double varX = std::min(static_cast<double>(parameters.sigmaX) * parameters.sigmaX, 1.0e8);
    double varY = std::min(static_cast<double>(parameters.sigmaY) * parameters.sigmaY, 1.0e8);

    const int maxPairs = std::clamp(capabilities.maxSeparablePairs, 2, kSeparableBlurMaxPairs);
    const double maxPassSigma = kMaxPassSigmaPerPair[maxPairs];
    const double maxPassVariance = maxPassSigma * maxPassSigma;

    if (parameters.prefilteredPerAxis) {
        // Per-axis Nyquist-prefiltered decimation: keep residual sigma >= 2.0 output texels.
        const double minResidual = parameters.lowQuality ? 2.25 : 4.0;
        if (capabilities.prefilteredDownsampleByFour) {
            while (true) {
                const double nextX = varX * 0.0625 + kPrefilteredFourDecrement;
                const double nextY = varY * 0.0625 + kPrefilteredFourDecrement;
                if (nextX < minResidual && nextY < minResidual) {
                    break;
                }
                if (nextX >= minResidual) {
                    pyramid.scaleAndDilate(0.25f, 1.0f, 4, 0);
                    builder.emitPrefilteredDownsample(4, 4.0f, 1.0f, true);
                    varX = nextX;
                }
                if (nextY >= minResidual) {
                    pyramid.scaleAndDilate(1.0f, 0.25f, 0, 4);
                    builder.emitPrefilteredDownsample(4, 1.0f, 4.0f, false);
                    varY = nextY;
                }
            }
        }
        const double twoLimit = parameters.lowQuality ? 9.0 : 16.0;
        while (varX > twoLimit || varY > twoLimit) {
            const bool stepX = varX > twoLimit;
            const bool stepY = varY > twoLimit;
            if (stepX) {
                pyramid.scaleAndDilate(0.5f, 1.0f, 2, 0);
                builder.emitPrefilteredDownsample(2, 2.0f, 1.0f, true);
                varX = std::max(0.0, varX * 0.25 + kPrefilteredTwoDecrement);
            }
            if (stepY) {
                pyramid.scaleAndDilate(1.0f, 0.5f, 0, 2);
                builder.emitPrefilteredDownsample(2, 1.0f, 2.0f, false);
                varY = std::max(0.0, varY * 0.25 + kPrefilteredTwoDecrement);
            }
        }
    } else {
        // Box downsample pyramid using Nyquist thresholds (standard: 4/10/24, low: 3/6/16).
        const double eightSigma = parameters.lowQuality ? 16.0 : 24.0;
        const double fourSigma = parameters.lowQuality ? 6.0 : 10.0;
        const double twoSigma = parameters.lowQuality ? 3.0 : 4.0;
        if (capabilities.boxDownsampleByEight) {
            const double limitEight = eightSigma * eightSigma;
            while (varX > limitEight && varY > limitEight) {
                pyramid.scaleAndDilate(0.125f, 0.125f, 0, 0);
                builder.emitBoxDownsampleByEight();
                varX = std::max(0.0, varX / 64.0 - kBoxDownsampleEightVariance);
                varY = std::max(0.0, varY / 64.0 - kBoxDownsampleEightVariance);
            }
        }
        const double limitFour = fourSigma * fourSigma;
        while (varX > limitFour && varY > limitFour) {
            pyramid.scaleAndDilate(0.25f, 0.25f, 0, 0);
            builder.emitBoxDownsampleByFour();
            varX = std::max(0.0, varX / 16.0 - kBoxDownsampleFourVariance);
            varY = std::max(0.0, varY / 16.0 - kBoxDownsampleFourVariance);
        }
        const double limitTwo = twoSigma * twoSigma;
        while (varX > limitTwo && varY > limitTwo) {
            pyramid.scaleAndDilate(0.5f, 0.5f, 0, 0);
            builder.emitBoxDownsampleByTwo(2.0f, 2.0f);
            varX = std::max(0.0, varX / 4.0 - kBoxDownsampleTwoVariance);
            varY = std::max(0.0, varY / 4.0 - kBoxDownsampleTwoVariance);
        }
        while (varX > limitTwo || varY > limitTwo) {
            const bool stepX = varX > limitTwo;
            const bool stepY = varY > limitTwo;
            if (stepX) {
                pyramid.scaleAndDilate(0.5f, 1.0f, 0, 0);
                builder.emitBoxDownsampleByTwo(2.0f, 1.0f);
                varX = std::max(0.0, varX / 4.0 - kBoxDownsampleTwoVariance);
            }
            if (stepY) {
                pyramid.scaleAndDilate(1.0f, 0.5f, 0, 0);
                builder.emitBoxDownsampleByTwo(1.0f, 2.0f);
                varY = std::max(0.0, varY / 4.0 - kBoxDownsampleTwoVariance);
            }
        }
        // Account for final bilinear upsampling reconstruction variance once when downsampled.
        if (pyramid.scale[0] < 1.0f) {
            varX = std::max(0.0, varX - kBilinearReconstructionVariance);
        }
        if (pyramid.scale[1] < 1.0f) {
            varY = std::max(0.0, varY - kBilinearReconstructionVariance);
        }
    }

    sequence.residualVarianceX = varX;
    sequence.residualVarianceY = varY;

    const float levelScaleX = pyramid.scale[0];
    const float levelScaleY = pyramid.scale[1];
    const bool writesDestination = hasShape && !capabilities.softwareRenderer &&
        levelScaleX == levelScaleY && (levelScaleX == 1.0f || surfaces.requestsFinalScale);

    bool written = false;
    const double maxResidual = std::max(varX, varY);
    if (maxResidual <= 0.5 && capabilities.singlePassBlur) {
        sequence.residual = BlurResidual::singlePass;
        pyramid.scaleAndDilate(1.0f, 1.0f, 1, 1);
        if (writesDestination) {
            builder.configureDestinationBounds(levelScaleX, levelScaleY);
            builder.emitSinglePassBlur(static_cast<float>(varX), static_cast<float>(varY), true);
            if (convertDestination) {
                builder.emitLinearToSRGB(true);
            }
            builder.emitColorMatrix(true);
            written = true;
        } else {
            builder.emitSinglePassBlur(static_cast<float>(varX), static_cast<float>(varY), false);
        }
    } else {
        const int passesX = varX > 0.0 ? std::max(1, static_cast<int>(std::ceil(varX / maxPassVariance))) : 0;
        const int passesY = varY > 0.0 ? std::max(1, static_cast<int>(std::ceil(varY / maxPassVariance))) : 0;
        float offsetsX[kSeparableBlurOffsetCount]{};
        float weightsX[kSeparableBlurWeightCount]{};
        int pairsX = 0;
        if (passesX > 0) {
            pairsX = separableGaussianKernel(static_cast<float>(varX / passesX), maxPairs, true, offsetsX, weightsX);
        }
        float offsetsY[kSeparableBlurOffsetCount]{};
        float weightsY[kSeparableBlurWeightCount]{};
        int pairsY = 0;
        if (passesY > 0) {
            pairsY = separableGaussianKernel(static_cast<float>(varY / passesY), maxPairs, false, offsetsY, weightsY);
        }
        sequence.residualPassesX = passesX;
        sequence.residualPassesY = passesY;
        if (passesX > 0 || passesY > 0) {
            sequence.residual = BlurResidual::separable;
        }
        written = writesDestination && passesY >= passesX && passesY > 0;
        const int totalPasses = std::max(passesX, passesY);
        const bool dilate = !boundsGiven || builder.edgeMode == BlurEdgeMode::replicate;
        for (int step = 1; step <= totalPasses; ++step) {
            const bool doX = step <= passesX;
            const bool doY = step <= passesY;
            const int32_t dilateX = (doX && dilate) ? (2 * pairsX + 1) : 1;
            const int32_t dilateY = (doY && dilate) ? (2 * pairsY + 1) : 1;
            pyramid.scaleAndDilate(1.0f, 1.0f, dilateX, dilateY);
            if (doX) {
                builder.emitSeparableBlur(pairsX, offsetsX, weightsX, true, false);
            }
            if (doY) {
                if (written && step == passesY) {
                    builder.configureDestinationBounds(levelScaleX, levelScaleY);
                    builder.emitSeparableBlur(pairsY, offsetsY, weightsY, false, true);
                    if (convertDestination) {
                        builder.emitLinearToSRGB(true);
                    }
                    builder.emitColorMatrix(true);
                } else {
                    builder.emitSeparableBlur(pairsY, offsetsY, weightsY, false, false);
                }
            }
        }
    }

    if (written) {
        sequence.outcome = BlurOutcome::destinationWritten;
        if (surfaces.requestsFinalScale) {
            sequence.finalScale = pyramid.scale[0];
        }
        return sequence;
    }

    if (parameters.linear && sequence.levelFormat.linear) {
        builder.emitLinearToSRGB(false);
    }
    if (builder.edgeMode != BlurEdgeMode::normalize) {
        builder.emitColorMatrix(false);
    }
    sequence.outcome = BlurOutcome::upsample;
    sequence.upsample = buildUpsample(parameters, surfaces, pyramid, builder);
    return sequence;
}

std::vector<BlurQuad> blurPassQuads(const BlurPass &pass) {
    std::vector<BlurQuad> quads;
    const int32_t x = pass.readSurfaceBounds.x;
    const int32_t y = pass.readSurfaceBounds.y;
    if (pass.target == BlurPassTarget::destination) {
        for (const PixelBounds &rect : pass.destinationRects) {
            const float x0 = static_cast<float>(rect.x);
            const float y0 = static_cast<float>(rect.y);
            quads.push_back({
                {x0, y0, x0 + static_cast<float>(rect.width), y0 + static_cast<float>(rect.height)},
                {static_cast<float>(rect.x - x), static_cast<float>(rect.y - y),
                 static_cast<float>(rect.x - x + rect.width), static_cast<float>(rect.y - y + rect.height)},
            });
        }
        return quads;
    }
    if (pass.kind == BlurPassKind::sourceToLinear && pass.sourceClip.has_value()) {
        return quads;
    }
    const float sx = pass.samplingScaleX;
    const float sy = pass.samplingScaleY;
    const float ox = static_cast<float>(x);
    const float oy = static_cast<float>(y);
    if (pass.shape.has_value()) {
        for (const PixelBounds &rect : *pass.shape) {
            const float x0 = static_cast<float>(rect.x);
            const float y0 = static_cast<float>(rect.y);
            const float x1 = static_cast<float>(rect.x + rect.width);
            const float y1 = static_cast<float>(rect.y + rect.height);
            quads.push_back({{x0, y0, x1, y1}, {sx * x0 - ox, sy * y0 - oy, sx * x1 - ox, sy * y1 - oy}});
        }
        return quads;
    }
    const auto &b = pass.levelBounds;
    quads.push_back({b, {b[0] * sx - ox, b[1] * sy - oy, b[2] * sx - ox, b[3] * sy - oy}});
    return quads;
}

std::vector<BlurQuad> blurEdgeQuads(const BlurPass &pass) {
    std::vector<BlurQuad> quads;
    if (pass.edges == BlurEdgeTreatment::none) {
        return quads;
    }
    const bool replicate = pass.edges == BlurEdgeTreatment::replicate;
    const float band = pass.edgeBand;
    const float sx = pass.samplingScaleX;
    const float sy = pass.samplingScaleY;
    const float ox = static_cast<float>(pass.readSurfaceBounds.x);
    const float oy = static_cast<float>(pass.readSurfaceBounds.y);
    if (pass.shape.has_value()) {
        for (const PixelBounds &rect : *pass.shape) {
            const float x0 = static_cast<float>(rect.x);
            const float y0 = static_cast<float>(rect.y);
            const float x1 = static_cast<float>(rect.x + rect.width);
            const float y1 = static_cast<float>(rect.y + rect.height);
            appendEdgeBandQuads(
                quads, replicate, band, x0, y0, x1, y1,
                replicate ? sx * x0 - ox : 0.0f, replicate ? sy * y0 - oy : 0.0f,
                replicate ? sx * x1 - ox : 0.0f, replicate ? sy * y1 - oy : 0.0f
            );
        }
        return quads;
    }
    const auto &b = pass.levelBounds;
    appendEdgeBandQuads(
        quads, replicate, band, b[0], b[1], b[2], b[3],
        replicate ? b[0] * sx - ox : 0.0f, replicate ? b[1] * sy - oy : 0.0f,
        replicate ? b[2] * sx - ox : 0.0f, replicate ? b[3] * sy - oy : 0.0f
    );
    return quads;
}

BlurRenderFragment blurRenderFragment(const BlurPass &pass) {
    switch (pass.kind) {
        case BlurPassKind::copy:
        case BlurPassKind::boxDownsampleByTwo:
            return BlurRenderFragment::sample;
        case BlurPassKind::boxDownsampleByFour:
            return BlurRenderFragment::boxDownsampleByFour;
        case BlurPassKind::boxDownsampleByEight:
            return BlurRenderFragment::boxDownsampleByEight;
        case BlurPassKind::prefilteredDownsampleByTwo:
        case BlurPassKind::prefilteredDownsampleByFour:
        case BlurPassKind::separableBlur:
            return BlurRenderFragment::separableBlur;
        case BlurPassKind::singlePassBlur:
            return BlurRenderFragment::singlePassBlur;
        default:
            return BlurRenderFragment::unsupported;
    }
}

BlurRenderUniforms blurRenderUniforms(const BlurPass &pass, int32_t readAllocatedWidth, int32_t readAllocatedHeight) {
    BlurRenderUniforms uniforms;
    const float tx = 1.0f / static_cast<float>(readAllocatedWidth);
    const float ty = 1.0f / static_cast<float>(readAllocatedHeight);
    const int offsetCount = std::min(pass.offsetCount, static_cast<int>(uniforms.offsets.size()));
    for (int i = 0; i < offsetCount; ++i) {
        uniforms.offsets[static_cast<size_t>(i)] = pass.offsets[static_cast<size_t>(i)] * ((i & 1) == 0 ? tx : ty);
    }
    const int weightCount = std::min(pass.weightCount, static_cast<int>(uniforms.weights.size()));
    for (int i = 0; i < weightCount; ++i) {
        uniforms.weights[static_cast<size_t>(i)] = pass.weights[static_cast<size_t>(i)];
    }
    uniforms.divide = pass.divides ? 1.0f : 0.0f;
    uniforms.pairCount = pass.pairCount;
    uniforms.hasCenter = pass.hasCenter ? 1 : 0;
    return uniforms;
}

std::array<float, 20> foldedBlurColorMatrix(
    const std::array<float, 20> &matrix,
    const std::array<float, 4> &color
) {
    const float alpha = color[3];
    const float invAlpha = alpha > 0.0f ? (1.0f / alpha) : 0.0f;
    const float rowScale[4] = {color[0] * invAlpha, color[1] * invAlpha, color[2] * invAlpha, alpha};
    std::array<float, 20> folded = matrix;
    for (int i = 0; i < 20; ++i) {
        folded[static_cast<size_t>(i)] *= rowScale[i / 5];
    }
    return folded;
}

} // namespace ipr::rendering
